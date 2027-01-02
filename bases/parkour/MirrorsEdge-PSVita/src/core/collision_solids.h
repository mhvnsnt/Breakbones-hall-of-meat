// The solids section of ALC3 version 5: the level BSP with its leaf hulls, and the convex hulls of meshes and brushes.
#pragma once
#include "collision_instanced.h"

#include <string>

namespace amr::alc3 {

// Checks every record before a query may use it, sets the arrays in `view` and moves `at` behind the section.
// `end` is where the arrays of the image stop, `triangles` the count of the level.
bool prepare_solids(View& view, size_t& at, size_t end, const uint8_t* image, uint32_t triangles, bool* terrain,
                    std::string* error);

struct BspContact {
    bool hit = false;
    float time = 0.f;  // of the move, before the pull-back of UModel::LineCheck. Below 1, or a little above, see `late`.
    Vec3 normal{0, 0, 0};
    int32_t triangle = -1;  // of the level, on the side that was met
};
// A moving box against the level BSP: the walk of the tree 0x00f0b460 and box_bsp_check at each solid leaf. The PC takes
// the pull-back from the time before it compares it with the end of the move, so a solid that lies less than the
// pull-back past the end is a contact too: `late` asks for those, with a time from 1 on.
BspContact bsp_box(const View& view, const Vec3& start, const Vec3& motion, const Vec3& half, bool late);

// A line against the same tree, the walk 0x00f0af50: it stops at the first solid leaf. `node` is the last plane it crossed. The
// time is that of the place along the line (0x00f0c56f), before the pull-back.
struct BspRay {
    bool hit = false;
    float time = 0.f;
    Vec3 normal{0, 0, 0};  // against the line
    int32_t node = 0;
};
BspRay bsp_ray(const View& view, const Vec3& start, const Vec3& end);

// Does a box, or a point when `half` is 0, stand in the solid of the level (UModel::PointCheck 0x00f0ad30). `aside` is where
// the PC would put it.
bool bsp_point(const View& view, const Vec3& at, const Vec3& half, Vec3* aside, Vec3* normal);

}  // namespace amr::alc3
