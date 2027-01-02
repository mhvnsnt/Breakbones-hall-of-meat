// Bounded single-producer / single-consumer queue for interleaved stereo s16
// frames. The queue owns its storage inline, so its memory use is fixed at
// compile time; push() never allocates and never blocks.
//
// Ownership and ordering
// ----------------------
// Exactly one producer calls push() and exactly one consumer calls pop().
// The producer is the only writer of write_ and the producer counters; the
// consumer is the only writer of read_ and the consumer counters. A plain
// sample slot is written only by the producer and read only by the consumer,
// and the two index publications order those accesses:
//
//   producer:  write samples -> write_.store(w, release)
//   consumer:  write_.load(acquire) -> read samples
//   consumer:  read_ .store(r, release) after copying
//   producer:  read_ .load(acquire) before overwriting a slot
//
// Therefore the producer cannot reuse a slot before the consumer has finished
// copying it, and the consumer cannot observe a slot before its samples are
// visible. Only the consumer advances read_ (the old code advanced it from the
// producer on overflow, which broke that invariant).
//
// Policies
// --------
// Full queue: drop new frames. push() accepts as many whole stereo frames as
// fit and reports the rest as dropped; it never evicts queued data. Partial
// acceptance never splits a stereo pair.
// Empty/short queue: pop() zero-fills the requested output and counts those
// frames as silence. Padding does not advance read_ and is not counted as
// consumed content, so it cannot hide or inflate queue accounting.
//
// Counters are stereo frame counts (one frame = two int16 samples). Each is
// written by one side only and read with relaxed atomics: a snapshot taken
// while both threads run can be a few frames stale, but no counter is a plain
// value shared across threads. Counter wrap is modulo 2^64; at 48 kHz that is
// about 12 million years, so sessions are effectively unbounded.
//
// reset() and any clear of the queue require both threads to be stopped. The
// Vita output backend resets before starting its drain thread and never resets
// on close, so the final snapshot still shows residual queued frames.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace amr {

constexpr size_t kAudioOutputGrainFrames = 1024;
constexpr size_t kAudioOutputRingFrames = 16384;
constexpr size_t kAudioThreadPrerollFrames = 8192;

// Start with the full reserve. After a shortage the port is already running.
inline size_t audio_prefill_frames(size_t prefill, bool playback_started) {
    return playback_started ? std::min(prefill, 4 * kAudioOutputGrainFrames) : prefill;
}

// A slow fixed-step replay may supply 1600 frames while the port uses
// 2400. Leave two grains of hysteresis for normal presentation jitter.
// Bound extra work to one 50 ms interval and the live sink's block limit.
// `waiting`: frames of the game ticks that the mixer has received and not yet
// mixed. A late mixer finds a short queue, but that sound is on its way. Without
// it every late tick gets extra frames, which make the mixer later still, and
// all of them stay in the queue once it has caught up.
inline uint32_t audio_reserve_frames(size_t queued, uint32_t incoming, uint32_t waiting = 0) {
    constexpr size_t low = kAudioThreadPrerollFrames - 2 * kAudioOutputGrainFrames;
    // Between game ticks replenish one grain only below the emergency
    // watermark. Ten-millisecond wakeups leave several device periods spare.
    if (!incoming) return queued < 6 * kAudioOutputGrainFrames ? kAudioOutputGrainFrames : 0;
    queued += waiting;
    if (incoming >= 4800 || queued + incoming >= low) return 0;
    const auto deficit = uint32_t(low - queued - incoming);
    return std::min(deficit, std::min(2400u, 4800u - incoming));
}

// Snapshot of a ring's monotonic counters. All fields are frames, not samples.
struct AudioRingStats {
    uint64_t submitted_frames = 0;  // push() requested, including dropped
    uint64_t accepted_frames = 0;   // copied into the ring
    uint64_t dropped_frames = 0;    // rejected because the ring was full
    uint64_t consumed_frames = 0;   // copied out by pop() as real content
    uint64_t silence_frames = 0;    // zero padding written by pop()
    uint64_t underrun_grains = 0;   // pop() calls that needed any padding
    uint64_t queued_frames = 0;     // current occupancy at snapshot time
    uint64_t high_water_frames = 0; // largest occupancy observed by push()
};

template <size_t CapacityFrames>
class AudioRing {
public:
    static_assert(CapacityFrames > 0, "audio ring needs at least one frame");
    static_assert((CapacityFrames & (CapacityFrames - 1)) == 0,
                  "audio ring capacity must be a power of two");
    static constexpr size_t kChannels = 2;
    static constexpr size_t kCapacityFrames = CapacityFrames;

    AudioRing() = default;
    AudioRing(const AudioRing&) = delete;
    AudioRing& operator=(const AudioRing&) = delete;

    static constexpr size_t capacity_frames() { return CapacityFrames; }

    // Producer only, while the consumer is stopped.
    void reset() {
        write_.store(0, std::memory_order_relaxed);
        read_.store(0, std::memory_order_relaxed);
        submitted_.store(0, std::memory_order_relaxed);
        accepted_.store(0, std::memory_order_relaxed);
        dropped_.store(0, std::memory_order_relaxed);
        consumed_.store(0, std::memory_order_relaxed);
        silence_.store(0, std::memory_order_relaxed);
        underrun_grains_.store(0, std::memory_order_relaxed);
        high_water_.store(0, std::memory_order_relaxed);
    }

    // Producer only. Queues `count` interleaved stereo frames. Returns the
    // number accepted; the remainder is counted as dropped. Never blocks.
    size_t push(const int16_t* frames, size_t count) {
        if (!frames || count == 0) return 0;
        submitted_.fetch_add(count, std::memory_order_relaxed);

        const uint64_t w = write_.load(std::memory_order_relaxed);
        const uint64_t r = read_.load(std::memory_order_acquire);
        const size_t used = static_cast<size_t>(w - r);
        const size_t free_frames = used >= CapacityFrames ? 0 : CapacityFrames - used;
        const size_t take = count < free_frames ? count : free_frames;

        for (size_t i = 0; i < take; ++i) {
            const size_t slot = static_cast<size_t>((w + i) & (CapacityFrames - 1));
            data_[slot * kChannels] = frames[i * kChannels];
            data_[slot * kChannels + 1] = frames[i * kChannels + 1];
        }
        if (take) {
            write_.store(w + take, std::memory_order_release);
            accepted_.fetch_add(take, std::memory_order_relaxed);
            const uint64_t queued = w + take - r;
            const uint64_t high = high_water_.load(std::memory_order_relaxed);
            if (queued > high) high_water_.store(queued, std::memory_order_relaxed);
        }
        if (take < count) dropped_.fetch_add(count - take, std::memory_order_relaxed);
        return take;
    }

    // Consumer only. Copies up to `want` frames to `out`, zero-fills the rest,
    // and returns the number of real content frames copied. `padded` receives
    // the number of zero frames written, if non-null. Never blocks.
    size_t pop(int16_t* out, size_t want, size_t* padded = nullptr) {
        if (!out || want == 0) {
            if (padded) *padded = 0;
            return 0;
        }

        const uint64_t r = read_.load(std::memory_order_relaxed);
        const uint64_t w = write_.load(std::memory_order_acquire);
        size_t available = static_cast<size_t>(w - r);
        if (available > CapacityFrames) available = CapacityFrames;
        const size_t take = available < want ? available : want;

        for (size_t i = 0; i < take; ++i) {
            const size_t slot = static_cast<size_t>((r + i) & (CapacityFrames - 1));
            out[i * kChannels] = data_[slot * kChannels];
            out[i * kChannels + 1] = data_[slot * kChannels + 1];
        }
        if (take) {
            read_.store(r + take, std::memory_order_release);
            consumed_.fetch_add(take, std::memory_order_relaxed);
        }

        const size_t quiet = want - take;
        if (quiet) {
            std::memset(out + take * kChannels, 0, quiet * kChannels * sizeof(int16_t));
            silence_.fetch_add(quiet, std::memory_order_relaxed);
            underrun_grains_.fetch_add(1, std::memory_order_relaxed);
        }
        if (padded) *padded = quiet;
        return take;
    }

    // Any thread. Consistent-enough occupancy snapshot: retries if the
    // consumer moved read_ while the pair was sampled. The producer may add
    // frames after write_ is read, which only makes the result conservative.
    size_t queued_frames() const {
        for (;;) {
            const uint64_t r1 = read_.load(std::memory_order_acquire);
            const uint64_t w = write_.load(std::memory_order_acquire);
            const uint64_t r2 = read_.load(std::memory_order_acquire);
            if (r1 != r2) continue;
            const uint64_t used = w - r1;
            return used > CapacityFrames ? static_cast<size_t>(CapacityFrames)
                                         : static_cast<size_t>(used);
        }
    }

    AudioRingStats stats() const {
        AudioRingStats s;
        s.submitted_frames = submitted_.load(std::memory_order_relaxed);
        s.accepted_frames = accepted_.load(std::memory_order_relaxed);
        s.dropped_frames = dropped_.load(std::memory_order_relaxed);
        s.consumed_frames = consumed_.load(std::memory_order_relaxed);
        s.silence_frames = silence_.load(std::memory_order_relaxed);
        s.underrun_grains = underrun_grains_.load(std::memory_order_relaxed);
        s.queued_frames = queued_frames();
        s.high_water_frames = high_water_.load(std::memory_order_relaxed);
        return s;
    }

private:
    // The two indices are the cross-thread publication points. Keep them on
    // separate cache lines so producer and consumer do not invalidate each
    // other's line on every grain.
    alignas(64) std::atomic<uint64_t> write_{0};
    alignas(64) std::atomic<uint64_t> read_{0};

    // Each counter below has exactly one writer: submitted/accepted/dropped/
    // high_water on the producer, consumed/silence/underrun on the consumer.
    std::atomic<uint64_t> submitted_{0};
    std::atomic<uint64_t> accepted_{0};
    std::atomic<uint64_t> dropped_{0};
    std::atomic<uint64_t> high_water_{0};
    std::atomic<uint64_t> consumed_{0};
    std::atomic<uint64_t> silence_{0};
    std::atomic<uint64_t> underrun_grains_{0};

    std::array<int16_t, CapacityFrames * kChannels> data_{};
};

}  // namespace amr
