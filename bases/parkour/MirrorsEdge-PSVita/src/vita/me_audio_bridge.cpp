#include "vita/me_audio_bridge.h"
#include "vita/mix_priority.h"
#include "core/native_thread.h"

#include <algorithm>
#include <cmath>

#include "core/audio_ring.h"
#include "core/me_language.h"

#ifdef __vita__
#include <psp2/kernel/threadmgr.h>
#endif

namespace amr::vita {
namespace {
// audio_out retains the last successful open in its diagnostics even after
// close. Track exclusive ownership separately so restarting a world works.
const MeAudioBridge* port_owner = nullptr;
#ifdef __vita__
// The mixer's own priority, from audio_runtime.cpp.
constexpr int kMixPriority = 0x58;
// Under the game, render and skin threads (0x10000100), over the loaders (0x10000110).
constexpr int kLowMixPriority = 0x10000108;
bool restore_priority(int id) { return sceKernelChangeThreadPriority(id, kMixPriority) >= 0; }
#else
bool restore_priority(int) { return true; }
#endif
MixPriority priority;

void finish_mix() {
    if (const int id = priority.finish(short_wait)) restore_priority(id);
}
}

// Lower and finish run on the mixer thread. It takes and releases the
// queue shared with the game at its usual priority, so the game never waits for
// a lock whose owner cannot get a core.
void MeAudioBridge::lower_mix() {
#ifdef __vita__
    const int id = sceKernelGetThreadId();
    // Lowering can deschedule us inside the syscall. Publish the ID first.
    priority.begin(id);
    const int rc = sceKernelChangeThreadPriority(id, kLowMixPriority);
    if (rc < 0) {
        priority.finish(short_wait);
        int none = 0;
        mix_low_error_.compare_exchange_strong(none, rc, std::memory_order_relaxed);
        return;
    }
    // AudioOut may have restored priority just before our syscall.
    if (!priority.low()) restore_priority(id);
#else
    priority.begin(1);
#endif
    low_mixes_.fetch_add(1, std::memory_order_relaxed);
}

bool MeAudioBridge::rescue_mix() {
    return priority.rescue(restore_priority);
}

void MeLiveAudioSink::operator()(const int16_t* stereo, size_t frames, size_t waiting) {
    // The simulation caps a long frame at 50 ms. Even occasional 54 ms
    // frames can deplete the ring over a long run or while paused. Recover
    // gently below the normal reserve. At one grain below preroll the
    // correction is limited to one extra stereo frame per 192 mixed.
    constexpr size_t max_frames = 4800;  // 100 ms maximum bridge pump
    constexpr uint32_t expansion_period = 192;
    constexpr size_t range = kAudioOutputGrainFrames / 2;
    constexpr size_t target = kAudioThreadPrerollFrames - range;
    constexpr int32_t divisor = expansion_period * range;
    // The other way: nothing takes a surplus away, because the port plays what
    // it gets at one speed. The start leaves at most the preroll, the tick that
    // completes it (50 ms) and one grain. Above that, one frame in 192 is taken
    // out until the preroll is all that is left.
    constexpr size_t surplus = kAudioThreadPrerollFrames + max_frames / 2 + kAudioOutputGrainFrames;
    if (!stereo || !frames) return;
    const auto output = audio_out_stats();
    if (!output.frames_played || frames < 2 || frames > max_frames) {
        audio_out_push(stereo, frames);
        return;
    }
    // Hardware consumes in whole grains. Smooth the response so the phase
    // of the two threads does not cause abrupt block-to-block rate changes.
    const size_t projected = size_t(output.frames_queued) + waiting + frames;
    const size_t deficit = projected < target ? target - projected : 0;
    draining_ = projected > (draining_ ? kAudioThreadPrerollFrames : surplus);
    filtered_ = (7 * filtered_ + (draining_ ? -int32_t(range) : int32_t(std::min(deficit, range)))) / 8;
    fraction_ += int32_t(frames) * filtered_;
    const int32_t extra = fraction_ / divisor;
    fraction_ %= divisor;
    if (!extra || int32_t(frames) + extra < 2) {
        audio_out_push(stereo, frames);
        return;
    }
    // Keep the block endpoints and both channels aligned. Q19 phase fits
    // 4800 frames in uint32_t. Use Q15 weights so the sum fits in int32_t.
    constexpr size_t max_extra = (max_frames + expansion_period - 1) / expansion_period;
    int16_t pcm[2 * (max_frames + max_extra)];
    const size_t last = frames + extra - 1;
    const uint32_t step = uint32_t((frames - 1) << 19) / uint32_t(last);
    uint32_t phase = 0;
    for (size_t i = 0; i < last; ++i, phase += step) {
        const auto* src = stereo + 2 * (phase >> 19);
        const int right = int((phase >> 4) & 32767);
        const int left = 32768 - right;
        pcm[2*i]     = int16_t((left * src[0] + right * src[2]) / 32768);
        pcm[2*i + 1] = int16_t((left * src[1] + right * src[3]) / 32768);
    }
    pcm[2*last] = stereo[2*frames - 2];
    pcm[2*last + 1] = stereo[2*frames - 1];
    audio_out_push(pcm, last + 1);
    if (extra_) extra_->fetch_add(extra, std::memory_order_relaxed);
}

bool MeAudioBridge::init(const std::string& bank_dir, void (*log)(const char*), AudioContactRing* contacts) {
    if (port_owner || bank_dir.empty() || audio_instance()) return false;
    AudioRuntimeOptions options;
    options.asset_dir = bank_dir;
    options.menus = menus_;
    if (!captions_.empty()) options.captions = me_captions_path(bank_dir, captions_);
    options.threaded = true;
    options.timing = false;
    options.contacts = contacts;
    options.heard = heard_;
    if (contacts) options.underruns = [] { return audio_out_stats().underruns; };
    previous_ = audio_options();
    if (!audio_out_open(48000, log, false, true)) {
        final_ = audio_out_stats();
        return false;
    }
    port_owner = this;
    rests_ = false;
    extra_frames_.store(0, std::memory_order_relaxed);
    low_mixes_.store(0, std::memory_order_relaxed);
    mix_low_error_.store(0, std::memory_order_relaxed);
    lowest_queue_.store(kFullQueue, std::memory_order_relaxed);
    audio_set_options(options);
    return true;
}

bool MeAudioBridge::bind(Output output) {
    if (port_owner != this || runtime_) return bound();
    auto* audio = audio_instance();
    if (!audio || !audio->ready()) return false;
    // Registration can silently fall back to an inline mixer. Check once at
    // startup; flushing in the frame loop would serialize it with the worker.
    audio->flush_output();
    if (!audio->stats().output_threaded || audio->stats().output_failed) return false;
    if (output == Output::Deferred) audio->set_output_sink({});
    else audio->set_output_sink(audio_out_push);
    // The menus of the PC give their volumes to the groups while the world starts, before this.
    if (gain_given_) audio->set_group_volume("Master", gain_);
    runtime_ = audio;
    return true;
}

void MeAudioBridge::install_live_sink(AudioRuntime& audio) {
    const bool low = mix_below_skin_;
    audio.set_output_sink([this, sink = MeLiveAudioSink{&extra_frames_}](const int16_t* pcm, size_t frames) mutable {
        sink(pcm, frames, waiting_);
    }, [this, low](uint32_t frames, uint32_t waiting) {
        // The mixer asks this just before it mixes, and does not mix when it
        // was woken without a tick (frames is 0) and gets 0 back.
        waiting_ = waiting;
        const auto out = audio_out_stats();
        if (!out.frames_played) return 0u;
        const auto queued = uint32_t(out.frames_queued);
        auto lowest = lowest_queue_.load(std::memory_order_relaxed);
        while (queued < lowest && !lowest_queue_.compare_exchange_weak(lowest, queued, std::memory_order_relaxed)) {}
        const auto extra = audio_reserve_frames(queued, frames, waiting);
        if (extra) extra_frames_.fetch_add(extra, std::memory_order_relaxed);
        // Let ordinary blocks yield to skinning. The reserve worker also
        // wakes without a game tick during a long read. Recovery blocks
        // must still get a core before the port drains its last grains.
        if (low && frames && !extra && queued >= kAudioThreadPrerollFrames / 2) lower_mix();
        return extra;
    }, low ? finish_mix : nullptr);
    live_output_ = true;
}

bool MeAudioBridge::start_live_output() {
    if (!bound()) return false;
    if (!live_output_) {
        // A sink change drains queued bootstrap commands before publishing
        // the hardware callback. This is a one-time transition per port.
        install_live_sink(*runtime_);
    }
    return true;
}

void MeAudioBridge::set_master_volume(float gain) {
    gain_ = std::isfinite(gain) ? std::clamp(gain, 0.f, 1.f) : 0.f;
    gain_given_ = true;
    if (bound()) runtime_->set_group_volume("Master", gain_);
}

bool MeAudioBridge::pump(float dt) {
    if (!bound() || !std::isfinite(dt) || dt <= 0.f) return false;
    audio_tick(std::min(dt, 0.1f), paused_);
    return true;
}

MeAudioStats MeAudioBridge::stats() const {
    MeAudioStats result;
    result.output = port_owner == this ? audio_out_stats() : final_;
    result.samples_mixed = 2 * result.output.frames_submitted;
    result.extra_frames = extra_frames_.load(std::memory_order_relaxed);
    result.low_mixes = low_mixes_.load(std::memory_order_relaxed);
    result.mix_low = port_owner == this && priority.low();
    result.mix_low_error = mix_low_error_.load(std::memory_order_relaxed);
    if (bound()) {
        const auto& mix = runtime_->mixer().stats();
        result.active_voices = std::max(0, mix.voices_started - mix.voices_finished - mix.voices_stopped);
    }
    return result;
}

void MeAudioBridge::finish(bool keep_port) {
    if (port_owner != this) {
        if (rests_ && !keep_port) audio_out_close(nullptr), rests_ = false;
        return;
    }
    // The world may already have destroyed its mixer on a startup error.
    // Otherwise drain every queued mix command before stopping the consumer.
    if (bound()) {
        runtime_->shutdown_output();
        runtime_->set_output_sink({});
    }
    runtime_ = nullptr;
    keep_port ? audio_out_rest(&final_) : audio_out_close(&final_);
    rests_ = keep_port;
    final_.opened = false;
    audio_set_options(previous_);
    port_owner = nullptr;
    paused_ = false;
    live_output_ = false;
}

}  // namespace amr::vita
