#pragma once

#include <cstdint>
#include <functional>
#include <vector>

#include "vm.h"  // Vec3

namespace amr {

// Which of the things that a box meets does the octree of the PC visit first? A check that takes any contact (0x200) stops
// there. We keep no octree: its shape follows from how many things lie in each of its cells.
struct OctreeThing {
    Vec3 lo, hi;     // the bounds of the component
    uint64_t order;  // when it entered the octree
    bool moves;      // lies in one cell only: the smallest that holds all of it
};
// `count(lo, hi, enough)` says how many things touch a cell, and may stop at `enough`. Returns an index of `things`.
size_t first_in_octree(const std::vector<OctreeThing>& things, const Vec3& start, const Vec3& end, const Vec3& extent,
                       const std::function<size_t(const Vec3& lo, const Vec3& hi, size_t enough)>& count);

}  // namespace amr
