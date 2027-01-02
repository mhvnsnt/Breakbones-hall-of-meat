#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "audio_data.h"

namespace amr {

// Trial switch, off unless a program turns it on: the game thread reads a wave that is not in memory yet, whole
// and in the tick that plays it.
extern bool sound_inline;

// What all the voices of a wave share: its encoded bytes. For an asset with a
// head `bytes` is only the first chunk. The rest comes from an AudioStream, or
// as the whole wave in `whole` when a stream would read the same chunks again.
struct AudioWave {
    enum class State : uint8_t { Pending, Ready, Failed };
    AudioWave() = default;
    explicit AudioWave(std::vector<uint8_t> data) : bytes(std::move(data)), state(State::Ready) {}
    std::vector<uint8_t> bytes;  // the reader writes it before state leaves Pending
    std::atomic<State> state{State::Pending};
    std::vector<uint8_t> whole;  // what comes after `bytes`, channel by channel
    std::atomic<State> whole_state{State::Pending};
    // Game thread: how many assets of the mixer have this wave, and the bytes
    // it counts for them together.
    uint32_t holders = 0;
    size_t held = 0, rest = 0;
};

// The chunks of one voice after the first one, read ahead in the order in
// which the voice plays them, loops included. One reader and one output thread.
class AudioStream {
public:
    static constexpr uint32_t kChunks = 4;
    enum class Found : uint8_t { Ready, Wait, Failed };

    // Bytes of the first chunk, or 0 for a wave that is hardly longer.
    static uint32_t head_bytes(const AudioAsset& asset);
    // The rest of the wave is read chunk by chunk, not whole.
    static bool streams(const AudioAsset& asset);

    AudioStream(const AudioAsset& asset, uint32_t loop_begin, uint32_t loop_end, uint32_t loops);
    // Output thread. `current` gives back every chunk before this one.
    Found current(uint32_t chunk, const uint8_t** data);
    Found next(uint32_t chunk, const uint8_t** data) const;
    bool freed() { return std::exchange(freed_, false); }

    // Reader. False when there is no room or nothing left to read.
    bool wants() const;
    bool starved() const { return tail_.load(std::memory_order_relaxed) == head_.load(std::memory_order_relaxed); }
    bool fill(const AudioBank& bank);
    size_t bytes() const { return size_t(used_) * chunk_bytes_; }

private:
    void advance();
    struct Slot {
        std::vector<uint8_t> bytes;
        uint32_t chunk = 0;
    };
    AudioAsset asset_;
    uint32_t first_ = 0, last_ = 0, chunk_bytes_ = 0, used_ = 0;
    uint32_t want_ = 0, loops_ = 1;  // reader
    bool end_ = false;               // reader
    bool freed_ = false;             // output
    Slot slots_[kChunks];
    std::atomic<uint32_t> head_{0}, tail_{0};
    std::atomic<bool> failed_{false};
};

// The one thread that reads the waves that were not in memory, and that reads
// ahead the waves of a zone while nobody waits. It never sees the world, the
// mixer or a script object.
class AudioFeed {
public:
    // For all the encoded data: read ahead, held by the game, and streams.
    static constexpr size_t kMaxBytes = 16 * 1024 * 1024;

    static std::shared_ptr<AudioFeed> start(std::shared_ptr<AudioBank> bank);
    ~AudioFeed();
    AudioFeed(const AudioFeed&) = delete;
    AudioFeed& operator=(const AudioFeed&) = delete;

    // The wave for the game, and what is missing of it on its way. `have` is
    // its first part when another reader already had it. All the keys of a
    // payload get the same wave. Without `rest` the voices read on through a stream.
    std::shared_ptr<AudioWave> take(const AudioAsset& asset, bool& warm, std::vector<uint8_t>* have = nullptr,
                                    bool rest = true);
    void forget(const AudioAsset& asset);  // the game let go what it took
    void set_held(size_t bytes);          // what the game holds

    // Reads the waves of this cue ahead as far as they fit: the streamed ones,
    // the short ones, the others, the ambience, each in the order of the cue.
    // The waves of the list before it stay until their room is needed.
    void warm(const std::string& label);
    // One approaching emitter. An idle reader can fetch its first chunk.
    void approach(std::string key);
    size_t warm_bytes() const;
    bool warming() const;
    void open(const std::shared_ptr<AudioStream>& stream);
    void wake();           // a stream has room again
    void wait_for_read();  // until a read ends. Host output only
    uint32_t failures() const;
    void pause(bool on);  // tests: a card that does not answer

private:
    struct Impl;
    explicit AudioFeed(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

}  // namespace amr
