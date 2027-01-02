#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <numeric>
#include <stdexcept>
#include <string>
#include <vector>

#include "vita/level_resident.h"
#include "vita/light_storage.h"

namespace amr::vita::levels {

// The rows of a pack that hold a level. One without a picture needs no place, so no row has to name it.
inline uint64_t rows_of(const std::map<std::string, uint64_t>& members, const std::string& level, bool drawn) {
    const auto found = members.find(level);
    if (found != members.end()) return found->second;
    if (drawn) throw std::runtime_error(level + " has a picture and is in no row of levels");
    return 0;
}

// Each list describes usable holes after persistent allocations. Preserve
// their order and never coalesce across a hole. All three are kernel banks,
// so a newlib allocation cannot contribute to any of them.
struct LevelBudget {
    std::array<std::vector<uint32_t>, 3> free;
    unsigned zone_blocks = 0;
    uint32_t video_limit = UINT32_MAX;
    bool phy_lights = true;
};

// The old post-upload samples include scene depth in user memory and no
// light block. Model successful first-choice GXM allocations, each rounded
// separately. Explicit --free spans already reflect these allocations.
constexpr auto release_light = LightStorage::plan(me_default_haze, me_default_bloom, false, me_default_cheap, false);
constexpr bool release_depth = video_depth(me_default_haze, me_default_bloom, true);
constexpr uint32_t release_video = surface_bytes(release_light.bytes, true) +
                                   (release_depth ? surface_bytes(depth_bytes(960, 544), true) : 0);
constexpr uint32_t release_user_released = release_depth ? surface_bytes(depth_bytes(960, 544), false) : 0;
// The original diffuse measurements already paid for depth and the haze-only block.
constexpr uint32_t haze_video = surface_bytes(LightStorage::plan(true, false, false, false, false).bytes, true) +
                                surface_bytes(depth_bytes(960, 544), true);
constexpr uint32_t fog_video = surface_bytes(LightStorage::picture, true);
constexpr uint32_t diffuse_reserve = objectives_video + 2 * MiB;

// One surface must fit one hole. Reject insufficient spans before subtracting unsigned bytes.
inline void charge_video(LevelBudget& profile, uint32_t bytes) {
    auto& video = profile.free[unsigned(Memory::Video)];
    auto it = std::find_if(video.begin(), video.end(), [bytes](auto n) { return n >= bytes; });
    if (it == video.end()) throw std::runtime_error("no CDRAM span for post-processing");
    *it -= bytes;
}

// Flight g28-f2.log, before_pools with haze off. The HUD, cast and
// render buffers are already charged. Only move depth and add the light block.
inline LevelBudget flight_estimate() {
    LevelBudget p;
    p.free[0] = {82*MiB - release_video};
    p.free[1] = {26*MiB};
    p.free[2] = {50*MiB + release_user_released};
    return p;
}

struct BudgetAllocator final : Allocator {
    explicit BudgetAllocator(const LevelBudget& profile) : remaining(profile.free) {}
    std::array<std::vector<uint32_t>, 3> remaining;
    uint32_t peak[3]{};

    size_t contiguous_free() const override { return available(Memory::Contiguous); }

    bool take(Block& block) override {
        auto i = unsigned(block.memory);
        for (auto& hole : remaining[i]) {
            if (hole < block.reserved()) continue;
            block.id = int(&hole - remaining[i].data());
            hole -= block.reserved();
            peak[i] += block.reserved();
            return true;
        }
        return false;
    }

    void give(Block& block) override {
        remaining[unsigned(block.memory)][block.id] += block.reserved();
        peak[unsigned(block.memory)] -= block.reserved();
    }

    size_t available(Memory bank) const {
        const auto& holes = remaining[unsigned(bank)];
        return std::accumulate(holes.begin(), holes.end(), size_t(0));
    }

    uint32_t largest(unsigned i) const {
        const auto& holes = remaining[i];
        return holes.empty() ? 0 : *std::max_element(holes.begin(), holes.end());
    }
};

inline bool admit(const Header& h, const LevelBudget& profile, BudgetAllocator& memory,
                  Pools& pools, Log log = nullptr, const Directory* layout = nullptr) {
    if (profile.zone_blocks) return false;
    // At before_pools the reader, render and snapshot workers have not
    // started yet. Their stacks are outside the already reserved newlib heap.
    for (unsigned bytes : {128u*1024, 256u*1024, 256u*1024}) {
        auto& user = memory.remaining[2];
        auto it = std::find_if(user.begin(), user.end(), [&](auto n) { return n >= bytes; });
        if (it == user.end()) return false;
        *it -= bytes;
    }
    const auto limit = level_video_limit(memory.available(Memory::Video), profile.video_limit);
    if (!pools.init(h, limit, profile.phy_lights, log, layout)) return false;
    // The page must fit a single span. The remaining reserve may be fragmented.
    return memory.largest(unsigned(Memory::Video)) >= objectives_video &&
           memory.available(Memory::Video) >= video_reserve;
}

} // namespace amr::vita::levels
