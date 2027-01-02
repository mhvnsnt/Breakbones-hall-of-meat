// PS Vita audio output for the shared mixer.
//
// sceAudioOut is fed from a dedicated thread that drains a bounded lock-free
// single producer / single consumer ring written by the mixer. The
// port is opened at 48 kHz stereo with 1024-frame grains: one grain is 21.3 ms;
// the ring holds 16384 stereo frames (32768 int16 samples, 341 ms), so a slow
// frame or a short stall does not click. The 900-tick first-level run mixes
// 1600 frames per 1/30 s tick.
//
// The ring is a correct SPSC queue (src/core/audio_ring.h): only the producer
// advances the write index and only the drain thread advances the read index.
// A full ring drops new frames instead of evicting the oldest queued frame.
// The drain thread waits for one grain (8192 frames in threaded mode) before its first
// submission; after that, a short queue is zero-padded to one grain and the
// padding is counted separately from content. Threaded output counts the
// silent grains submitted while re-priming. Inline output sleeps when empty.
//
// Counter units are stereo frames (two int16 samples per frame). The counters
// are live-thread-safe atomics maintained by the ring and by the port state;
// audio_out_stats() returns a snapshot by value, not a reference to mutable
// shared state.
#pragma once

#include <cstddef>
#include <cstdint>

namespace amr {
namespace vita {

struct AudioOutStats {
    bool opened = false;
    int port = -1;
    int rate = 48000;
    int grain = 1024;
    uint64_t frames_pushed = 0;    // accepted into the ring (legacy name)
    uint64_t frames_played = 0;    // content frames copied out and submitted
    uint64_t overruns = 0;         // dropped frames; same value as frames_dropped
    uint64_t underruns = 0;        // all silent or padded grains (shortage + re-prime)
    int open_error = 0;
    int output_errors = 0;
    uint64_t nonzero_grains = 0;   // accepted by the port, excluding test tones

    // Explicit accounting added with the SPSC ring. All frame counts are
    // stereo frames; multiply by two for int16 samples.
    uint64_t frames_submitted = 0;  // requested by the mixer, including dropped
    uint64_t frames_dropped = 0;    // rejected because the ring was full
    uint64_t silence_frames = 0;    // all zero frames submitted (shortage + re-prime)
    // The two causes behind the totals above:
    uint64_t shortage_grains = 0;   // popped grains the ring could not fill with PCM
    uint64_t shortage_frames = 0;   // zero padding inside those grains
    uint64_t reprime_grains = 0;    // full silent grains while threaded mode rebuilds its reserve
    uint64_t reprime_frames = 0;    // reprime_grains * grain
    uint64_t frames_queued = 0;     // current ring occupancy at snapshot time
    uint64_t queued_samples = 0;    // frames_queued * 2 int16 samples
    uint64_t frames_discarded = 0;  // residual queued frames dropped at close
    size_t capacity_frames = 0;     // ring capacity in stereo frames
    size_t capacity_samples = 0;    // capacity in int16 samples (2 per frame)
};

// Opens the main audio port and starts the drain thread. `log` may be null.
bool audio_out_open(int rate, void (*log)(const char*), bool test_tone = false,
                    bool threaded_mix = false);
// Queues interleaved stereo s16 frames. Never blocks.
void audio_out_push(const int16_t* frames, size_t count);
// Stops the thread and releases the port; fills `stats` when given. The ring
// is not reset here so residual and final counters stay observable.
void audio_out_close(AudioOutStats* stats);
// Snapshot; safe to call while the drain thread is running.
AudioOutStats audio_out_stats();
// The world that played has gone. The port and its thread stay for the next one, without a sample to play; the counters end
// as at a close and begin again with the next open.
void audio_out_rest(AudioOutStats* stats);

}  // namespace vita
}  // namespace amr
