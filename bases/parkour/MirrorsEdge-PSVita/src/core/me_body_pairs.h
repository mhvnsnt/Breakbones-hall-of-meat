#pragma once
// Where two shapes of loose bodies touch. The physics library of the PC does this for its boxes and hulls; ours knows boxes
// (a hull is taken as the box around it), balls, and capsules as three balls on their line. Lengths in metres.
#include "skelmesh.h"

namespace amr {

struct MeBodyShape {
    Vec3 center{}, x{}, y{}, z{};  // in the world: half axes of a box, half segment (z) of a capsule, nothing for a ball
    float radius = 0;              // 0 for a box
};

struct MeShapeContact {
    Vec3 at{};         // between the two surfaces
    Vec3 normal{};     // from the second shape to the first
    float depth = 0;   // how far they overlap
};

constexpr int kMeShapeContacts = 8;
// How many contacts, none when they are apart. The order of the contacts is always the same.
int me_shape_contacts(const MeBodyShape& one, const MeBodyShape& other, MeShapeContact out[kMeShapeContacts]);

}  // namespace amr
