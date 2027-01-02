// The checks of an upright cylinder, as the PC game works them out: UCylinderComponent::LineCheck (GOG 0x00d33630) and
// PointCheck (0x00d33260). Every step has the order and the rounding of the PC.
#pragma once
#include "vm.h"  // Vec3

namespace amr {

struct UprightCylinder {
    Vec3 center;
    float radius, half_height;
};

struct CylinderAnswer {
    float time = 1.f;  // of a line: .001 before the contact
    Vec3 location{0, 0, 0}, normal{0, 0, 1};
};

// A box, or a line when `extent` is 0, against the cylinder. The box counts as a cylinder too: extent.x is its radius.
bool cylinder_line_check(const UprightCylinder& c, const Vec3& start, const Vec3& end, const Vec3& extent, CylinderAnswer* out);
// Does something of the size `extent` at `place` stand in it. `location` is where the PC would move it.
bool cylinder_point_check(const UprightCylinder& c, const Vec3& place, const Vec3& extent, CylinderAnswer* out);

}  // namespace amr
