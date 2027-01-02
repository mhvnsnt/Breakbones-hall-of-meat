#include "vita/me_mesh_level.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "core/particle_source.h"

namespace amr { namespace vita {
namespace {

Vec3 column(const Mat4& m, int i) { return {m.m[4*i], m.m[4*i+1], m.m[4*i+2]}; }
Vec3 times(Vec3 v, float s) { return {v.x*s, v.y*s, v.z*s}; }
float length(Vec3 v) { return std::sqrt(v.x*v.x + v.y*v.y + v.z*v.z); }

}  // namespace

LevelView LevelView::from(const Camera& camera, float height) {
    LevelView view;
    view.eye = {camera.x, camera.y, camera.z};
    view.forward = camera_axes(camera).forward;
    // PC 0x01091bf0 takes the larger of the two axes. With square pixels both are this one.
    view.screen = .5f * height / std::tan(.5f * camera.fov_y);
    return view;
}

float me_level_size(const NpcSphere& bounds, const LevelView& view) {
    const float depth = (bounds.center.x - view.eye.x) * view.forward.x +
                        (bounds.center.y - view.eye.y) * view.forward.y +
                        (bounds.center.z - view.eye.z) * view.forward.z;
    return view.screen * bounds.radius / std::max(depth, 1.f) * .003125f;
}

int me_choose_level(float size, int drawn, const AliceLevelRule* rules, int count) {
    for (int level = count; level > 0; --level) {
        const auto& rule = rules[level - 1];
        // PC 0x01091bf0: the last level whose threshold is above the size. The
        // hysteresis makes a mesh that is drawn lighter wait before it gains detail.
        if (rule.factor + (level < drawn ? rule.hysteresis : 0.f) > size) return level;
    }
    return 0;
}

void MePhysicsBounds::read(Object* asset, const AliceMesh& mesh) {
    asset_ = asset;
    shapes_.clear();
    const auto setups = apt::property(asset, "BodySetup");
    for (int i = 0; i < setups.array().num; ++i) {
        auto* setup = setups.element(i).object();
        const auto name = names().str(apt::property(setup, "BoneName").as<Name>(PropKind::Name));
        const auto bone = std::find_if(mesh.bones.begin(), mesh.bones.end(),
                                       [&](const AliceBone& b) { return same_name(b.name, name); });
        if (!setup || bone == mesh.bones.end()) continue;
        const auto geom = apt::property(setup, "AggGeom");
        for (const char* kind : {"SphereElems", "BoxElems", "SphylElems"}) {
            const bool box = !std::strcmp(kind, "BoxElems");
            const auto elements = geom.field(kind);
            for (int j = 0; j < elements.array().num; ++j) {
                const auto element = elements.element(j);
                const auto matrix = element.field("TM");
                auto axis = [&](const char* key) { return matrix.field(key).as<Vec3>(PropKind::Struct); };
                auto size = [&](const char* key) { return element.field(key).as<float>(PropKind::Float); };
                Shape shape{int(bone - mesh.bones.begin()), axis("WPlane"), {}, box ? 0 : size("Radius")};
                if (box) {
                    shape.half[0] = times(axis("XPlane"), .5f * size("X"));
                    shape.half[1] = times(axis("YPlane"), .5f * size("Y"));
                    shape.half[2] = times(axis("ZPlane"), .5f * size("Z"));
                } else {
                    shape.half[2] = times(axis("ZPlane"), .5f * size("Length"));
                }
                shapes_.push_back(shape);
            }
        }
        const auto hulls = geom.field("ConvexElems");
        for (int j = 0; j < hulls.array().num; ++j) {
            const auto box = hulls.element(j).field("ElemBox");
            const auto lo = box.field("Min").as<Vec3>(PropKind::Struct), hi = box.field("Max").as<Vec3>(PropKind::Struct);
            shapes_.push_back({int(bone - mesh.bones.begin()),
                               {.5f*(lo.x+hi.x), .5f*(lo.y+hi.y), .5f*(lo.z+hi.z)},
                               {{.5f*(hi.x-lo.x), 0, 0}, {0, .5f*(hi.y-lo.y), 0}, {0, 0, .5f*(hi.z-lo.z)}}, 0});
        }
    }
}

bool MePhysicsBounds::bounds(const std::vector<BoneXform>& pose, const Mat4& placement, NpcSphere* out) const {
    const float scale = length(column(placement, 0));
    if (shapes_.empty() || !(scale > 1e-4f)) return false;
    Vec3 lo{}, hi{};
    bool any = false;
    Mat4 bone;
    int current = -1;
    for (const auto& shape : shapes_) {
        if (size_t(shape.bone) >= pose.size()) return false;
        if (shape.bone != current) {
            bone = mat4_mul(placement, mat4_from_xform(pose[size_t(shape.bone)]));
            current = shape.bone;
        }
        // The bone's matrix carries the uniform scale of the actor.
        const Vec3 x = column(bone, 0), y = column(bone, 1), z = column(bone, 2), at = mat4_point(bone, shape.center);
        float reach[3] = {shape.radius * scale, shape.radius * scale, shape.radius * scale};
        for (const auto& half : shape.half) {
            reach[0] += std::abs(x.x*half.x + y.x*half.y + z.x*half.z);
            reach[1] += std::abs(x.y*half.x + y.y*half.y + z.y*half.z);
            reach[2] += std::abs(x.z*half.x + y.z*half.y + z.z*half.z);
        }
        const Vec3 a{at.x - reach[0], at.y - reach[1], at.z - reach[2]}, b{at.x + reach[0], at.y + reach[1], at.z + reach[2]};
        lo = any ? Vec3{std::min(lo.x, a.x), std::min(lo.y, a.y), std::min(lo.z, a.z)} : a;
        hi = any ? Vec3{std::max(hi.x, b.x), std::max(hi.y, b.y), std::max(hi.z, b.z)} : b;
        any = true;
    }
    out->center = {.5f*(lo.x+hi.x), .5f*(lo.y+hi.y), .5f*(lo.z+hi.z)};
    out->radius = .5f * length({hi.x-lo.x, hi.y-lo.y, hi.z-lo.z});
    return true;
}

NpcSphere me_mesh_bounds(const AliceMesh& mesh, const std::vector<BoneXform>& pose, const Mat4& placement) {
    Vec3 center{.5f*(mesh.bounds_min.x+mesh.bounds_max.x), .5f*(mesh.bounds_min.y+mesh.bounds_max.y),
                .5f*(mesh.bounds_min.z+mesh.bounds_max.z)};
    if (!pose.empty() && !mesh.bones.empty()) {
        const Vec3 now = pose.front().pos, bind = mesh.bones.front().ref.pos;
        center = {center.x + now.x - bind.x, center.y + now.y - bind.y, center.z + now.z - bind.z};
    }
    return {mat4_point(placement, center), mesh.bounds_radius * length(column(placement, 0))};
}

} }  // namespace amr::vita
