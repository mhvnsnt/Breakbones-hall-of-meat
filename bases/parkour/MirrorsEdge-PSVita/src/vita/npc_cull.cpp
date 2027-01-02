#include "vita/npc_cull.h"

#include <algorithm>
#include <cmath>

namespace amr { namespace vita {
namespace {

void set_plane(Frustum* f, int index, const Vec3& normal, const Vec3& point) {
    // Normalise so `radius` is a distance in UE units.
    const float len = std::sqrt(normal.x * normal.x + normal.y * normal.y + normal.z * normal.z);
    const float inv = len > 0.0f ? 1.0f / len : 0.0f;
    const float nx = normal.x * inv, ny = normal.y * inv, nz = normal.z * inv;
    f->plane[index][0] = nx;
    f->plane[index][1] = ny;
    f->plane[index][2] = nz;
    f->plane[index][3] = -(nx * point.x + ny * point.y + nz * point.z);
}

}  // namespace

NpcSphere npc_bind_sphere(const AliceMesh& mesh, float margin, float pad) {
    NpcSphere sphere;
    if (mesh.vertices.empty()) return sphere;
    Vec3 lo = mesh.vertices.front().pos, hi = lo;
    for (const AliceVertex& v : mesh.vertices) {
        lo.x = std::min(lo.x, v.pos.x); lo.y = std::min(lo.y, v.pos.y);
        lo.z = std::min(lo.z, v.pos.z);
        hi.x = std::max(hi.x, v.pos.x); hi.y = std::max(hi.y, v.pos.y);
        hi.z = std::max(hi.z, v.pos.z);
    }
    sphere.center = Vec3{(lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f};
    // Half the box diagonal: every vertex is inside the box, so inside the sphere.
    const float dx = hi.x - lo.x, dy = hi.y - lo.y, dz = hi.z - lo.z;
    const float radius = 0.5f * std::sqrt(dx * dx + dy * dy + dz * dz);
    sphere.radius = radius * (1.0f + margin) + pad;
    return sphere;
}

NpcSphere npc_clip_sphere(const AliceMesh& mesh, const AliceAnim& anim, const NpcSphere& bind) {
    const size_t bones = mesh.bones.size();
    if (!bones || anim.tracks.empty()) return {{}, INFINITY};
    const auto length = [](const Vec3& v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); };
    // A sample lies between two keys, so it is no farther than the farther of them.
    const auto each_place = [&](size_t bone, auto visit) {
        visit(mesh.bones[bone].ref.pos);
        for (const auto& track : anim.tracks)
            if (track.bone == bone) for (const auto& at : track.pos) visit(at);
    };
    Vec3 lo = mesh.bones[0].ref.pos, hi = lo;
    each_place(0, [&](const Vec3& at) {
        lo = {std::min(lo.x, at.x), std::min(lo.y, at.y), std::min(lo.z, at.z)};
        hi = {std::max(hi.x, at.x), std::max(hi.y, at.y), std::max(hi.z, at.z)};
    });
    NpcSphere all;
    all.center = {(lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f};
    // A turn keeps lengths: a bone is never farther from its parent than its longest offset.
    std::vector<float> reach(bones, 0.f);
    for (size_t i = 0; i < bones; ++i) {
        const int parent = mesh.bones[i].parent;
        const Vec3 from = parent < 0 ? all.center : Vec3{};
        each_place(i, [&](const Vec3& at) {
            reach[i] = std::max(reach[i], length({at.x - from.x, at.y - from.y, at.z - from.z}));
        });
        if (parent >= int(i)) return {{}, INFINITY};
        if (parent >= 0) reach[i] += reach[size_t(parent)];
        const auto carried = npc_world_sphere(bind, mesh.bones[i].inv_bind);
        // The radius of a bone sphere is an upper bound that depends on the turn when the actor is scaled
        // unevenly, by at most the fourth root of 3.
        all.radius = std::max(all.radius, reach[i] + length(carried.center) + 1.3161f * carried.radius);
    }
    all.radius = all.radius * 1.001f + 1.f;
    if (!std::isfinite(all.radius)) all.radius = INFINITY;
    return all;
}

NpcSphere npc_world_sphere(const NpcSphere& local, const Mat4& actor) {
    NpcSphere world;
    world.center = mat4_point(actor, local.center);
    // Use the largest axis for nonuniform scale. If nested transforms
    // introduce shear, the maximum absolute row sum of A^T A bounds it.
    float max_squared = 0.f;
    for (int i = 0; i < 3; ++i) {
        float sum = 0.f;
        for (int j = 0; j < 3; ++j) {
            const float dot = actor.m[4*i]*actor.m[4*j] + actor.m[4*i+1]*actor.m[4*j+1] +
                              actor.m[4*i+2]*actor.m[4*j+2];
            sum += std::abs(dot);
        }
        max_squared = std::max(max_squared, sum);
    }
    world.radius = local.radius * std::sqrt(max_squared);
    return world;
}

Frustum frustum_from_camera(const Camera& camera, float aspect) {
    Frustum f;
    if (!(aspect > 0.0f)) aspect = 960.0f / 544.0f;
    const auto [forward, right, up] = camera_axes(camera);
    const Vec3 eye{camera.x, camera.y, camera.z};
    const float half_v = camera.fov_y * 0.5f;
    const float half_h = std::atan(std::tan(half_v) * aspect);
    const float sv = std::sin(half_v), cv = std::cos(half_v);
    const float sh = std::sin(half_h), ch = std::cos(half_h);
    set_plane(&f, 0, forward, Vec3{eye.x + forward.x * camera.znear,
                                   eye.y + forward.y * camera.znear,
                                   eye.z + forward.z * camera.znear});
    const Vec3 back{-forward.x, -forward.y, -forward.z};
    set_plane(&f, 1, back, Vec3{eye.x + forward.x * camera.zfar,
                                eye.y + forward.y * camera.zfar,
                                eye.z + forward.z * camera.zfar});
    set_plane(&f, 2, Vec3{forward.x * sh + right.x * ch, forward.y * sh + right.y * ch,
                          forward.z * sh + right.z * ch}, eye);
    set_plane(&f, 3, Vec3{forward.x * sh - right.x * ch, forward.y * sh - right.y * ch,
                          forward.z * sh - right.z * ch}, eye);
    set_plane(&f, 4, Vec3{forward.x * sv + up.x * cv, forward.y * sv + up.y * cv,
                          forward.z * sv + up.z * cv}, eye);
    set_plane(&f, 5, Vec3{forward.x * sv - up.x * cv, forward.y * sv - up.y * cv,
                          forward.z * sv - up.z * cv}, eye);
    return f;
}

void NpcPoseBounds::include(const NpcSphere& bone) {
    const auto& c = bone.center;
    if (!std::isfinite(c.x) || !std::isfinite(c.y) || !std::isfinite(c.z) ||
        !std::isfinite(bone.radius) || bone.radius < 0.f) {
        radius = INFINITY;
        return;
    }
    if (radius < 0.f) lo = hi = c;
    lo = {std::min(lo.x, c.x), std::min(lo.y, c.y), std::min(lo.z, c.z)};
    hi = {std::max(hi.x, c.x), std::max(hi.y, c.y), std::max(hi.z, c.z)};
    radius = std::max(radius, bone.radius);
}

bool NpcPoseBounds::outside(const Frustum& frustum) const {
    // The box diagonal plus the largest radius encloses all the spheres
    // about lo. Twice the largest span bounds the diagonal (sqrt(3)).
    const float span = std::max({hi.x - lo.x, hi.y - lo.y, hi.z - lo.z});
    if (radius < 0.f || !std::isfinite(radius) ||
        sphere_in_frustum(frustum, lo, radius + 2.f * span)) return false;
    // A computed plane need not be exactly unit length. Confirm with
    // the same ordered float operations as sphere_in_frustum, maximizing
    // each term independently. Tangency remains visible.
    const auto beyond = [&](const float (*planes)[4], int count) {
        for (int i = 0; i < count; ++i) {
            const float* p = planes[i];
            const float distance = p[0] * (p[0] < 0 ? lo.x : hi.x) +
                                   p[1] * (p[1] < 0 ? lo.y : hi.y) +
                                   p[2] * (p[2] < 0 ? lo.z : hi.z) + p[3];
            if (distance < -radius) return true;
        }
        return false;
    };
    return beyond(frustum.plane, 6) && (!frustum.mirrored || beyond(frustum.turned, 7));
}

void Frustum::mirror(const float n[3], float d) {
    for (int i = 0; i < 6; ++i) {
        const float* p = plane[i];
        const float along = p[0] * n[0] + p[1] * n[1] + p[2] * n[2];
        for (int k = 0; k < 3; ++k) turned[i][k] = p[k] - 2 * along * n[k];
        turned[i][3] = p[3] + 2 * along * d;
    }
    for (int k = 0; k < 3; ++k) turned[6][k] = n[k];
    turned[6][3] = -d;
    mirrored = true;
}

bool sphere_in_frustum(const Frustum& frustum, const Vec3& center, float radius) {
    const auto inside = [&](const float (*planes)[4], int count) {
        for (int i = 0; i < count; ++i) {
            const float* p = planes[i];
            const float distance = p[0] * center.x + p[1] * center.y + p[2] * center.z + p[3];
            // Strictly behind one plane by more than the radius: no part is visible.
            if (distance < -radius) return false;
        }
        return true;
    };
    return inside(frustum.plane, 6) || (frustum.mirrored && inside(frustum.turned, 7));
}

} }  // namespace amr::vita
