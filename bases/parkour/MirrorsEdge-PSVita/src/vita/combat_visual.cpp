#include "vita/combat_visual.h"

#include "core/animtree.h"
#include "core/movement.h"
#include "core/props.h"
#include "core/world.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace amr::vita {
namespace {

Vec3 mul(Vec3 a, Vec3 b) { return {a.x*b.x, a.y*b.y, a.z*b.z}; }
Vec3 mul(Vec3 a, float b) { return {a.x*b, a.y*b, a.z*b}; }

Mat4 affine(BoneXform transform, Vec3 scale) {
    Mat4 result = mat4_from_xform(transform);
    const float scales[] = {scale.x, scale.y, scale.z};
    for (int column = 0; column < 3; ++column)
        for (int row = 0; row < 3; ++row)
            result.m[column * 4 + row] *= scales[column];
    return result;
}

Mat4 ue_matrix(Rot3 r, Vec3 pos, Vec3 scale = {1,1,1}) {
    const auto& m = UeMath::get();
    const float sr = m.sin_u(r.roll), sp = m.sin_u(r.pitch), sy = m.sin_u(r.yaw);
    const float cr = m.cos_u(r.roll), cp = m.cos_u(r.pitch), cy = m.cos_u(r.yaw);
    return Mat4{{cp*cy*scale.x, cp*sy*scale.x, sp*scale.x, 0,
                 (sr*sp*cy-cr*sy)*scale.y, (sr*sp*sy+cr*cy)*scale.y, -sr*cp*scale.y, 0,
                 -(cr*sp*cy+sr*sy)*scale.z, (cy*sr-cr*sp*sy)*scale.z, cr*cp*scale.z, 0,
                 pos.x, pos.y, pos.z, 1}};
}

Mat4 component_matrix(World& world, Object* component, Vec3 extra_scale = {1,1,1}) {
    return ue_matrix(world.get_rot(component, "Rotation"), world.get_vec(component, "Translation"),
                  mul(mul(world.get_vec(component, "Scale3D"), extra_scale),
                      world.get_float(component, "Scale")));
}

Mat4 actor_matrix(World& world, Object* actor) {
    const auto loc = world.get_vec(actor, "Location");
    const auto pivot = world.get_vec(actor, "PrePivot");
    auto matrix = ue_matrix(world.get_rot(actor, "Rotation"), loc,
                         mul(world.get_vec(actor, "DrawScale3D"), world.get_float(actor, "DrawScale")));
    const Vec3 origin = mat4_point(matrix, {-pivot.x, -pivot.y, -pivot.z});
    matrix.m[12] = origin.x;
    matrix.m[13] = origin.y;
    matrix.m[14] = origin.z;
    return matrix;
}

bool hidden(World& world, Object* object) {
    return world.get_bool(object, "bHidden") || world.get_bool(object, "bHiddenGame") ||
           world.get_bool(object, "HiddenGame");
}

bool drawable(const Mat4& matrix) {
    for (float v : matrix.m) if (!std::isfinite(v)) return false;
    return true;
}

} // namespace

Object* combat_mesh_component(World& world, Object* actor) {
    if (!actor || !actor->props) return nullptr;
    for (const char* name : {"Mesh", "SkeletalMeshComponent"}) {
        const auto* p = world.prop_of(actor, name);
        if (!p || (p->pk != PropKind::Component && p->pk != PropKind::Object)) continue;
        Object* component = nullptr;
        std::memcpy(&component, actor->props + p->offset, sizeof component);
        if (component) return component;
    }
    return nullptr;
}

Mat4 combat_alice_body_matrix(World& world, Object* alice) {
    Vec3 loc = world.get_vec(alice, "Location");
    loc.z -= kDefaultCollisionHalfHeight;
    return alice_actor_matrix(loc, world.get_rot(alice, "Rotation").yaw);
}

void CombatVisuals::add(const NpcEntry& entry, int mesh, const AliceMesh& geometry) {
    if (entry.kind == NpcEntry::Kind::Placed || mesh < 0 || geometry.vertices.empty()) return;
    Template t;
    t.kind = entry.kind;
    t.mesh = mesh;
    t.bounds = npc_bind_sphere(geometry, kNpcCullMargin, kNpcCullPad);
    t.bone_count = geometry.bones.size();
    t.mesh_basis = ue_matrix(entry.rot_origin, {});
    size_t end = entry.mesh_path.size();
    while (end) {
        const auto dot = entry.mesh_path.rfind('.', end - 1);
        const size_t start = dot == std::string::npos ? 0 : dot + 1;
        const auto part = entry.mesh_path.substr(start, end - start);
        if (part.empty()) return;
        t.path.push_back({names().make(part), names().make_split(part)});
        end = dot == std::string::npos ? 0 : dot;
    }
    if (t.path.empty()) return;
    const auto leaf = t.path.front();
    if (leaf.plain.index != leaf.split.index)
        paths_.emplace(leaf.split.index, t);
    paths_.emplace(leaf.plain.index, std::move(t));
    auto& max = entry.kind == NpcEntry::Kind::Weapon ? max_weapon_ : max_pawn_;
    max = std::max(max, geometry.vertices.size());
}

const CombatVisuals::Template* CombatVisuals::find(const Object* asset, NpcEntry::Kind kind) const {
    if (!asset) return nullptr;
    const auto [begin, end] = paths_.equal_range(asset->name.index);
    for (auto it = begin; it != end; ++it) {
        const auto& t = it->second;
        if (t.kind != kind) continue;
        const Object* object = asset;
        for (auto part = t.path.begin(); part != t.path.end(); ++part) {
            if (!object || (object->name != part->plain && object->name != part->split)) break;
            object = object->outer;
            if (!object && part + 1 == t.path.end()) return &t;
        }
    }
    return nullptr;
}

void CombatVisuals::capture(World& world, Object* alice, const Frustum* frustum,
                            CombatFrame& out, bool show_held_weapon) const {
    out.bound_pawns = out.culled_pawns = 0;
    for (auto& slot : out.slots) {
        slot.actor = slot.asset = nullptr;
        slot.socket = {};
        slot.mesh = -1;
        slot.pose.clear();
    }
    if (empty()) return;
    auto emit = [&](CombatDraw& row, const Template& t, Object* actor, Object* component,
                    Object* asset, const Mat4& matrix, Name socket = {}) {
        row.actor = actor;
        row.asset = asset;
        row.mesh = t.mesh;
        row.socket = socket;
        row.world = matrix;
        if (const auto* tree = world.find_animtree_runtime(component)) {
            if (!tree->live_render_bones(&row.pose) || row.pose.size() != t.bone_count)
                row.pose.clear();
        }
    };

    size_t slot = 0;
    if (max_pawn_ && world.pawn_class())
        for (size_t cursor = 0; Object* actor = world.next_actor_of_class(world.pawn_class(), &cursor);) {
            if (actor == alice || !world.actor_render_visible(actor) || hidden(world, actor)) continue;
            Object* component = combat_mesh_component(world, actor);
            Object* asset = world.get_object(component, "SkeletalMesh");
            const auto* t = find(asset, NpcEntry::Kind::Mesh);
            if (!t || hidden(world, component)) continue;
            ++out.bound_pawns;
            const Mat4 matrix = mat4_mul(actor_matrix(world, actor),
                                        mat4_mul(component_matrix(world, component), t->mesh_basis));
            if (!drawable(matrix)) continue;
            if (frustum) {
                const auto sphere = npc_world_sphere(t->bounds, matrix);
                if (!sphere_in_frustum(*frustum, sphere.center, sphere.radius)) {
                    ++out.culled_pawns;
                    continue;
                }
            }
            // Health == 0 is not a destruction event. Keep visible death
            // poses until script hides the pawn or the world removes it.
            if (slot < kCombatPawnSlots)
                emit(out.slots[slot++], *t, actor, component, asset, matrix);
        }

    if (!show_held_weapon || !max_weapon_ || !world.actor_render_visible(alice) || hidden(world, alice) ||
        world.get_bool(alice, "bHideWeapon")) return;
    Object* weapon = world.get_object(alice, "Weapon");
    // GetWeaponMesh type 2 returns Alice's own mesh, not a held component.
    if (!world.actor_render_visible(weapon) ||
        world.get_bool(weapon, "bHiddenGame") || world.get_bool(weapon, "HiddenGame") ||
        world.get_bool(weapon, "bHideWeapon") || world.get_bool(weapon, "bFadeToHide") ||
        world.get_byte(weapon, "WeaponPositionType") == 2) return;
    Object* component = combat_mesh_component(world, weapon);
    if (!component || hidden(world, component)) return;
    Object* asset = world.get_object(component, "SkeletalMesh");
    if (!asset) asset = world.get_object(component, "StaticMesh");
    const auto* t = find(asset, NpcEntry::Kind::Weapon);
    if (!t) return;
    Object* body = combat_mesh_component(world, alice);
    const auto* tree = world.find_animtree_runtime(body);
    if (!tree || hidden(world, body)) return;
    const auto attachment = world.skeletal_attachment(component);
    if (attachment.parent && attachment.parent != body) return;
    // The inventory actor is hidden even while its component is attached to
    // Alice (e.g. the cooked VorpalBlade CDO). Attached geometry follows the
    // parent and component visibility, not the inventory actor's bHidden.
    Object* defaults = weapon->archetype ? weapon->archetype :
                       weapon->cls ? weapon->cls->cdo : nullptr;
    if (world.get_bool(weapon, "bHidden") &&
        (!attachment.parent || !world.get_bool(defaults, "bHidden"))) return;
    Name socket = attachment.socket;
    if (socket.none()) socket = world.get_name(weapon, "AttachmentSocketName");
    if (socket.none()) socket = world.get_name(weapon, "WeaponSocket");
    BoneXform anchor;
    Vec3 scale;
    if (!tree->render_socket_transform(socket, &anchor, &scale, true)) return;
    Mat4 parent = mat4_mul(combat_alice_body_matrix(world, alice), affine(anchor, scale));
    // Honor attachment transform overrides independently, including the
    // component scale beneath the live socket.
    for (int column = 0; column < 4; ++column) {
        if ((column == 3 && world.get_bool(component, "AbsoluteTranslation")) ||
            (column < 3 && world.get_bool(component, "AbsoluteRotation"))) {
            const float length = column == 3 ? 0.f :
                std::sqrt(parent.m[column*4]*parent.m[column*4] +
                          parent.m[column*4+1]*parent.m[column*4+1] +
                          parent.m[column*4+2]*parent.m[column*4+2]);
            for (int row = 0; row < 3; ++row)
                parent.m[column*4+row] = row == column ? length : 0.f;
        }
        if (column < 3 && world.get_bool(component, "AbsoluteScale")) {
            const float length = std::sqrt(parent.m[column*4]*parent.m[column*4] +
                parent.m[column*4+1]*parent.m[column*4+1] + parent.m[column*4+2]*parent.m[column*4+2]);
            if (length > 0) for (int row = 0; row < 3; ++row) parent.m[column*4+row] /= length;
        }
    }
    const Vec3 draw_scale = mul(world.get_vec(weapon, "DrawScale3D"), world.get_float(weapon, "DrawScale"));
    const Mat4 matrix = mat4_mul(parent,
        mat4_mul(component_matrix(world, component, draw_scale), t->mesh_basis));
    if (drawable(matrix)) emit(out.slots[kCombatWeaponSlot], *t, weapon, component, asset, matrix, socket);
}

} // namespace amr::vita
