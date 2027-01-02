#include "audio_stream.h"

#include <algorithm>
#include <deque>
#include <functional>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "native_thread.h"

namespace amr {

bool sound_inline = false;

namespace {
constexpr uint32_t kBlockBytes = 260;

uint32_t blocks_of(const AudioAsset& a) {
    const auto samples = uint32_t(ima_samples_per_block());
    return a.frames / samples + (a.frames % samples != 0);
}
uint32_t chunk_of(uint32_t frame) { return frame / uint32_t(ima_samples_per_block()) / AudioBank::kChunkBlocks; }
}  // namespace

uint32_t AudioStream::head_bytes(const AudioAsset& a) {
    if (a.codec != "ima" || a.channels < 1 || a.channels > 8 || !a.frames) return 0;
    const uint32_t blocks = blocks_of(a);
    if (ima_encoded_size(a.frames, a.channels) != a.bytes) return 0;
    if (blocks <= 2 * AudioBank::kChunkBlocks) return 0;
    return AudioBank::kChunkBlocks * kBlockBytes * uint32_t(a.channels);
}

bool AudioStream::streams(const AudioAsset& a) {
    // The ring has to be smaller than what it replaces, and a loop has to be
    // longer than the ring, or its chunks would be read again and again.
    constexpr uint32_t least = (kChunks + 2) * AudioBank::kChunkBlocks;
    const uint32_t loop = a.loop_length ? a.loop_length : a.frames;
    return a.head && blocks_of(a) > least && loop > least * uint32_t(ima_samples_per_block());
}

AudioStream::AudioStream(const AudioAsset& asset, uint32_t loop_begin, uint32_t loop_end, uint32_t loops)
    : asset_(asset), first_(chunk_of(loop_begin)),
      // The interpolation can read the sample after the last one of the loop.
      last_(chunk_of(std::min(loop_end, asset.frames - 1))),
      chunk_bytes_(AudioBank::kChunkBlocks * kBlockBytes * uint32_t(asset.channels)), loops_(loops) {
    // A short wave that plays once never fills the whole ring.
    used_ = loops_ == 1 ? std::min(kChunks, last_) : kChunks;
    for (uint32_t i = 0; i < used_; ++i) slots_[i].bytes.resize(chunk_bytes_);
    advance();
}

// The first chunk is always in memory, with the wave.
void AudioStream::advance() {
    do {
        if (want_ < last_) ++want_;
        else if (loops_ == 1 || !last_) { end_ = true; return; }
        else {
            if (loops_) --loops_;
            want_ = first_;
        }
    } while (!want_);
}

AudioStream::Found AudioStream::current(uint32_t chunk, const uint8_t** data) {
    uint32_t head = head_.load(std::memory_order_relaxed);
    const uint32_t tail = tail_.load(std::memory_order_acquire);
    const uint32_t before = head;
    while (head != tail && slots_[head % kChunks].chunk != chunk) ++head;
    if (head != before) {
        head_.store(head, std::memory_order_release);
        freed_ = true;
    }
    if (head == tail) return failed_.load(std::memory_order_acquire) ? Found::Failed : Found::Wait;
    *data = slots_[head % kChunks].bytes.data();
    return Found::Ready;
}

AudioStream::Found AudioStream::next(uint32_t chunk, const uint8_t** data) const {
    const uint32_t at = head_.load(std::memory_order_relaxed) + 1;
    const uint32_t tail = tail_.load(std::memory_order_acquire);
    if (int32_t(tail - at) <= 0) return failed_.load(std::memory_order_acquire) ? Found::Failed : Found::Wait;
    const auto& slot = slots_[at % kChunks];
    if (slot.chunk != chunk) return Found::Failed;
    *data = slot.bytes.data();
    return Found::Ready;
}

bool AudioStream::wants() const {
    return !end_ && !failed_.load(std::memory_order_relaxed) &&
           tail_.load(std::memory_order_relaxed) - head_.load(std::memory_order_acquire) < kChunks;
}

bool AudioStream::fill(const AudioBank& bank) {
    if (!wants()) return false;
    const uint32_t tail = tail_.load(std::memory_order_relaxed);
    auto& slot = slots_[tail % kChunks];
    slot.chunk = want_;
    if (!bank.read_chunk(asset_, want_, slot.bytes.data())) {
        failed_.store(true, std::memory_order_release);
        return false;
    }
    tail_.store(tail + 1, std::memory_order_release);
    advance();
    return true;
}

struct AudioFeed::Impl {
    struct Request {
        AudioAsset asset;
        std::shared_ptr<AudioWave> wave;
        uint32_t crc = 0, at = 0;  // of the rest
    };
    struct Warm {
        std::shared_ptr<AudioWave> wave;
        uint32_t bytes = 0;
    };
    struct Given {
        std::weak_ptr<AudioWave> wave;
        uint32_t keys = 0;
        bool whole = false;  // its rest was asked for
    };
    struct Row {
        std::string_view key;
        uint64_t payload = 0;
    };
    std::shared_ptr<AudioBank> bank;
    WorkerSync sync{true};
    std::deque<Request> requests, rests;              // sync
    std::vector<std::weak_ptr<AudioStream>> streams;  // sync
    std::unordered_map<uint64_t, Warm> cache;         // sync. By payload
    std::unordered_map<uint64_t, Given> given;        // sync. By payload
    std::string approaching;  // sync. Newer hints replace unstarted ones
    uint64_t nearby = 0;     // sync. At most one extra cached payload
    std::string label;                                // sync. The next list
    bool again = false;                               // sync. The game let go a wave of the list
    bool dropped = false;                             // sync. A wave of the list had no room
    size_t ring_bytes = 0;                            // sync
    bool closing = false, paused = false;             // sync
    std::atomic<size_t> held{0}, warm_bytes{0};
    std::atomic<uint32_t> failures{0};
    std::atomic<bool> warming{false};

    // Reader only. The waves of the list before go first, then the end of this one.
    std::vector<Row> list, before;
    size_t at = 0, keep = 0;

    // A voice without data first, then the new waves, then the rest of the
    // ones that play, and the read-ahead of the streams.
    std::shared_ptr<AudioStream> pick(bool starved) {
        ring_bytes = 0;
        std::shared_ptr<AudioStream> found;
        for (auto it = streams.begin(); it != streams.end();) {
            auto stream = it->lock();
            if (!stream) { it = streams.erase(it); continue; }
            ring_bytes += stream->bytes();
            if (!found && stream->wants() && (!starved || stream->starved())) found = std::move(stream);
            ++it;
        }
        return found;
    }

    // Under the lock. False when only the waves before `least` are left.
    bool make_room(size_t bytes, size_t least) {
        while (held + warm_bytes + ring_bytes + bytes > kMaxBytes) {
            uint64_t payload = 0;
            if (nearby) payload = std::exchange(nearby, 0);
            else if (!before.empty()) {
                payload = before.back().payload;
                before.pop_back();
            } else if (keep > least) payload = list[--keep].payload;
            else return false;
            auto it = cache.find(payload);
            if (it == cache.end()) continue;
            dropped = true;
            warm_bytes -= it->second.bytes;
            cache.erase(it);
        }
        return true;
    }

    void next_list(const std::string& name) {
        std::vector<std::string_view> keys;
        bank->cue(name, keys);
        // Music and films first: only their first chunk is read, and the cook
        // put them late for their full size. Then the sounds of one or two
        // chunks: a shot, a step or a hit has to be there at once. The
        // ambience gives way: nobody hears a machine start late.
        std::vector<Row> ranks[4];
        std::unordered_set<uint64_t> named;
        for (const auto& key : keys) {
            AudioAsset asset;
            if (!bank->find(key, &asset) || !named.insert(asset.payload()).second) continue;
            asset.head = AudioStream::head_bytes(asset);
            const int rank = AudioStream::streams(asset) ? 0 : asset.category == "ambience" ? 3 : asset.head ? 2 : 1;
            ranks[rank].push_back({key, asset.payload()});
        }
        std::vector<Row> left;
        for (auto* old : {&before, &list})  // the oldest leave first
            for (size_t i = old == &list ? keep : old->size(); i-- > 0;)
                if (!named.count((*old)[i].payload)) left.push_back((*old)[i]);
        std::reverse(left.begin(), left.end());
        before = std::move(left);
        list = std::move(ranks[0]);
        for (int rank = 1; rank < 4; ++rank) list.insert(list.end(), ranks[rank].begin(), ranks[rank].end());
        at = 0;
        keep = list.size();  // any of them can already be there
    }

    void cache_first(Request& request) {
        const auto bytes = request.asset.resident();
        request.wave = std::make_shared<AudioWave>();
        cache[request.asset.payload()] = {request.wave, bytes};
        warm_bytes += bytes;
        sync.unlock();
        read_first(request);
        request = {};
        sync.lock();
    }

    // One wave of the list, or false at its end. Called and left with the lock.
    bool warm_one() {
        if (!label.empty()) {
            const auto name = std::exchange(label, {});
            sync.unlock();
            next_list(name);
            sync.lock();
            return true;
        }
        if (!approaching.empty()) {
            Request request;
            if (!bank->find(std::exchange(approaching, {}), &request.asset)) return true;
            const auto payload = request.asset.payload();
            if (cache.count(payload) || given.count(payload)) return true;
            if (auto old = cache.find(nearby); old != cache.end()) {
                warm_bytes -= old->second.bytes;
                cache.erase(old);
            }
            nearby = 0;
            request.asset.head = AudioStream::head_bytes(request.asset);
            const auto bytes = request.asset.resident();
            // A hint only uses spare room. Never displace the scheduled
            // voices or the rings of streams already playing.
            if (held + warm_bytes + ring_bytes + bytes > kMaxBytes) return true;
            nearby = payload;
            cache_first(request);
            return true;
        }
        // Room is back when the largest ring fits again. Less would read the same waves with every ring that comes and goes.
        constexpr size_t ring = size_t(AudioStream::kChunks) * AudioBank::kChunkBlocks * kBlockBytes * 2;
        if (dropped && held + warm_bytes + ring_bytes + ring <= kMaxBytes) {
            dropped = false;
            again = warming = true;
        }
        if (std::exchange(again, false)) at = 0;
        for (unsigned seen = 0; at < list.size(); ++seen) {
            if (seen == 16) {  // let the game in, and look at what it asked for
                sync.unlock();
                sync.lock();
                return true;
            }
            const Row row = list[at];
            if (row.payload == nearby) {
                nearby = 0;  // the scheduled list now owns this head
                keep = std::max(keep, ++at);
                continue;
            }
            if (cache.count(row.payload) || given.count(row.payload)) { ++at; continue; }
            Request request;
            bank->find(row.key, &request.asset);
            request.asset.head = AudioStream::head_bytes(request.asset);
            const uint32_t bytes = request.asset.resident();
            // A large wave that does not fit leaves room for shorter ones.
            if (!make_room(bytes, at)) { dropped = true; ++at; continue; }
            keep = std::max(keep, ++at);
            cache_first(request);
            return true;
        }
        make_room(0, 0);
        warming = false;
        return false;
    }

    void read_first(const Request& request) {
        bool ok = false;
        try {
            // Nobody waits for a wave that only this request still holds.
            ok = request.wave.use_count() == 1 || bank->read(request.asset, request.wave->bytes);
        } catch (...) { /* No memory: the voice ends as with a damaged wave. */ }
        if (!ok) ++failures;
        request.wave->state.store(ok ? AudioWave::State::Ready : AudioWave::State::Failed, std::memory_order_release);
    }

    // A piece of the rest, so that a long wave does not hold up a new voice.
    // True when there is more.
    bool read_rest(Request& request) {
        auto& wave = *request.wave;
        bool ok = false;
        try {
            if (request.wave.use_count() == 1) return false;
            ok = bank->read_rest(request.asset, wave.whole, request.at, request.crc);
        } catch (...) { /* As above. */ }
        if (ok && request.at < request.asset.bytes) return true;
        if (!ok) ++failures;
        wave.whole_state.store(ok ? AudioWave::State::Ready : AudioWave::State::Failed, std::memory_order_release);
        return false;
    }

    void run() {
        sync.lock();
        while (!closing) {
            if (paused) {
                sync.wait_releasing();
                continue;
            }
            auto stream = pick(true);
            if (!stream && requests.empty() && rests.empty()) stream = pick(false);
            if (!stream && requests.empty() && rests.empty()) {
                if (!warm_one()) sync.wait_releasing();
                sync.signal(true);
                continue;
            }
            auto& queue = requests.empty() ? rests : requests;
            const bool first = &queue == &requests;
            Request request;
            if (!stream) {
                request = std::move(queue.front());
                queue.pop_front();
            }
            sync.unlock();
            bool more = false;
            if (stream) {
                if (!stream->fill(*bank)) ++failures;
            } else if (first) read_first(request);
            else more = read_rest(request);
            stream.reset();
            if (!more) request = {};
            sync.lock();
            if (more) rests.push_front(std::move(request));
            sync.signal(true);
        }
        sync.unlock();
    }

    NativeThread<Impl> thread;
};

AudioFeed::AudioFeed(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

AudioFeed::~AudioFeed() {
    impl_->sync.lock();
    impl_->closing = true;
    impl_->sync.signal();
    impl_->sync.unlock();
    impl_->thread.join();
}

std::shared_ptr<AudioFeed> AudioFeed::start(std::shared_ptr<AudioBank> bank) {
    if (!bank) return {};
    auto impl = std::make_unique<Impl>();
    if (!impl->sync.ok()) return {};
    impl->bank = std::move(bank);
    if (!impl->thread.launch(ThreadRole::SoundRead, 64 * 1024, impl.get())) return {};
    return std::shared_ptr<AudioFeed>(new AudioFeed(std::move(impl)));
}

std::shared_ptr<AudioWave> AudioFeed::take(const AudioAsset& asset, bool& warm, std::vector<uint8_t>* have, bool rest) {
    std::shared_ptr<AudioWave> wave;
    impl_->sync.lock();
    auto& given = impl_->given[asset.payload()];
    ++given.keys;
    if ((wave = given.wave.lock())) {
        if (wave->state.load(std::memory_order_acquire) == AudioWave::State::Failed) wave = nullptr;
    }
    if (!wave) given.whole = false;
    if (!wave && have) wave = std::make_shared<AudioWave>(std::move(*have));
    if (auto it = impl_->cache.find(asset.payload()); it != impl_->cache.end()) {
        if (impl_->nearby == asset.payload()) impl_->nearby = 0;
        auto& found = it->second.wave;
        if (!wave && found->state.load(std::memory_order_acquire) != AudioWave::State::Failed) wave = std::move(found);
        impl_->warm_bytes -= it->second.bytes;
        impl_->cache.erase(it);
    }
    warm = bool(wave);
    if (!wave) {
        wave = std::make_shared<AudioWave>();
        impl_->requests.push_back({asset, wave});
    }
    given.wave = wave;
    if (rest && asset.head && !AudioStream::streams(asset) && !given.whole) {
        given.whole = true;
        impl_->rests.push_back({asset, wave});
    }
    impl_->sync.signal();
    impl_->sync.unlock();
    return wave;
}

void AudioFeed::forget(const AudioAsset& asset) {
    impl_->sync.lock();
    auto it = impl_->given.find(asset.payload());
    if (it != impl_->given.end() && !--it->second.keys) {
        impl_->given.erase(it);
        impl_->again = impl_->warming = true;
        impl_->sync.signal();
    }
    impl_->sync.unlock();
}

void AudioFeed::set_held(size_t bytes) { impl_->held = bytes; }

void AudioFeed::approach(std::string key) {
    impl_->sync.lock();
    impl_->approaching = std::move(key);
    impl_->warming = true;
    impl_->sync.signal();
    impl_->sync.unlock();
}

void AudioFeed::warm(const std::string& label) {
    impl_->sync.lock();
    impl_->label = label;
    impl_->warming = true;
    impl_->sync.signal();
    impl_->sync.unlock();
}

size_t AudioFeed::warm_bytes() const { return impl_->warm_bytes; }
bool AudioFeed::warming() const { return impl_->warming; }

void AudioFeed::open(const std::shared_ptr<AudioStream>& stream) {
    impl_->sync.lock();
    impl_->streams.push_back(stream);
    impl_->sync.signal();
    impl_->sync.unlock();
}

void AudioFeed::wake() {
    impl_->sync.lock();
    impl_->sync.signal();
    impl_->sync.unlock();
}

void AudioFeed::wait_for_read() {
    impl_->sync.lock();
    impl_->sync.wait_releasing(true, true);
    impl_->sync.unlock();
}

void AudioFeed::pause(bool on) {
    impl_->sync.lock();
    impl_->paused = on;
    impl_->sync.signal();
    impl_->sync.unlock();
}

uint32_t AudioFeed::failures() const { return impl_->failures.load(std::memory_order_relaxed); }

}  // namespace amr
