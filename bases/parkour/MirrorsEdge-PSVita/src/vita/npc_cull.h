// Conservative view-frustum culling for the level's CPU-skinned actors
// (docs/NPC.md). The bound is a sphere around the mesh's bind-pose vertices in
// component space, grown for animation; the actor transform scales it
// uniformly, so a sphere stays a sphere. A sphere that only straddles the edge
// of the view is kept: the test is "any part inside", never "centre inside".
#pragma once

#include "core/skelmesh.h"
#include "vita/alice_file.h"
#include "vita/camera.h"

namespace amr { namespace vita {

// Animation allowance: the bind-pose sphere is grown by this fraction plus a
// fixed pad in UE units before it is used for culling.
constexpr float kNpcCullMargin = 0.25f;
constexpr float kNpcCullPad = 6.0f;

struct NpcSphere {
    Vec3 center{0, 0, 0};
    float radius = 0.0f;
};

// Sphere containing every bind-pose vertex position of `mesh`, centred on the
// vertex bounds, grown by `margin * radius` and `pad` UE units.
NpcSphere npc_bind_sphere(const AliceMesh& mesh, float margin, float pad);

// A sphere in component space around the bone spheres of every frame of a clip, whatever its time.
// Each bone carries `bind`, the sphere of the whole mesh, as in the test of one pose.
NpcSphere npc_clip_sphere(const AliceMesh& mesh, const AliceAnim& anim, const NpcSphere& bind);

// The same sphere placed by an actor matrix with a uniform scale (the level's
// DrawScale); rotation and uniform scale preserve distances.
NpcSphere npc_world_sphere(const NpcSphere& local, const Mat4& actor);

struct Frustum {
    // Inward normals in [0..2], plane offset in [3]: dot(p, n) + d >= 0 inside.
    float plane[6][4] = {};
    // What a mirror in the picture shows: the same planes seen through it, and only its own side.
    float turned[7][4] = {};
    bool mirrored = false;
    // The mirror is n . p = d, with n of length 1 to the side that it shows. Of what a level draws, not of what it does.
    void mirror(const float n[3], float d);
};

// The game loop's 960x544 perspective frustum from the live camera, built with
// the same basis and half-angles as camera_view_projection (camera.cpp).
Frustum frustum_from_camera(const Camera& camera, float aspect);

// True when any part of the sphere is inside the frustum, or in what its mirror shows.
bool sphere_in_frustum(const Frustum& frustum, const Vec3& center, float radius);

// A whole pose can be rejected only when every bone lies outside a
// common plane. Retain the centre extrema to verify round-off at the edge.
struct NpcPoseBounds {
    Vec3 lo{}, hi{};
    float radius = -1.f;
    void include(const NpcSphere& bone);
    bool outside(const Frustum& frustum) const;
};

} }  // namespace amr::vita
