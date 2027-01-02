#include "combat_radius.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "actor_collision.h"
#include "detmath.h"
#include "world.h"

namespace amr {
namespace {
Vec3 add(Vec3 a, Vec3 b) { return {a.x+b.x,a.y+b.y,a.z+b.z}; }
Vec3 sub(Vec3 a, Vec3 b) { return {a.x-b.x,a.y-b.y,a.z-b.z}; }
float length_squared(Vec3 v) { return v.x*v.x+v.y*v.y+v.z*v.z; }
template<class T> T read(Object* object, const char* field, T fallback = {}) {
    const auto* p = object && object->cls ? object->cls->find_prop(names().make(field)) : nullptr;
    if (p && object->props && p->elem_size == sizeof(T)) std::memcpy(&fallback, object->props + p->offset, sizeof(T));
    return fallback;
}
}

RadiusRay radius_surface_ray(Vec3 origin) {
    return {{origin.x,origin.y,origin.z-30.f},{origin.x,origin.y,origin.z+30.f},0x2886u};
}
WeaponRadiusTick weapon_radius_tick_plan(float left, float dt) {
    if (!(left > .0001f)) return {false,left,false};
    const float next = left-dt;
    return next < .0001f ? WeaponRadiusTick{true,-1.f,true} : WeaponRadiusTick{true,next,false};
}
ProjectileRadiusTick projectile_radius_tick_plan(bool instigator, bool exploding, bool continuation, float left, float dt) {
    if (!instigator) return {ProjectilePass::None, continuation, left};
    if (!exploding) return {ProjectilePass::Range, continuation, left};
    if (continuation) return {ProjectilePass::RangeOnce, false, left};
    const float next = left-dt;
    return {left > .0001f ? ProjectilePass::Radius : ProjectilePass::None, false,
            left > -.0001f ? (next < -.0001f ? -1.f : next) : left};
}
ProjectileExplosion projectile_explosion_plan(bool ordinary_wall, bool pepper, bool pawn, bool veto, float time) {
    return {ordinary_wall && pepper, pawn && veto ? -1.f : time};
}
CombatSphere projectile_query_sphere(bool area, Vec3 last, Vec3 current, float check, float radius) {
    if (area) return {current,radius};
    const auto delta = sub(current,last);
    return {{last.x+delta.x*.5f,last.y+delta.y*.5f,last.z+delta.z*.5f},
            check + detmath::sqrt(length_squared(delta))*.5f};
}
bool combat_sphere_overlaps(CombatSphere sphere, const MeleeBounds& b) {
    if (!b.valid || sphere.radius < 0.f) return false;
    const auto c = sphere.center;
    const Vec3 nearest{std::clamp(c.x,b.min.x,b.max.x),std::clamp(c.y,b.min.y,b.max.y),std::clamp(c.z,b.min.z,b.max.z)};
    return length_squared(sub(c,nearest)) <= sphere.radius*sphere.radius;
}
bool combat_tracker_admits(std::optional<int32_t> remaining, float cooldown) {
    return !remaining || (*remaining > 0 && cooldown < .0001f);
}
bool weapon_radius_target_admitted(bool valid, bool owner, bool npc, bool player, bool allow_npc,
                                    std::optional<int32_t> melee_remaining, std::optional<int32_t> radius_remaining,
                                    float cooldown, bool z_check, float delta_z, float extent_z, float tolerance) {
    return valid && !owner && (player || (allow_npc && npc)) && (!melee_remaining || *melee_remaining > 0) &&
           combat_tracker_admits(radius_remaining,cooldown) && (!z_check || std::abs(delta_z) <= extent_z+tolerance);
}
int32_t radius_damage_packet(float ordinary, int32_t npc_override, bool npc) {
    return npc && npc_override >= 0 ? npc_override : int32_t(ordinary);
}
bool projectile_contact_admitted(bool valid, bool ignored, bool owner, bool npc, bool player,
                                 bool allow_npc, bool tracker_admits, bool overlap) {
    return valid && !ignored && !owner && (player || (allow_npc && npc)) && tracker_admits && overlap;
}
Vec3 combat_safe_normal(Vec3 v) {
    const float squared = length_squared(v);
    if (squared < 1.e-8f) return {};
    if (squared == 1.f) return v;
    const float inv = 1.f / detmath::sqrt(squared);
    return {v.x*inv,v.y*inv,v.z*inv};
}
float combat_bottom_height(float pawn_z, std::optional<float> cylinder_z, float height) {
    return cylinder_z ? *cylinder_z-height : pawn_z;
}

Vec3 collision_component_origin(World& world, Object* actor, Object* component) {
    Vec3 translation = world.get_vec(component, "Translation");
    if (world.get_bool(component, "AbsoluteTranslation")) return translation;
    Vec3 scale = read<Vec3>(actor, "DrawScale3D", {1,1,1});
    const float uniform = read<float>(actor, "DrawScale", 1.f);
    const Vec3 pivot = world.get_vec(actor, "PrePivot");
    translation = {(translation.x-pivot.x)*scale.x*uniform,
                   (translation.y-pivot.y)*scale.y*uniform,(translation.z-pivot.z)*scale.z*uniform};
    const auto r = world.get_rot(actor, "Rotation");
    float x[3], y[3], z[3];
    collision_rot_axes(r.pitch,r.yaw,r.roll,x,y,z);
    return add(world.get_vec(actor,"Location"),
              {translation.x*x[0]+translation.y*y[0]+translation.z*z[0],
               translation.x*x[1]+translation.y*y[1]+translation.z*z[1],
               translation.x*x[2]+translation.y*y[2]+translation.z*z[2]});
}

bool combat_pawn_geometry(World& world, Object* pawn, uint8_t mode, std::vector<MeleeBounds>& out) {
    if (mode >= 1u) {
        auto* mesh = read<Object*>(pawn,"Mesh");
        const auto array = read<ScriptArray>(pawn,"CollisionPhysicsAssets");
        const auto i = read<int32_t>(pawn,"CurrentCollisionPhysicsAssetID",-1);
        auto* asset = array.data && i >= 0 && i < array.num ? static_cast<Object* const*>(array.data)[i] : nullptr;
        if (!asset) asset = world.get_object(mesh,"PhysicsAsset");
        if (!asset) asset = world.get_object(world.get_object(mesh,"SkeletalMesh"),"PhysicsAsset");
        if (mesh && asset) return weapon_melee_bounds(world,pawn,mesh,asset,out);
    }
    const auto shape = actor_shape(world,pawn);
    if (!shape.valid()) return false;
    const auto origin = shape.component && shape.kind == ActorShape::Kind::Cylinder ?
        collision_component_origin(world,pawn,shape.component) : shape.location;
    out.push_back({sub(origin,shape.half_extent),add(origin,shape.half_extent),true});
    return true;
}
}
