// A moving box against one leaf hull of the level BSP, as the PC game works it out (GOG 0x00f0b460, box branch of
// UModel::LineCheck 0x00f0c3b0).
#pragma once
#include "vm.h"  // Vec3

#include <cstdint>

namespace amr {

struct BspPlane {
    Vec3 normal;  // out of the solid
    float w;
};

// In world space: the model of a level has no owner that turns it.
struct BspHullView {
    const BspPlane* planes;
    uint32_t plane_count;
    Vec3 low, high;  // the bounds that the package stores behind the planes
};

struct BspAnswer {
    enum Kind : uint8_t { Miss, Entry };
    Kind kind = Miss;
    float time = 0.f;  // below 0 when the box entered the hull before the move, but not more than one move ago
    Vec3 normal{0, 0, 0};
};

// limit: the time of the last hull that was hit, 2 for the first. A box that starts inside is no contact of its own:
// a plane it is moving into counts from the start while its centre is still in front of that plane.
BspAnswer box_bsp_check(const BspHullView& hull, const Vec3& start, const Vec3& end, const Vec3& half, float limit = 2.f);

// The same solid for a box that stands still (0x00f09f20). The box keeps the side where its middle is closest to a plane of
// any hull it is tested against, also of one that it does not touch in the end.
struct BspPlace {
    const Vec3 &at, &half;
    Vec3 aside = at, normal{0, 0, 0};
    float closest = 100000.f;
    bool plane(const BspPlane& p);  // 0x00f091b0. false: the box is clear of the solid
};
bool box_bsp_place(const BspHullView& hull, BspPlace* place);

// What UModel::LineCheck makes of the time of the last hull (0x00f0c8e4). 1 is a miss.
float box_bsp_time(float time, float length);

// The clip against the planes alone (0x00f09570), for a solid that is not kept as a hull.
struct BspClip {
    const Vec3 &start, &end, &half;
    float enter = -1.f, leave = 2.f;
    Vec3 normal{0, 0, 0};
    bool plane(const BspPlane& p);  // false: the move never meets the solid
    bool hit() const { return enter > -1.f && leave > enter && leave > 0.f; }
};

}  // namespace amr
