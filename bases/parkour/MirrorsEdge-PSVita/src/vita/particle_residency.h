#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "vita/level_resident.h"

namespace amr::vita {

constexpr size_t particle_page_bytes = levels::MiB / 4;
constexpr size_t particle_arena_limit = 4 * levels::MiB;

inline size_t particle_video_room(size_t available) {
    return levels::level_video_limit(available, particle_arena_limit);
}

struct ParticleResidency {
    uint64_t requested = 0;
    size_t reserved = 0, used = 0, loaded = 0;
    bool contiguous = false;
};

// One new block at most per publication. Existing pictures stay at their
// GPU addresses. The limit includes unused tails and PHYCONT padding.
struct ParticleArena {
    static constexpr size_t capacity = particle_arena_limit / particle_page_bytes;
    struct Block { size_t size = 0, used = 0; };
    std::array<Block, capacity> blocks{};
    size_t count = 0, reserved = 0;

    template<class Allocate>
    void grow(uint64_t request, size_t free_video, Allocate allocate, ParticleResidency& result) {
        const size_t room = particle_arena_limit - reserved;
        const size_t bounded = request > room ? room : size_t(request);
        const size_t video = particle_video_room(free_video);
        size_t last_phy = 0;
        for (size_t bytes = (bounded + particle_page_bytes - 1) / particle_page_bytes * particle_page_bytes;
             bytes; bytes -= particle_page_bytes) {
            if (bytes <= video && allocate(count, bytes, false)) {
                result.reserved = bytes;
                break;
            }
            const size_t phy = (bytes + levels::MiB - 1) / levels::MiB * levels::MiB;
            if (phy > room || phy == last_phy) continue;
            last_phy = phy;
            if (allocate(count, phy, true)) {
                result.reserved = phy;
                result.contiguous = true;
                break;
            }
        }
        if (result.reserved) {
            blocks[count++].size = result.reserved;
            reserved += result.reserved;
        }
    }

    // Distinct files from ParticleLife::picture_files. Scan returns zero
    // for resident or failed entries. Never read a payload that cannot fit.
    template<class Files, class Scan, class Allocate, class Upload>
    ParticleResidency preload(const Files& files, size_t free_video, Scan scan, Allocate allocate, Upload upload) {
        ParticleResidency result;
        struct Pending { size_t index, bytes; };
        std::vector<Pending> pending;
        uint64_t extra = 0;
        const auto place = [&](size_t i, size_t bytes) {
            for (size_t b = 0; b < count; ++b) {
                auto& block = blocks[b];
                if (bytes > block.size - block.used) continue;
                if (upload(files[i], b, block.used)) {
                    block.used += bytes;
                    result.used += bytes;
                    ++result.loaded;
                }
                return true; // attempted once even if the transfer failed
            }
            return false;
        };
        for (size_t i = 0; i < files.size(); ++i) {
            const size_t bytes = scan(files[i]);
            result.requested += bytes;
            if (bytes && !place(i, bytes)) {
                pending.push_back({i, bytes});
                extra += bytes;
            }
        }
        if (extra) {
            grow(extra, free_video, allocate, result);
            for (const auto& file : pending) place(file.index, file.bytes);
        }
        return result;
    }
};

} // namespace amr::vita
