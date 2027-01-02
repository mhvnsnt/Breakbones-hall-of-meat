// Morph targets: the shapes that a mesh can take beside its bones, and how much of each one is on now.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/names.h"
#include "core/skelmesh.h"

namespace amr {
class Linker;
struct Object;
struct Property;
class World;

struct MorphDelta {
    Vec3 position;
    uint8_t normal[3];  // as the package packs it, 0..255 for -1..1
    uint16_t vertex;    // of the level 0 of the mesh
};
struct MorphShape {
    Name name;
    uint32_t base_vertices = 0;
    std::vector<MorphDelta> deltas;  // in ascending order of vertices
};
// Level 0 of a UMorphTarget of the PC. It leaves the bytes that a closed package kept.
bool load_morph_shape(Object* target, MorphShape* out, std::string* error);
// The targets that a component can use, each name once: the last set of MorphSets comes first
// (USkeletalMeshComponent::FindMorphTarget, 0x00d1a040).
std::vector<Object*> morph_targets(Object* component);

struct ActiveMorph {
    Name name;
    float weight;
};
// UAnimTree::GetActiveMorphs (0x00cef0b0) for the tree of a component. A weight node under .01 gives nothing,
// another one multiplies what its children give (0x00d0e620).
void active_morphs(Object* component, std::vector<ActiveMorph>* out);

// How far the roll bone of a forearm is turned against the bone above it, -1 to 1 for a quarter turn each way
// (0x012b48c0: the Z axis of the roll bone in the frame of the other, its Y, as an angle).
float forearm_turn(const Mat4& forearm, const Mat4& roll);
// The two shapes of an arm: one for a turn each way.
struct ForearmWeights {
    float one, other;
};
inline ForearmWeights forearm_weights(float turn) { return {turn > 0.f ? turn : 0.f, turn < 0.f ? -turn : 0.f}; }
}  // namespace amr
