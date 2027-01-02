// A moving box against one convex hull, as the PC game works it out (GOG 0x00dd2000, box branch).
#pragma once
#include "vm.h"  // Vec3

#include <cmath>
#include <cstdint>

namespace amr {

#if defined(__FAST_MATH__) || (defined(__FINITE_MATH_ONLY__) && __FINITE_MATH_ONLY__)
#error Hull checks require unordered comparisons
#endif
// A NaN propagates through the sum. Opposite infinities (including overflow)
// can also make the sum unordered, so check the inputs on that path.
inline bool hull_unordered(const Vec3& p) {
    return std::isnan(p.x) || std::isnan(p.y) || std::isnan(p.z);
}
inline bool any_nan(const Vec3& a) {
    const float s = a.x + a.y + a.z;
    return s != s && hull_unordered(a);
}
inline bool any_nan(const Vec3& a, const Vec3& b) {
    const float s = a.x + a.y + a.z + b.x + b.y + b.z;
    return s != s && (hull_unordered(a) || hull_unordered(b));
}

// All in the space of the hull. A direction may come twice, in either sense.
struct HullView {
    const Vec3* points;
    uint32_t point_count;
    const Vec3* faces;  // normals of length 1
    uint32_t face_count;
    const Vec3* edges;  // directions of length 1
    uint32_t edge_count;
};

template<class Facing>
uint32_t hull_contact_side(const uint16_t* triangles, uint32_t count, Facing facing) {
    if (count < 2) return count ? triangles[0] : 0;
    uint32_t side = triangles[0];
    float best = facing(side);
    // No comparison beats an unordered first score. Preserve the first side
    // and the original tolerance, including for nearly coincident faces.
    if (std::isnan(best)) return side;
    for (uint32_t i = 1; i < count; ++i) {
        const float candidate = facing(triangles[i]);
        if (candidate > best + 1e-4f) {
            side = triangles[i];
            best = candidate;
        }
    }
    return side;
}

struct HullAnswer {
    enum Kind : uint8_t {
        Miss,
        Entry,   // the box reaches the hull at `time`
        Close,   // it starts less than .01 away and creeps towards it: contact at once, the normal leans back
        Inside,  // it starts inside and does not leave by the nearer side: contact at once, against the move
    };
    Kind kind = Miss;
    float time = 1.f;
    Vec3 normal{0, 0, 0};  // out of the hull. An entry over an edge gives it as the PC does, shorter than 1.
};

// box_axes: the axes of the box in the space of the hull, x y z. half: its half size along them. limit: 1 for a
// box. The PC gives each hull its own answer and compares the times after (0x00dd40db..0x00dd4125).
HullAnswer box_hull_check(const HullView& hull, const Vec3 (&box_axes)[3], const Vec3& start, const Vec3& end,
                           const Vec3& half, float limit = 1.f);

// The same box against one triangle of a mesh (0x0102ece0), in the space of the mesh. Its limits are not those of a hull:
// Close is .0001, and a start inside leaves by any side that is nearer in front.
HullAnswer box_triangle_check(const Vec3 (&corner)[3], const Vec3 (&box_axes)[3], const Vec3& start, const Vec3& end, const Vec3& half);

// Does a box that stands still reach into the hull (0x00dd3390). Its shortest way out goes into `depth` and `normal`, which
// points out of the hull, in its space. The PC compares no two hulls: the last one that the box touches gives the answer.
bool box_hull_point(const HullView& hull, const Vec3 (&box_axes)[3], const Vec3& at, const Vec3& half, float* depth, Vec3* normal);

// A line against the hull, the branch without a size (0x00dd2060). The PC clips it by the planes of the package. We take each
// direction of a face, on both sides, through the corner that lies furthest out.
HullAnswer ray_hull_check(const HullView& hull, const Vec3& start, const Vec3& end);

// A box element of a mesh (FKBoxElem). turn: its axes and its middle in the world. half: its half size.
struct BoxElement {
    Vec3 turn[4];
    Vec3 half;
};
// 0x00dcfb80, box branch, in the world. The normal has length 1, but for Close, where the PC forgets to turn it out of the
// space of the element.
HullAnswer box_element_check(const BoxElement& element, const Vec3& start, const Vec3& end, const Vec3& half);
// The same for a line (0x0116f870). A start inside looks up in the space of the element, whichever way the line goes.
HullAnswer ray_element_check(const BoxElement& element, const Vec3& start, const Vec3& end);
// 0x00dd0d20, for a box that stands still. Here `depth` only goes out.
bool box_element_point(const BoxElement& element, const Vec3& at, const Vec3& half, float* depth, Vec3* normal);

}  // namespace amr
