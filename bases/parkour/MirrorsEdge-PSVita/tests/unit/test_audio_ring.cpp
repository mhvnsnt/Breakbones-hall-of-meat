// Unit tests for the portable SPSC audio ring used by the Vita output thread.
// Synthetic frames only. The concurrent case uses one producer and one
// consumer exactly as audio_out.cpp does, with the ring full at the start so
// the drop-new path is exercised rather than assumed.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <thread>

#include "core/audio_ring.h"
#include "test.h"

using amr::AudioRing;

namespace {

int16_t sample_of(uint32_t seq, int channel) {
    return int16_t((seq >> (channel * 16)) & 0xffffu);
}

uint32_t seq_of(const int16_t* frame) {
    return uint32_t(uint16_t(frame[0])) | (uint32_t(uint16_t(frame[1])) << 16);
}

}  // namespace

TEST(audio_ring_empty_pop_is_padding) {
    AudioRing<8> ring;
    CHECK_EQ(ring.queued_frames(), size_t(0));

    int16_t out[6 * 2];
    std::memset(out, 0x7f, sizeof out);
    size_t padded = 99;
    CHECK_EQ(ring.pop(out, 6, &padded), size_t(0));
    CHECK_EQ(padded, size_t(6));
    for (int i = 0; i < 12; ++i) CHECK_EQ(out[i], int16_t(0));

    const amr::AudioRingStats s = ring.stats();
    CHECK_EQ(s.submitted_frames, uint64_t(0));
    CHECK_EQ(s.accepted_frames, uint64_t(0));
    CHECK_EQ(s.consumed_frames, uint64_t(0));
    CHECK_EQ(s.silence_frames, uint64_t(6));
    CHECK_EQ(s.underrun_grains, uint64_t(1));
    CHECK_EQ(s.queued_frames, uint64_t(0));
}

TEST(audio_ring_full_drops_new_and_preserves_order) {
    AudioRing<8> ring;
    int16_t first[8 * 2], second[8 * 2], out[8 * 2];
    for (uint32_t i = 0; i < 8; ++i) {
        first[i * 2] = sample_of(i, 0);
        first[i * 2 + 1] = sample_of(i, 1);
        second[i * 2] = sample_of(100 + i, 0);
        second[i * 2 + 1] = sample_of(100 + i, 1);
    }

    CHECK_EQ(ring.push(first, 8), size_t(8));
    CHECK_EQ(ring.push(second, 8), size_t(0));
    CHECK_EQ(ring.queued_frames(), size_t(8));

    size_t padded = 0;
    CHECK_EQ(ring.pop(out, 8, &padded), size_t(8));
    CHECK_EQ(padded, size_t(0));
    for (uint32_t i = 0; i < 8; ++i) CHECK_EQ(seq_of(&out[i * 2]), i);

    const amr::AudioRingStats s = ring.stats();
    CHECK_EQ(s.submitted_frames, uint64_t(16));
    CHECK_EQ(s.accepted_frames, uint64_t(8));
    CHECK_EQ(s.dropped_frames, uint64_t(8));
    CHECK_EQ(s.consumed_frames, uint64_t(8));
    CHECK_EQ(s.queued_frames, uint64_t(0));
    CHECK_EQ(s.high_water_frames, uint64_t(8));
}

TEST(audio_ring_partial_push_keeps_whole_pairs) {
    AudioRing<8> ring;
    int16_t a[6 * 2], b[5 * 2], out[8 * 2];
    for (uint32_t i = 0; i < 6; ++i) {
        a[i * 2] = sample_of(i, 0);
        a[i * 2 + 1] = sample_of(i, 1);
    }
    for (uint32_t i = 0; i < 5; ++i) {
        b[i * 2] = sample_of(50 + i, 0);
        b[i * 2 + 1] = sample_of(50 + i, 1);
    }

    CHECK_EQ(ring.push(a, 6), size_t(6));
    CHECK_EQ(ring.push(b, 5), size_t(2));
    CHECK_EQ(ring.queued_frames(), size_t(8));

    size_t padded = 0;
    CHECK_EQ(ring.pop(out, 8, &padded), size_t(8));
    CHECK_EQ(padded, size_t(0));
    for (uint32_t i = 0; i < 6; ++i) CHECK_EQ(seq_of(&out[i * 2]), i);
    CHECK_EQ(seq_of(&out[6 * 2]), uint32_t(50));
    CHECK_EQ(seq_of(&out[7 * 2]), uint32_t(51));

    const amr::AudioRingStats s = ring.stats();
    CHECK_EQ(s.submitted_frames, uint64_t(11));
    CHECK_EQ(s.accepted_frames, uint64_t(8));
    CHECK_EQ(s.dropped_frames, uint64_t(3));
    CHECK_EQ(s.consumed_frames, uint64_t(8));
}

TEST(audio_ring_wraps_storage_and_tracks_padding) {
    AudioRing<8> ring;
    uint32_t seq = 0;
    uint64_t padded_total = 0, content_total = 0;
    int16_t in[5 * 2], out[7 * 2];

    for (int cycle = 0; cycle < 100; ++cycle) {
        for (uint32_t i = 0; i < 5; ++i, ++seq) {
            in[i * 2] = sample_of(seq, 0);
            in[i * 2 + 1] = sample_of(seq, 1);
        }
        CHECK_EQ(ring.push(in, 5), size_t(5));

        size_t padded = 0;
        const uint32_t before = seq - 5;
        CHECK_EQ(ring.pop(out, 7, &padded), size_t(5));
        CHECK_EQ(padded, size_t(2));
        for (uint32_t i = 0; i < 5; ++i) CHECK_EQ(seq_of(&out[i * 2]), before + i);
        CHECK_EQ(out[5 * 2], int16_t(0));
        CHECK_EQ(out[6 * 2 + 1], int16_t(0));
        padded_total += padded;
        content_total += 5;
        CHECK_EQ(ring.queued_frames(), size_t(0));
    }

    const amr::AudioRingStats s = ring.stats();
    CHECK_EQ(s.submitted_frames, uint64_t(500));
    CHECK_EQ(s.accepted_frames, uint64_t(500));
    CHECK_EQ(s.dropped_frames, uint64_t(0));
    CHECK_EQ(s.consumed_frames, content_total);
    CHECK_EQ(s.silence_frames, padded_total);
    CHECK_EQ(s.underrun_grains, uint64_t(100));
    CHECK_EQ(s.queued_frames, uint64_t(0));
    CHECK_EQ(s.high_water_frames, uint64_t(5));
}

TEST(audio_ring_order_across_wrap_boundary) {
    AudioRing<8> ring;
    int16_t in[6 * 2], more[5 * 2], out[7 * 2];
    for (uint32_t i = 0; i < 6; ++i) {
        in[i * 2] = sample_of(i, 0);
        in[i * 2 + 1] = sample_of(i, 1);
    }
    for (uint32_t i = 0; i < 5; ++i) {
        more[i * 2] = sample_of(6 + i, 0);
        more[i * 2 + 1] = sample_of(6 + i, 1);
    }

    CHECK_EQ(ring.push(in, 6), size_t(6));
    CHECK_EQ(ring.pop(out, 4), size_t(4));  // read 4, two frames remain at slots 4,5
    CHECK_EQ(ring.push(more, 5), size_t(5)); // writes slots 6,7,0,1,2
    CHECK_EQ(ring.queued_frames(), size_t(7));

    size_t padded = 0;
    CHECK_EQ(ring.pop(out, 7, &padded), size_t(7));
    CHECK_EQ(padded, size_t(0));
    for (uint32_t i = 0; i < 7; ++i) CHECK_EQ(seq_of(&out[i * 2]), 4 + i);
    CHECK_EQ(ring.queued_frames(), size_t(0));
}

TEST(audio_ring_reset_requires_quiescent_ring) {
    AudioRing<8> ring;
    int16_t in[8 * 2];
    for (uint32_t i = 0; i < 8; ++i) {
        in[i * 2] = sample_of(i, 0);
        in[i * 2 + 1] = sample_of(i, 1);
    }
    CHECK_EQ(ring.push(in, 8), size_t(8));
    ring.reset();
    CHECK_EQ(ring.queued_frames(), size_t(0));
    const amr::AudioRingStats s = ring.stats();
    CHECK_EQ(s.submitted_frames, uint64_t(0));
    CHECK_EQ(s.accepted_frames, uint64_t(0));
    CHECK_EQ(s.consumed_frames, uint64_t(0));
    CHECK_EQ(s.dropped_frames, uint64_t(0));

    int16_t out[2 * 2];
    CHECK_EQ(ring.push(in, 2), size_t(2));
    CHECK_EQ(ring.pop(out, 2), size_t(2));
    CHECK_EQ(seq_of(out), uint32_t(0));
    CHECK_EQ(seq_of(&out[2]), uint32_t(1));
}

TEST(audio_ring_keeps_stereo_pair_together) {
    AudioRing<8> ring;
    int16_t in[5 * 2], out[5 * 2];
    uint32_t seq = 0;
    for (int cycle = 0; cycle < 100; ++cycle) {
        for (uint32_t i = 0; i < 5; ++i, ++seq) {
            const int16_t left = int16_t(seq * 3u + 1u);
            in[i * 2] = left;
            in[i * 2 + 1] = int16_t(-int32_t(left) - 1);
        }
        CHECK_EQ(ring.push(in, 5), size_t(5));
        CHECK_EQ(ring.pop(out, 5), size_t(5));
        for (uint32_t i = 0; i < 5; ++i) {
            const int v = out[i * 2];
            CHECK_EQ(int(out[i * 2 + 1]), -v - 1);
        }
    }
    CHECK_EQ(ring.queued_frames(), size_t(0));
}

TEST(audio_ring_spsc_stress_with_forced_full) {
    constexpr size_t kCapacity = 64;
    constexpr size_t kBlock = 37;
    constexpr size_t kPop = 29;
    constexpr uint32_t kTotal = 100000;
    AudioRing<kCapacity> ring;

    std::atomic<bool> consumer_started{false};
    std::atomic<bool> initially_full{false};
    std::atomic<bool> producer_done{false};
    std::atomic<bool> pair_or_order_error{false};
    std::atomic<bool> first_error{false};
    std::atomic<bool> stats_error{false};
    std::atomic<bool> stop_observer{false};
    std::atomic<uint64_t> gaps{0};
    std::atomic<uint64_t> consumed{0};
    std::atomic<uint32_t> last_seq{0};

    std::thread producer([&]() {
        uint32_t seq = 0;
        int16_t block[kBlock * 2];
        int pushes = 0;

        auto push_block = [&]() {
            const uint32_t n = (kTotal - seq) < kBlock ? (kTotal - seq) : uint32_t(kBlock);
            for (uint32_t i = 0; i < n; ++i) {
                block[i * 2] = sample_of(seq + i, 0);
                block[i * 2 + 1] = sample_of(seq + i, 1);
            }
            ring.push(block, n);
            seq += n;
            ++pushes;
        };

        // Two blocks fill the 64-frame ring and reject the tail of the second.
        push_block();
        push_block();
        initially_full.store(true, std::memory_order_release);
        while (!consumer_started.load(std::memory_order_acquire))
            std::this_thread::sleep_for(std::chrono::microseconds(50));

        while (seq < kTotal) {
            push_block();
            // Give the consumer time to interleave across thousands of wraps.
            if ((pushes & 15) == 0)
                std::this_thread::sleep_for(std::chrono::microseconds(100));
        }
        producer_done.store(true, std::memory_order_release);
    });

    std::thread consumer([&]() {
        int16_t out[kPop * 2];
        uint32_t last = 0;
        bool first = true;
        // Do not drain before the producer has actually forced the full-ring
        // path; thread scheduling alone does not establish that precondition.
        while (!initially_full.load(std::memory_order_acquire))
            std::this_thread::sleep_for(std::chrono::microseconds(50));
        consumer_started.store(true, std::memory_order_release);
        for (;;) {
            size_t padded = 0;
            const size_t n = ring.pop(out, kPop, &padded);
            for (size_t i = 0; i < n; ++i) {
                const uint32_t seq = seq_of(&out[i * 2]);
                if (first) {
                    if (seq != 0) first_error.store(true, std::memory_order_relaxed);
                    first = false;
                } else if (seq <= last) {
                    pair_or_order_error.store(true, std::memory_order_relaxed);
                } else {
                    gaps.fetch_add(seq - last - 1, std::memory_order_relaxed);
                }
                last = seq;
                consumed.fetch_add(1, std::memory_order_relaxed);
            }
            if (producer_done.load(std::memory_order_acquire) &&
                ring.queued_frames() == 0 && n == 0)
                break;
            if (n == 0) std::this_thread::sleep_for(std::chrono::microseconds(50));
        }
        last_seq.store(last, std::memory_order_release);
    });

    std::thread observer([&]() {
        while (!stop_observer.load(std::memory_order_acquire)) {
            const amr::AudioRingStats s = ring.stats();
            if (s.queued_frames > uint64_t(kCapacity) ||
                s.high_water_frames > uint64_t(kCapacity))
                stats_error.store(true, std::memory_order_relaxed);
            std::this_thread::sleep_for(std::chrono::microseconds(100));
        }
    });

    producer.join();
    consumer.join();
    stop_observer.store(true, std::memory_order_release);
    observer.join();

    const amr::AudioRingStats s = ring.stats();
    const uint32_t last = last_seq.load(std::memory_order_acquire);
    const uint64_t missing_after_last = uint64_t(kTotal) - 1u - uint64_t(last);

    CHECK(!first_error.load(std::memory_order_relaxed));
    CHECK(!pair_or_order_error.load(std::memory_order_relaxed));
    CHECK(!stats_error.load(std::memory_order_relaxed));
    CHECK_EQ(s.submitted_frames, uint64_t(kTotal));
    CHECK_EQ(s.accepted_frames + s.dropped_frames, uint64_t(kTotal));
    CHECK_EQ(s.consumed_frames, s.accepted_frames);
    CHECK_EQ(consumed.load(std::memory_order_relaxed), s.accepted_frames);
    CHECK_EQ(s.queued_frames, uint64_t(0));
    CHECK(s.dropped_frames > 0);
    CHECK(s.high_water_frames <= uint64_t(kCapacity));
    CHECK_EQ(gaps.load(std::memory_order_relaxed),
             s.dropped_frames - missing_after_last);
}

TEST(audio_ring_reprime_after_shortage) {
    using namespace amr;
    constexpr auto grain = kAudioOutputGrainFrames;
    CHECK_EQ(audio_prefill_frames(kAudioThreadPrerollFrames, false), 8 * grain);
    CHECK_EQ(audio_prefill_frames(kAudioThreadPrerollFrames, true), 4 * grain);
    CHECK_EQ(audio_prefill_frames(grain, true), grain);
    CHECK_EQ(audio_reserve_frames(6 * grain - 1, 0), grain);
    CHECK_EQ(audio_reserve_frames(6 * grain, 0), 0u);
}
