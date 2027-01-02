// The shadow of a body on the floor: the body itself, pressed flat along its light. docs/engine/rule-people-shadows.md
#pragma once

#include <cstdint>
#include <vector>

#include "core/character_light.h"
#include "vita/alice_file.h"
#include "vita/npc_cull.h"

namespace amr::vita {

struct BodyShadow {
    bool on = false;
    Vec3 light;                  // the point that the rays leave from
    float plane[4]{0, 0, 1, 0};  // of the floor: x*[0] + y*[1] + z*[2] = [3]
    float frame[3]{1, 1, 1};     // the picture is multiplied by this
};

// How far from the plane, in units, the drawn floor may lie.
constexpr float kShadowSlack = 4;

// `pixels`: the radius of the body in the picture.
BodyShadow body_shadow(const ShadowShade& shade, const NpcSphere& body, float light_distance, float shadow_distance,
                       const float plane[4], float pixels);

// Takes a vertex to its shadow on the plane and into the picture. The depth is the one that the same pixel has on a plane
// `lift` units higher: every lift covers the same pixels. False when the eye is not above the plane.
bool press_body(const BodyShadow& shadow, const float wvp[16], const Vec3& eye, float lift, float out[16]);

// At most `most` triangles over the same vertices, with the outline of the mesh.
std::vector<uint16_t> shadow_triangles(const AliceMesh& mesh, size_t most);

}  // namespace amr::vita
