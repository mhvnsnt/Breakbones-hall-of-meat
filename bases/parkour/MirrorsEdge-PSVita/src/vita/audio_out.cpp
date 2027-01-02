#include "core/native_thread.h"
#include "core/thread_layout.h"
// PS Vita audio output (audio_out.h). sceAudioOut is only linked in the Vita
// build; the host never compiles this file.
#include "vita/audio_out.h"
#ifdef ME_VITA
#include "vita/me_audio_bridge.h"
#endif
#include "core/engine_clock.h"

#include <algorithm>
#include <atomic>
#include <cstdio>

#include <psp2/audioout.h>
#include <psp2/kernel/cpu.h>
#include <psp2/kernel/threadmgr.h>

#include "core/audio_ring.h"
#include "core/audio_pcm.h"

namespace amr {
namespace vita {
namespace {

constexpr int kGrain = kAudioOutputGrainFrames;           // frames per sceAudioOutOutput call
constexpr size_t kRingFrames = kAudioOutputRingFrames;  // stereo frames, 341 ms at 48 kHz
constexpr int kThreadStack = 0x4000;
constexpr unsigned kEmptyWaitUs = 2000;

// The ring is the only shared sample buffer. The producer owns push(); the
// drain thread is the only caller of pop() and therefore the only writer of
// the read index. Port state and counters below are atomics because a stats
// snapshot may run while the drain thread is live.
AudioRing<kRingFrames> g_ring;
std::atomic<bool> g_opened{false};
std::atomic<bool> g_running{false};
// The thread leaves the ring alone from the moment it says Resting.
enum class Turn { Play, Rest, Resting };
std::atomic<Turn> g_turn{Turn::Play};
std::atomic<int> g_port{-1};
std::atomic<int> g_last_port{-1};
std::atomic<int> g_rate{48000};
std::atomic<int> g_open_error{0};
std::atomic<int> g_output_errors{0};
std::atomic<uint64_t> g_nonzero_grains{0};
std::atomic<uint64_t> g_frames_discarded{0};
std::atomic<uint64_t> g_reprime_grains{0};
// Producer and drain respectively. Read only once both have stopped.
uint64_t g_last_push = 0, g_max_push_gap = 0;
size_t g_short_queue = 0;
bool g_short_low = false;
size_t g_prefill = kGrain;
bool g_test_tone = false; // configured before the thread starts
SceUID g_thread = -1;
void (*g_log)(const char*) = nullptr;

void logf(const char* text) {
    if (g_log) g_log(text);
}

int drain_thread(SceSize, void*) {
    amr::NativeThreadScope cleanup;
    // sceAudioOutOutput returns while the device may still read the buffer it
    // was just given; it only guarantees the PREVIOUS buffer is done. A single
    // buffer refilled right after the call overwrote samples still playing,
    // which warbled a pure test tone on hardware. Alternate two buffers.
    int16_t grains[2][kGrain * 2];
    int which = 0;
    bool primed = false;
    bool playback_started = false;
    uint64_t tone_cursor = 0;
    while (g_running.load(std::memory_order_acquire)) {
        if (const auto turn = g_turn.load(std::memory_order_acquire); turn != Turn::Play) {
            if (turn == Turn::Rest) {
                if (playback_started && sceAudioOutOutput(g_port.load(std::memory_order_relaxed), nullptr) < 0)
                    g_output_errors.fetch_add(1, std::memory_order_relaxed);
                primed = playback_started = false;
                g_turn.store(Turn::Resting, std::memory_order_release);
            }
            sceKernelDelayThread(kEmptyWaitUs);
            continue;
        }
        if (g_test_tone) {
            // Bypass assets, mixer and producer scheduling, preserving the exact
            // port, conversion, grain storage and blocking output call.
            int16_t* grain = grains[which];
            which ^= 1;
            audio_test_tone(grain, kGrain, tone_cursor);
            tone_cursor += kGrain;
            if (sceAudioOutOutput(g_port.load(std::memory_order_relaxed), grain) < 0)
                g_output_errors.fetch_add(1, std::memory_order_relaxed);
            if (tone_cursor >= 240000) break;
            continue;
        }
        if (!primed) {
            primed = g_ring.queued_frames() >= audio_prefill_frames(g_prefill, playback_started);
            if (!primed && !playback_started) {
                sceKernelDelayThread(kEmptyWaitUs);
                continue;
            }
        }
        // Inline mode keeps the original empty-ring policy.
        if (g_prefill == kGrain && g_ring.queued_frames() == 0) {
            sceKernelDelayThread(kEmptyWaitUs);
            continue;
        }
        int16_t* grain = grains[which];
        which ^= 1;
        if (primed) {
            size_t padded = 0;
            g_ring.pop(grain, size_t(kGrain), &padded);
#ifdef ME_VITA
            const bool low = g_ring.queued_frames() < 3 * kGrain && MeAudioBridge::rescue_mix();
#else
            const bool low = false;
#endif
            if (padded) {
                g_short_queue = kGrain - padded;
                g_short_low = low;
                if (g_prefill > size_t(kGrain)) primed = false;
            }
        } else {
            // Keep the port paced and count every silent re-prime grain.
            // Queued PCM remains available to rebuild the reserve.
            std::fill_n(grain, kGrain * 2, int16_t(0));
            g_reprime_grains.fetch_add(1, std::memory_order_relaxed);
        }
        playback_started = true;
        const bool nonzero = std::any_of(grain, grain + kGrain * 2, [](int16_t s) { return s != 0; });
        if (sceAudioOutOutput(g_port.load(std::memory_order_relaxed), grain) < 0)
            g_output_errors.fetch_add(1, std::memory_order_relaxed);
        else if (nonzero)
            g_nonzero_grains.fetch_add(1, std::memory_order_relaxed);
    }
    // Finish playback before the stack-backed grains are released.
    if (sceAudioOutOutput(g_port.load(std::memory_order_relaxed), nullptr) < 0)
        g_output_errors.fetch_add(1, std::memory_order_relaxed);
    if (g_test_tone) {
        char line[128];
        std::snprintf(line, sizeof line, "audio test: %s %llu frames, 1 kHz stereo, peak 8192",
            tone_cursor >= 240000 ? "completed" : "interrupted",
            static_cast<unsigned long long>(tone_cursor));
        logf(line);
    }
    return 0;
}

AudioOutStats snapshot() {
    AudioOutStats s;
    s.opened = g_opened.load(std::memory_order_acquire);
    s.port = g_last_port.load(std::memory_order_relaxed);
    s.rate = g_rate.load(std::memory_order_relaxed);
    s.grain = kGrain;
    s.open_error = g_open_error.load(std::memory_order_relaxed);
    s.output_errors = g_output_errors.load(std::memory_order_relaxed);
    s.nonzero_grains = g_nonzero_grains.load(std::memory_order_relaxed);
    s.capacity_frames = kRingFrames;
    s.capacity_samples = kRingFrames * AudioRing<kRingFrames>::kChannels;

    const AudioRingStats r = g_ring.stats();
    s.frames_submitted = r.submitted_frames;
    s.frames_pushed = r.accepted_frames;
    s.frames_played = r.consumed_frames;
    s.frames_dropped = r.dropped_frames;
    s.overruns = r.dropped_frames;
    s.shortage_grains = r.underrun_grains;
    s.shortage_frames = r.silence_frames;
    s.reprime_grains = g_reprime_grains.load(std::memory_order_relaxed);
    s.reprime_frames = s.reprime_grains * kGrain;
    // The older totals, kept for comparison with earlier receipts.
    s.silence_frames = s.shortage_frames + s.reprime_frames;
    s.underruns = s.shortage_grains + s.reprime_grains;
    s.frames_queued = r.queued_frames;
    s.queued_samples = r.queued_frames * AudioRing<kRingFrames>::kChannels;
    s.frames_discarded = g_frames_discarded.load(std::memory_order_relaxed);
    return s;
}

void clear_counters() {
    g_last_push = g_max_push_gap = g_short_queue = 0;
    g_short_low = false;
    g_open_error.store(0, std::memory_order_relaxed);
    g_output_errors.store(0, std::memory_order_relaxed);
    g_nonzero_grains.store(0, std::memory_order_relaxed);
    g_frames_discarded.store(0, std::memory_order_relaxed);
    g_reprime_grains.store(0, std::memory_order_relaxed);
}

void final_lines(AudioOutStats* stats);

}  // namespace

bool audio_out_open(int rate, void (*log)(const char*), bool test_tone, bool threaded_mix) {
    if (g_running.load(std::memory_order_acquire)) {
        if (g_turn.load(std::memory_order_acquire) == Turn::Resting) {
            g_log = log;
            g_prefill = threaded_mix ? kAudioThreadPrerollFrames : kGrain;
            clear_counters();
            g_ring.reset();
            g_opened.store(true, std::memory_order_release);
            g_turn.store(Turn::Play, std::memory_order_release);
            logf("audio out: the port goes on");
        } else {
            logf("audio out: already open");
        }
        return true;
    }
    g_log = log;
    g_test_tone = test_tone;
    g_prefill = threaded_mix ? kAudioThreadPrerollFrames : kGrain;
    g_rate.store(rate > 0 ? rate : 48000, std::memory_order_relaxed);
    clear_counters();
    g_turn.store(Turn::Play, std::memory_order_relaxed);
    g_opened.store(false, std::memory_order_relaxed);
    g_port.store(-1, std::memory_order_relaxed);
    g_last_port.store(-1, std::memory_order_relaxed);

    // Reset only here: the drain thread does not exist yet. close() never
    // resets, so its final snapshot includes residual queued frames.
    g_ring.reset();

    const int port = sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_MAIN, kGrain,
                                         g_rate.load(std::memory_order_relaxed),
                                         SCE_AUDIO_OUT_MODE_STEREO);
    if (port < 0) {
        g_open_error.store(port, std::memory_order_relaxed);
        g_port.store(-1, std::memory_order_relaxed);
        char buf[128];
        std::snprintf(buf, sizeof buf, "audio out: sceAudioOutOpenPort failed rc %d", port);
        logf(buf);
        return false;
    }
    // Explicitly bind unity volume and log the device's actual interpretation.
    int volumes[2] = {SCE_AUDIO_VOLUME_0DB, SCE_AUDIO_VOLUME_0DB};
    const int volume_rc = sceAudioOutSetVolume(port,
        static_cast<SceAudioOutChannelFlag>(SCE_AUDIO_VOLUME_FLAG_L_CH | SCE_AUDIO_VOLUME_FLAG_R_CH), volumes);
    char config[192];
    std::snprintf(config, sizeof config, "audio port config: len %d freq %d mode %d volume %d/%d rc %d",
        sceAudioOutGetConfig(port, SCE_AUDIO_OUT_CONFIG_TYPE_LEN),
        sceAudioOutGetConfig(port, SCE_AUDIO_OUT_CONFIG_TYPE_FREQ),
        sceAudioOutGetConfig(port, SCE_AUDIO_OUT_CONFIG_TYPE_MODE), volumes[0], volumes[1], volume_rc);
    logf(config);
    if (volume_rc < 0) {
        g_open_error.store(volume_rc, std::memory_order_relaxed);
        sceAudioOutReleasePort(port);
        return false;
    }
    g_port.store(port, std::memory_order_relaxed);
    g_last_port.store(port, std::memory_order_relaxed);
    g_running.store(true, std::memory_order_release);
    g_thread = create_thread(ThreadRole::AudioOut, drain_thread, kThreadStack);
    if (g_thread < 0) {
        g_open_error.store(int(g_thread), std::memory_order_relaxed);
        g_running.store(false, std::memory_order_release);
        sceAudioOutReleasePort(port);
        g_port.store(-1, std::memory_order_relaxed);
        g_last_port.store(-1, std::memory_order_relaxed);
        char buf[128];
        std::snprintf(buf, sizeof buf, "audio out: sceKernelCreateThread failed rc %d",
                      g_open_error.load(std::memory_order_relaxed));
        logf(buf);
        return false;
    }
    const int rc = sceKernelStartThread(g_thread, 0, nullptr);
    if (rc < 0) {
        g_open_error.store(rc, std::memory_order_relaxed);
        g_running.store(false, std::memory_order_release);
        sceKernelDeleteThread(g_thread);
        g_thread = -1;
        sceAudioOutReleasePort(port);
        g_port.store(-1, std::memory_order_relaxed);
        g_last_port.store(-1, std::memory_order_relaxed);
        char buf[128];
        std::snprintf(buf, sizeof buf, "audio out: sceKernelStartThread failed rc %d", rc);
        logf(buf);
        return false;
    }
    g_opened.store(true, std::memory_order_release);
    char buf[288];
    std::snprintf(buf, sizeof buf,
                  "audio out: port %d, %d Hz stereo, grain %d frames (%.1f ms), ring %llu frames "
                  "(%llu samples, %.1f ms), policy drop-new, prefill %d frames",
                  port, g_rate.load(std::memory_order_relaxed), kGrain,
                  1000.0 * double(kGrain) / double(g_rate.load(std::memory_order_relaxed)),
                  static_cast<unsigned long long>(kRingFrames),
                  static_cast<unsigned long long>(kRingFrames * AudioRing<kRingFrames>::kChannels),
                  1000.0 * double(kRingFrames) / double(g_rate.load(std::memory_order_relaxed)),
                  int(g_prefill));
    logf(buf);
    return true;
}

void audio_out_push(const int16_t* frames, size_t count) {
    if (!frames || count == 0) return;
    if (!g_opened.load(std::memory_order_acquire) ||
        !g_running.load(std::memory_order_acquire))
        return;
    const auto now = engine_clock_us();
    if (g_last_push) g_max_push_gap = std::max(g_max_push_gap, now - g_last_push);
    g_last_push = now;
    g_ring.push(frames, count);
}

void audio_out_close(AudioOutStats* stats) {
    if (g_thread >= 0) {
        g_running.store(false, std::memory_order_release);
        sceKernelWaitThreadEnd(g_thread, nullptr, nullptr);
        sceKernelDeleteThread(g_thread);
        g_thread = -1;
    }
    if (g_port.load(std::memory_order_relaxed) >= 0) {
        sceAudioOutReleasePort(g_port.load(std::memory_order_relaxed));
        g_port.store(-1, std::memory_order_relaxed);
    }
    final_lines(stats);
}

void audio_out_rest(AudioOutStats* stats) {
    if (!g_running.load(std::memory_order_acquire) || g_test_tone) return audio_out_close(stats);
    g_opened.store(false, std::memory_order_release);  // nobody pushes any more
    g_turn.store(Turn::Rest, std::memory_order_release);
    while (g_turn.load(std::memory_order_acquire) != Turn::Resting) sceKernelDelayThread(1000);
    final_lines(stats);
}

namespace {
void final_lines(AudioOutStats* stats) {
    // The producer must be stopped before close(): this is where the remaining
    // queued frames become residual rather than being silently replayed.
    g_frames_discarded.store(g_ring.queued_frames(), std::memory_order_relaxed);
    const AudioOutStats s = snapshot();
    char buf[384];
    std::snprintf(buf, sizeof buf,
                  "audio out final: capacity %llu frames (%llu samples), submitted %llu, accepted "
                  "%llu, played %llu, dropped %llu, silence %llu, queued %llu frames (%llu "
                  "samples), discarded %llu, underrun grains %llu, output errors %d",
                  static_cast<unsigned long long>(s.capacity_frames),
                  static_cast<unsigned long long>(s.capacity_samples),
                  static_cast<unsigned long long>(s.frames_submitted),
                  static_cast<unsigned long long>(s.frames_pushed),
                  static_cast<unsigned long long>(s.frames_played),
                  static_cast<unsigned long long>(s.frames_dropped),
                  static_cast<unsigned long long>(s.silence_frames),
                  static_cast<unsigned long long>(s.frames_queued),
                  static_cast<unsigned long long>(s.queued_samples),
                  static_cast<unsigned long long>(s.frames_discarded),
                  static_cast<unsigned long long>(s.underruns), s.output_errors);
    logf(buf);
    std::snprintf(buf, sizeof buf,
                  "audio out causes: pcm shortage grains %llu frames %llu, silent re-prime grains "
                  "%llu frames %llu",
                  static_cast<unsigned long long>(s.shortage_grains),
                  static_cast<unsigned long long>(s.shortage_frames),
                  static_cast<unsigned long long>(s.reprime_grains),
                  static_cast<unsigned long long>(s.reprime_frames));
    logf(buf);
    std::snprintf(buf, sizeof buf, "audio out timing: sink_gap_us=%llu shortage_queued=%u shortage_mix_low=%d",
                  (unsigned long long)g_max_push_gap, unsigned(g_short_queue), int(g_short_low));
    logf(buf);
    if (stats) *stats = s;
}
}  // namespace

AudioOutStats audio_out_stats() { return snapshot(); }

}  // namespace vita
}  // namespace amr
