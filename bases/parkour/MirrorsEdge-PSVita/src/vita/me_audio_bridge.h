#pragma once

#include <atomic>
#include <cstdint>
#include <string>

#include "core/audio_runtime.h"
#include "vita/audio_out.h"

namespace amr::vita {

struct MeAudioStats {
    AudioOutStats output;
    uint64_t samples_mixed = 0;  // interleaved s16 samples, including ring drops
    int64_t extra_frames = 0;    // stereo frames added at output less those taken out, included in submitted frames
    int active_voices = 0;       // game-side estimate, not the mixer high-water mark
    int mix_low_error = 0;       // first refusal of the lower priority, else 0
    uint64_t low_mixes = 0;      // blocks mixed below the skin
    bool mix_low = false;        // true only while such a block is mixed
};

// Owned by the mix worker. Only the PCM reaching the hardware clock can be
// stretched or, after a surplus, shortened. Cue selection, fades, completion callbacks and HUD keep game time.
struct MeLiveAudioSink {
    explicit MeLiveAudioSink(std::atomic<int64_t>* extra = nullptr) : extra_(extra) {}
    // `waiting`: frames of later ticks that the mixer already has.
    void operator()(const int16_t* stereo, size_t frames, size_t waiting = 0);
private:
    std::atomic<int64_t>* extra_;
    int32_t filtered_ = 0;
    int32_t fraction_ = 0;
    bool draining_ = false;
};

// Game-thread owner of the title's one output port. The mixer worker is the
// sole producer of audio_out's SPSC ring; no port calls on the frame path.
class MeAudioBridge {
public:
    // The port can outlive a bridge. Its drain uses only the shared priority state.
    static bool rescue_mix();
    MeAudioBridge() = default;
    ~MeAudioBridge() { shutdown(); }
    MeAudioBridge(const MeAudioBridge&) = delete;
    MeAudioBridge& operator=(const MeAudioBridge&) = delete;

    // init before MeWorld::prepare, bind after prepare and before start.
    // Optional diagnostic storage must outlive the audio runtime.
    bool init(const std::string& bank_dir, void (*log)(const char*) = nullptr,
              AudioContactRing* contacts = nullptr);
    // Before init: the language of the captions, beside the folder of the voices.
    void set_captions(const std::string& code) { captions_ = code; }
    // Before init: the folder with the bank of the menus, for every world of this bridge.
    void set_menus(const std::string& dir) { menus_ = dir; }
    // Before init: where the mixer says which voices can be heard. It must outlive the audio runtime.
    void set_heard(AudioHeardRing* ring) { heard_ = ring; }
    enum class Output { Immediate, Deferred };
    bool bind(Output output = Output::Immediate);
    // Called after offscreen startup, before the first live HUD or pad tick.
    bool start_live_output();
    // Mix and decode music below the threads that draw. Call it before
    // start_live_output. The port thread keeps its own priority, so the ring
    // still drains on time while a mix waits for a core.
    void mix_below_skin(bool on) { mix_below_skin_ = on; }
    // Fewest frames the port had left when the mixer woke, since the last call.
    // -1 when it did not wake.
    int take_lowest_queue() { return int(lowest_queue_.exchange(kFullQueue, std::memory_order_relaxed)); }
    // The sound of the first ticks waits for their picture.
    void hold_output(bool on) { if (bound()) runtime_->hold_output(on); }
    void set_paused(bool paused) { paused_ = paused; }
    bool paused() const { return paused_; }
    void set_master_volume(float gain);
    float master_volume() const { return gain_; }
    // Only for frames WITHOUT MeWorld::tick_pad (e.g. a paused menu).
    bool pump(float dt);
    MeAudioStats stats() const;
    // The world goes: its mixer, bank and voices are let go. The port stays for the next init, silent.
    void leave_world() { finish(true); }
    void shutdown() { finish(false); }

private:
    AudioHeardRing* heard_ = nullptr;
    std::string captions_, menus_;
    void finish(bool keep_port);
    bool rests_ = false;  // the port is ours without a world
    void install_live_sink(AudioRuntime& audio);
    bool bound() const { return runtime_ && runtime_ == audio_instance(); }
    AudioRuntimeOptions previous_;
    AudioRuntime* runtime_ = nullptr;
    AudioOutStats final_;
    static constexpr uint32_t kFullQueue = UINT32_MAX;
    void lower_mix();
    std::atomic<int64_t> extra_frames_{0};
    std::atomic<uint64_t> low_mixes_{0};
    uint32_t waiting_ = 0;  // mixer thread only, from the question to the block it is about
    std::atomic<uint32_t> lowest_queue_{kFullQueue};
    std::atomic<int> mix_low_error_{0};
    bool mix_below_skin_ = false;
    float gain_ = 1.f;
    bool gain_given_ = false;
    bool paused_ = false;
    bool live_output_ = false;
};

}  // namespace amr::vita
