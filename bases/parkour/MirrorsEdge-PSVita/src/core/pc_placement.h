// Where a component stands, with every rounding of the PC game. Its line checks work in the space of a hull, so the last
// digit of the matrix decides the last digit of the contact.
#pragma once
#include "hull_check.h"
#include "vm.h"  // Vec3, Rot3

#include <cmath>

namespace amr {

struct PcMatrix {
    float m[4][4];
};

// AActor::LocalToWorld, GOG 0x00b5f1f0.
PcMatrix pc_actor_matrix(const Vec3& location, const Rot3& rotation, float draw_scale, const Vec3& draw_scale3d, const Vec3& pivot);
// FScaleRotationTranslationMatrix, 0x004b6c10.
PcMatrix pc_scale_rotation_translation(const Vec3& scale, const Rot3& rotation, const Vec3& translation);
PcMatrix pc_product(const PcMatrix& a, const PcMatrix& b);  // 0x004465b0
// D3DXMatrixInverse of d3dx10_35.dll, SSE path, on the processor of the recordings. False: it has none.
bool pc_inverse(const PcMatrix& in, PcMatrix* out);

struct PcAbsolute { bool translation, rotation, scale; };
struct PcRelative { Vec3 translation; Rot3 rotation; float scale; Vec3 scale3d; PcAbsolute absolute; };
// UPrimitiveComponent's own transform, 0x00d36810.
PcMatrix pc_component_matrix(const PcMatrix& parent, const PcRelative& relative);

// The way between the world and the hulls of a component: 0x00d31f80, which takes the scale out of the matrix, and the
// start of FKAggregateGeom::LineCheck, 0x00dd3a30, which puts it back and turns the matrix round.
struct PcHullSpace {
    Vec3 axes[3];  // of the world, in the space of the hulls
    Vec3 origin;
    Vec3 normal[3];  // rows of the matrix that takes a normal back
    Vec3 forth[4];   // the matrix itself, from the hulls to the world
    Vec3 turned[4];  // the same without the scale, for box elements
    Vec3 scale{1, 1, 1};
    bool valid = false, mirrored = false;

    PcHullSpace() = default;
    PcHullSpace(const PcMatrix& component, const Vec3& scale);
    Vec3 local(const Vec3& world) const;
    Vec3 local_to_faces(const Vec3& world) const;  // the same sum in the order of 0x00db0b00, for the triangles of a mesh
    Vec3 reach(const Vec3& half) const;            // half the size of the box around a box of the world
    Vec3 world(const Vec3& local) const;
    Vec3 world_normal(const Vec3& n) const;  // of length 1
    // The PC tests balls, boxes and capsules only when the scale is the same along the three axes (0x00dd450a).
    bool takes_elements() const { return std::fabs(scale.x - scale.y) < 1.e-4f && std::fabs(scale.y - scale.z) < 1.e-4f; }
    // TM of a box element (three axes and its middle) and its three lengths.
    BoxElement element(const Vec3* tm, const Vec3& size) const;
};

}  // namespace amr
