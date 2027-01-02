#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>
#include "vita/post_lut.h"

namespace amr::vita {

// Serial zero is the empty bank. A drained bank can still contain a useful exposure sample.
struct PipelineSerial {
    unsigned submitted[2]{}, done = 0;
    static constexpr unsigned banks(bool enabled) { return enabled ? 2 : 1; }
    static bool evictable(unsigned use, unsigned recording, unsigned completed, bool pipeline) {
        return use != recording && (!pipeline || use <= completed);
    }
    void submit(unsigned next) { submitted[next & 1] = next; }
    void complete(unsigned serial) { done = std::max(done, serial); }
    bool writable(unsigned last_use) const { return last_use <= done; }
    unsigned acquire(unsigned next) const {
        const auto old = submitted[next & 1];
        return writable(old) ? 0 : old;
    }
    unsigned sample(unsigned next) const {
        const auto old = submitted[next & 1];
        return next > 2 && old == next - 2 && writable(old) ? old : 0;
    }
};

// Pixels belong to the surface bank. Copy the CPU state, as the next tick changes it in place.
struct PipelineSample {
    PostLut::SceneSample view{};
    float tint[3]{}, exposure = 1;
    void save(PostLut::SceneSample source, float gain) {
        view = source;
        exposure = gain;
        if (source.tint) {
            std::copy_n(source.tint, 3, tint);
            view.tint = tint;
        }
    }
};

// One bit per 256 bytes. One older generation can still read the shared index arena.
// Include every possible reader (even culled world draws). Invalid ranges force a wait.
class PipelinePages {
    std::vector<uint32_t> bits_;
    size_t size_ = 0;
    bool unknown_ = false;
public:
    size_t bytes() const { return bits_.size() * sizeof(uint32_t); }
    void reset(size_t bytes) {
        size_ = bytes;
        bits_.assign((bytes + 8191) / 8192, 0);
        unknown_ = false;
    }
    void read(size_t offset, size_t length) {
        if (offset > size_ || length > size_ - offset) { unknown_ = true; return; }
        if (!length) return;
        for (auto i = offset / 256; i <= (offset + length - 1) / 256; ++i)
            bits_[i >> 5] |= 1u << (i & 31);
    }
    bool collision(size_t offset, size_t length) const {
        if (unknown_ || offset > size_ || length > size_ - offset) return true;
        if (!length) return false;
        for (auto i = offset / 256; i <= (offset + length - 1) / 256; ++i)
            if (bits_[i >> 5] & (1u << (i & 31))) return true;
        return false;
    }
};

} // namespace amr::vita
