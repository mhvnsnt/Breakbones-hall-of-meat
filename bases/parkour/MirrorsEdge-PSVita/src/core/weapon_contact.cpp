#include "weapon_contact.h"
#include "natives_kynapse.h"
#include "npc_notifies.h"
#include "movement.h"
#include "particle_source.h"


#include <algorithm>
#include <cstring>
#include <limits>

#include "actor_collision.h"
#include "combat_radius.h"
#include "animtree.h"
#include "sphinx/world_service.h"
#include "config.h"
#include "detmath.h"
#include "collision.h"
#include "collision_instanced.h"
#include "ue_math.h"

#include "kismet.h"
#include "props.h"
#include "world.h"

namespace amr {
bool ShieldSelection::consider(ShieldTest next, int32_t index) {
    if (test != ShieldTest::Overlap && next != ShieldTest::Unavailable) {
        test = next;
        row = index;
    }
    return test == ShieldTest::Overlap;
}

MeleeLane vorpal_primary_lane(ShieldTest shield, ShieldTest body) {
    if (shield == ShieldTest::Overlap || (shield == ShieldTest::Miss && body == ShieldTest::Overlap))
        return MeleeLane::Shield;
    return body == ShieldTest::Overlap ? MeleeLane::Body : MeleeLane::Neither;
}

bool vorpal_front_angles(Rot3 attacker, Rot3 facing, Rot3 reference, float yaw_degrees, float pitch_degrees,
                         float distance_squared) {
    if (distance_squared < .0001f) return true;
    const auto difference = [](int32_t from, int32_t ref, int32_t to) {
        return int32_t((uint32_t(from) + uint32_t(ref) - uint32_t(to) + 32768u) & 65535u) - 32768;
    };
    return float(std::abs(difference(attacker.yaw, reference.yaw, facing.yaw))) < yaw_degrees * 182.0399932861328f &&
           float(std::abs(difference(attacker.pitch, reference.pitch, facing.pitch))) < pitch_degrees * 182.02000427246094f;
}

bool vorpal_shield_fx(MeleeLane lane, uint8_t auxiliary, bool skip_bit, int32_t reaction_index) {
    return lane == MeleeLane::Shield && auxiliary != 0 && !(skip_bit && reaction_index >= 0);
}

bool melee_bounds_overlap(const MeleeBounds& a, const MeleeBounds& b) {
    return a.valid && b.valid &&
        a.min.x <= b.max.x && a.max.x >= b.min.x &&
        a.min.y <= b.max.y && a.max.y >= b.min.y &&
        a.min.z <= b.max.z && a.max.z >= b.min.z;
}

namespace {

enum class Message : uint8_t { Active = 1, Deactive = 2, KeyPose = 3 };

struct MeleeQueue {
    ScriptArray* array = nullptr;
    Struct* type = nullptr;
    int32_t stride = 0;

    uint8_t* item(int32_t index) const {
        return static_cast<uint8_t*>(array->data) + size_t(index) * stride;
    }
    uint8_t* append(Message type_id) const {
        const int32_t next = array->num;
        array_resize(*array, next + 1, stride);
        uint8_t* row = item(next);
        row[type->find_prop(names().make("MeleeAttackMsg"))->offset] = uint8_t(type_id);
        return row;
    }
};

MeleeQueue queue_of(World& world, Object* weapon) {
    Property* prop = world.prop_of(weapon, "MeleeAttackMessageArray");
    Property* inner = prop && prop->pk == PropKind::Array ? prop_inner(prop) : nullptr;
    Struct* type = inner ? prop_struct_type(inner) : nullptr;
    if (!type || !weapon->props) return {};
    return {reinterpret_cast<ScriptArray*>(weapon->props + prop->offset),
            type, prop_element_stride(inner)};
}

void trace(World& world, Object* weapon, const char* message) {
    auto* kismet = world.kismet();
    if (kismet && kismet->trace_enabled())
        kismet->trace_line("f" + std::to_string(world.frame()) + " melee " +
                           weapon->path() + " " + message);
}

void timed_message(Vm& vm, Frame& frame, Object* weapon, Message type) {
    float time = vm.get_float(frame);
    if (type == Message::Deactive && !vm.last_parm_given()) time = -1.f;
    vm.finish(frame);
    MeleeQueue queue = queue_of(*vm.world, weapon);
    if (!queue.array) vm.fail(&frame, "melee weapon has no command queue");
    Property* field = queue.type->find_prop(names().make("MsgTime"));
    std::memcpy(queue.append(type) + field->offset, &time, sizeof time);
}

void active_message(Vm& vm, Frame& frame, Object* weapon, uint8_t*) {
    MeleeQueue queue = queue_of(*vm.world, weapon);
    if (!queue.array) vm.fail(&frame, "melee weapon has no command queue");
    // Parse before appending, since script evaluation can itself call the weapon.
    std::vector<uint8_t> record(size_t(queue.stride));
    vm.get_struct(frame, record.data(), record.size());
    vm.finish(frame);
    const auto offset = queue.type->find_prop(names().make("MeleeAttackMsg"))->offset;
    record[offset] = uint8_t(Message::Active);
    std::memcpy(queue.append(Message::Active), record.data(), record.size());
    remember_references(weapon);
}

void deactivate_message(Vm& vm, Frame& frame, Object* weapon, uint8_t*) {
    timed_message(vm, frame, weapon, Message::Deactive);
}
void key_pose_message(Vm& vm, Frame& frame, Object* weapon, uint8_t*) {
    timed_message(vm, frame, weapon, Message::KeyPose);
}

void copy_field(const Struct& type, const uint8_t* src, const char* field,
                Object& dest, const char* dest_field = nullptr) {
    Property* from = type.find_prop(names().make(field));
    Property* to = dest.cls->find_prop(names().make(dest_field ? dest_field : field));
    if (!from || !to || from->pk != to->pk || from->elem_size != to->elem_size) return;
    if (from->pk == PropKind::Bool) {
        bool_set(to, dest.props + to->offset, bool_get(from, src + from->offset));
    } else {
        std::memcpy(dest.props + to->offset, src + from->offset, size_t(from->elem_size));
    }
}

Object* notify_weapon(World& world, Object* pawn, Object* notify) {
    auto* inv = world.get_object(pawn, "InvManager");
    if (!inv) return nullptr;
    Object* selector = nullptr;
    if (auto* property = world.prop_of(notify, "WeaponClass"))
        std::memcpy(&selector, notify->props + property->offset, sizeof selector);
    auto* equipped = world.get_object(pawn, "Weapon");
    if (selector && selector->kind == ObjKind::Class) {
        auto* want = static_cast<Class*>(selector);
        if (equipped && equipped->is_a(want)) return equipped;
        auto* item = world.get_object(inv, "InventoryChain");
        for (int guard = 0; item && guard < 4096; ++guard, item = world.get_object(item, "Inventory"))
            if (item->is_a(want)) return item;
        return nullptr;
    }
    return equipped;
}

template<class T> T field(const Struct* type, const uint8_t* data, const char* name,
                          int index = 0, T fallback = {}) {
    Property* prop = type ? type->find_prop(names().make(name)) : nullptr;
    if (prop && data && prop->elem_size == sizeof fallback && index >= 0 && index < prop->array_dim)
        std::memcpy(&fallback, data + prop->offset + size_t(index) * prop->elem_size, sizeof fallback);
    return fallback;
}

Object* object_at(Object* object, const char* name, int32_t index) {
    if (!object || !object->props || index < 0) return nullptr;
    const auto array = field<ScriptArray>(object->cls, object->props, name);
    if (index >= array.num || !array.data) return nullptr;
    return static_cast<Object* const*>(array.data)[index];
}

Vec3 add(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 multiply(Vec3 a, float b) { return {a.x * b, a.y * b, a.z * b}; }

Vec3 matrix_plane(const Struct* matrix, const uint8_t* data, const char* name) {
    const Property* row = matrix ? matrix->find_prop(names().make(name)) : nullptr;
    if (!row) return {};
    const Struct* type = prop_struct_type(row);
    const uint8_t* plane = data + row->offset;
    return {field<float>(type, plane, "X"), field<float>(type, plane, "Y"),
            field<float>(type, plane, "Z")};
}

}  // namespace

void MeleeBounds::include(Vec3 p) {
    if (!valid) { min = max = p; valid = true; return; }
    min = {std::min(min.x, p.x), std::min(min.y, p.y), std::min(min.z, p.z)};
    max = {std::max(max.x, p.x), std::max(max.y, p.y), std::max(max.z, p.z)};
}

namespace {

template<class Transform>
MeleeBounds transform_box(Vec3 low, Vec3 high, const Transform& world_point) {
    MeleeBounds bounds;
    for (float x : {low.x, high.x})
        for (float y : {low.y, high.y})
            for (float z : {low.z, high.z}) bounds.include(world_point({x, y, z}));
    return bounds;
}

template<class Rotate, class Emit>
bool collect_body_bounds(Object* body, Vec3 bone, Vec3 component_scale, float mesh_scale,
                         bool asset_bounds, const Rotate& rotate, const Emit& emit) {
    const Property* aggregate = body->cls->find_prop(names().make("AggGeom"));
    const Struct* type = aggregate ? prop_struct_type(aggregate) : nullptr;
    if (!type) return false;
    const uint8_t* base = body->props + aggregate->offset;
    const auto body_point = [&](Vec3 local, Vec3 axes) {
        const Vec3 scaled{local.x * axes.x, local.y * axes.y, local.z * axes.z};
        return add(bone, rotate(multiply(scaled, mesh_scale)));
    };
    const Vec3 simple_scale = asset_bounds
        ? Vec3{component_scale.x, component_scale.x, component_scale.x} : component_scale;
    for (const char* family : {"BoxElems", "SphylElems", "SphereElems", "ConvexElems"}) {
        const auto array = field<ScriptArray>(type, base, family);
        if (!array.data || array.num <= 0) continue;
        const bool convex = std::strcmp(family, "ConvexElems") == 0;
        if (convex && !asset_bounds) return false;
        const Property* array_prop = type->find_prop(names().make(family));
        const Property* inner = array_prop ? prop_inner(array_prop) : nullptr;
        const Struct* shape = inner ? prop_struct_type(inner) : nullptr;
        if (!shape) return false;
        for (int32_t i = 0; i < array.num; ++i) {
            const uint8_t* data = static_cast<const uint8_t*>(array.data) +
                                  size_t(i) * prop_element_stride(inner);
            if (convex) {
                const Property* box = shape->find_prop(names().make("ElemBox"));
                const Struct* box_type = box ? prop_struct_type(box) : nullptr;
                if (!box_type) continue;
                const uint8_t* box_data = data + box->offset;
                if (!field<uint8_t>(box_type, box_data, "IsValid")) continue;
                emit(transform_box(field<Vec3>(box_type, box_data, "Min"),
                                   field<Vec3>(box_type, box_data, "Max"),
                                   [&](Vec3 p) { return body_point(p, component_scale); }));
                continue;
            }
            const Property* transform = shape->find_prop(names().make("TM"));
            const Struct* matrix = transform ? prop_struct_type(transform) : nullptr;
            if (!matrix) return false;
            const uint8_t* tm = data + transform->offset;
            const Vec3 axis_x = matrix_plane(matrix, tm, "XPlane");
            const Vec3 axis_y = matrix_plane(matrix, tm, "YPlane");
            const Vec3 axis_z = matrix_plane(matrix, tm, "ZPlane");
            const Vec3 origin = matrix_plane(matrix, tm, "WPlane");
            const auto world_point = [&](Vec3 p) {
                const Vec3 local = add(origin, add(multiply(axis_x, p.x),
                                                   add(multiply(axis_y, p.y), multiply(axis_z, p.z))));
                return body_point(local, simple_scale);
            };
            if (std::strcmp(family, "BoxElems") == 0) {
                const Vec3 half{.5f * field<float>(shape, data, "X"),
                                .5f * field<float>(shape, data, "Y"),
                                .5f * field<float>(shape, data, "Z")};
                emit(transform_box(multiply(half, -1.f), half, world_point));
            } else {
                const float half = std::strcmp(family, "SphylElems") == 0
                    ? .5f * field<float>(shape, data, "Length") : 0.f;
                const float radius = std::abs(mesh_scale) * field<float>(shape, data, "Radius");
                const float uniform_radius = std::abs(component_scale.x) * radius;
                Vec3 extent{uniform_radius, uniform_radius, uniform_radius};
                if (!asset_bounds) {
                    const Vec3 x = rotate({component_scale.x, 0, 0});
                    const Vec3 y = rotate({0, component_scale.y, 0});
                    const Vec3 z = rotate({0, 0, component_scale.z});
                    extent = {radius * detmath::sqrt(x.x*x.x + y.x*y.x + z.x*z.x),
                              radius * detmath::sqrt(x.y*x.y + y.y*y.y + z.y*z.y),
                              radius * detmath::sqrt(x.z*x.z + y.z*y.z + z.z*z.z)};
                }
                MeleeBounds bounds;
                for (float offset : {-half, half}) {
                    const Vec3 p = world_point({0, 0, offset});
                    bounds.include(add(p, multiply(extent, -1.f)));
                    bounds.include(add(p, extent));
                }
                emit(bounds);
            }
        }
    }
    return true;
}

} // namespace

MeleeBounds physics_asset_pose_bounds(World& world, Object* mesh, Object* asset) {
    Object* owner = world.get_object(mesh, "Owner");
    const auto product = [](Vec3 a, Vec3 b) { return Vec3{a.x*b.x, a.y*b.y, a.z*b.z}; };
    const auto scale_of = [](Object* object, const char* scalar, const char* axes) {
        return object && object->props
            ? multiply(field<Vec3>(object->cls, object->props, axes, 0, {1,1,1}),
                       field<float>(object->cls, object->props, scalar, 0, 1.f))
            : Vec3{1,1,1};
    };
    struct Axes {
        float x[3], y[3], z[3];
        explicit Axes(Rot3 rotation) { collision_rot_axes(rotation.pitch, rotation.yaw, rotation.roll, x, y, z); }
        Vec3 rotate(Vec3 v) const {
            return {v.x*x[0] + v.y*y[0] + v.z*z[0],
                    v.x*x[1] + v.y*y[1] + v.z*z[1],
                    v.x*x[2] + v.y*y[2] + v.z*z[2]};
        }
    };
    const Vec3 component_scale = scale_of(mesh, "Scale", "Scale3D");
    const Vec3 owner_scale = scale_of(owner, "DrawScale", "DrawScale3D");
    const Vec3 scale = product(component_scale, owner_scale);
    const Axes component_rotation(world.get_rot(mesh, "Rotation"));
    const Axes owner_rotation(world.get_rot(owner, "Rotation"));
    const Vec3 offset = world.get_vec(mesh, "Translation");
    const Vec3 pivot = world.get_vec(owner, "PrePivot");
    const Vec3 location = world.get_vec(owner, "Location");
    const Vec3 origin = add(location, owner_rotation.rotate(product(add(offset, multiply(pivot, -1.f)), owner_scale)));

    MeleeBounds bounds;
    const bool uniform = std::abs(scale.x - scale.y) < 1e-4f && std::abs(scale.y - scale.z) < 1e-4f;
    if (uniform && std::abs(scale.x * scale.y * scale.z) > 1e-4f && asset && asset->props) {
        const auto bodies = field<ScriptArray>(asset->cls, asset->props, "BodySetup");
        const auto selected = field<ScriptArray>(asset->cls, asset->props, "BoundsBodies");
        const bool all = world.get_bool(mesh, "bConsiderAllBodiesForBounds");
        auto* tree = animtree_runtime(world, mesh);
        const int count = all ? bodies.num : selected.num;
        for (int i = 0; tree && bodies.data && i < count; ++i) {
            if (!all && !selected.data) break;
            const int32_t index = all ? i : static_cast<const int32_t*>(selected.data)[i];
            if (index < 0 || index >= bodies.num) continue;
            auto* body = static_cast<Object* const*>(bodies.data)[index];
            if (!body || !body->props) continue;
            Vec3 bone;
            Quat orientation;
            const Name name = field<Name>(body->cls, body->props, "BoneName");
            if (!tree->bone_transform(name, 1, &bone, &orientation)) continue;
            const auto part = component_rotation.rotate(product(bone, component_scale));
            const Vec3 center = add(origin, owner_rotation.rotate(product(part, owner_scale)));
            // The bone world transform supplies the location and an unscaled basis.
            const auto rotate = [&](Vec3 point) {
                return owner_rotation.rotate(component_rotation.rotate(quat_rotate(orientation, point)));
            };
            collect_body_bounds(body, center, scale, 1.f, true, rotate, [&](const MeleeBounds& shape) {
                bounds.include(shape.min);
                bounds.include(shape.max);
            });
        }
    }
    if (!bounds.valid) bounds.include(origin);
    return bounds;
}

Object* physics_asset_first_body_material(Object* asset) {
    if (!asset || !asset->props) return nullptr;
    const auto bodies = field<ScriptArray>(asset->cls, asset->props, "BodySetup");
    for (int32_t i = 0; bodies.data && i < bodies.num; ++i) {
        auto* body = static_cast<Object* const*>(bodies.data)[i];
        if (body && body->props)
            if (auto* material = field<Object*>(body->cls, body->props, "PhysMaterial")) return material;
    }
    return nullptr;
}

bool weapon_melee_bounds(World& world, Object* mesh_owner, Object* mesh, Object* asset,
                         std::vector<MeleeBounds>& out, Object* attached_pawn) {
    auto* tree = mesh ? animtree_runtime(world, mesh) : nullptr;
    if (!tree || !asset || !asset->props) return false;
    const auto bodies = field<ScriptArray>(asset->cls, asset->props, "BodySetup");
    if (!bodies.data || !bodies.num) return false;
    Vec3 actor_location = world.get_vec(mesh_owner, "Location");
    float mesh_scale = world.get_float(mesh, "Scale");
    if (mesh_scale == 0.f) mesh_scale = 1.f;
    mesh_scale *= world.get_float(mesh_owner, "DrawScale");
    if (mesh_scale == 0.f) mesh_scale = 1.f;
    const Vec3 component_scale = world.get_vec(mesh, "Scale3D");
    const Vec3 component_offset = world.get_vec(mesh, "Translation");
    Vec3 attachment_location{};
    Quat attachment_rotation{};
    float attachment_scale = 1.f;
    if (attached_pawn) {
        auto* parent = field<Object*>(attached_pawn->cls, attached_pawn->props, "Mesh");
        const auto binding = world.skeletal_attachment(mesh);
        auto* parent_tree = parent ? animtree_runtime(world, parent) : nullptr;
        if (parent != binding.parent || binding.socket.none() || !parent_tree ||
            !parent_tree->socket_transform(binding.socket,
                                          0, &attachment_location, nullptr, &attachment_rotation,
                                          &attachment_scale)) return false;
        Vec3 offset = world.get_vec(parent, "Translation");
        const Rot3 rot = world.get_rot(attached_pawn, "Rotation");
        float x[3], y[3], z[3];
        collision_rot_axes(rot.pitch, rot.yaw, rot.roll, x, y, z);
        attachment_location = add(attachment_location,
            {offset.x*x[0] + offset.y*y[0] + offset.z*z[0],
             offset.x*x[1] + offset.y*y[1] + offset.z*z[1],
             offset.x*x[2] + offset.y*y[2] + offset.z*z[2]});
    }

    for (int32_t b = 0; b < bodies.num; ++b) {
        auto* body = static_cast<Object**>(bodies.data)[b];
        if (!body || !body->props) continue;
        Vec3 bone;
        Quat rotation;
        const Name bone_name = field<Name>(body->cls, body->props, "BoneName");
        if (!tree->bone_transform(bone_name, attached_pawn ? 1 : 0, &bone, &rotation)) return false;
        const Vec3 local_bone{bone.x - actor_location.x, bone.y - actor_location.y, bone.z - actor_location.z};
        if (attached_pawn) {
            bone = add(attachment_location, quat_rotate(attachment_rotation,
                multiply(add(multiply(bone, mesh_scale), component_offset), attachment_scale)));
            rotation = quat_mul(attachment_rotation, rotation);
        } else {
            bone = add(actor_location, add(multiply(local_bone, mesh_scale), component_offset));
        }

        if (!collect_body_bounds(body, bone, component_scale, mesh_scale, false,
                                 [&](Vec3 point) { return quat_rotate(rotation, point); },
                                 [&](const MeleeBounds& bounds) { out.push_back(bounds); })) return false;
    }
    return !out.empty();
}

namespace {

struct MeleeCylinder {
    Vec3 center{};
    float radius = 0.f;
    float half_height = 0.f;
};

MeleeCylinder melee_cylinder(World& world, Object* pawn) {
    auto* cylinder = field<Object*>(pawn->cls, pawn->props, "CylinderComponent");
    if (!cylinder) return {};
    return {world.get_vec(pawn, "Location"), world.get_float(cylinder, "CollisionRadius"),
            world.get_float(cylinder, "CollisionHeight")};
}

bool cylinder_contact(const MeleeCylinder& cylinder, const MeleeBounds& box) {
    if (cylinder.radius <= 0.f || cylinder.half_height <= 0.f ||
        box.max.z < cylinder.center.z - cylinder.half_height ||
        box.min.z > cylinder.center.z + cylinder.half_height) return false;
    const float dx = cylinder.center.x - std::clamp(cylinder.center.x, box.min.x, box.max.x);
    const float dy = cylinder.center.y - std::clamp(cylinder.center.y, box.min.y, box.max.y);
    return dx * dx + dy * dy <= cylinder.radius * cylinder.radius;
}

MeleeQueue hit_list(Object* tracker, const char* name) {
    if (!tracker || !tracker->props) return {};
    Property* property = tracker->cls->find_prop(names().make(name));
    Property* inner = property ? prop_inner(property) : nullptr;
    if (!inner) return {};
    return {reinterpret_cast<ScriptArray*>(tracker->props + property->offset),
            prop_struct_type(inner), prop_element_stride(inner)};
}

uint8_t* tracked_actor(const MeleeQueue& list, Object* actor) {
    for (int32_t i = 0; list.array && i < list.array->num; ++i)
        if (field<Object*>(list.type, list.item(i), "AttackActor") == actor) return list.item(i);
    return nullptr;
}

template<class T> void write_field(Struct* type, uint8_t* data, const char* name, T value) {
    if (auto* property = type->find_prop(names().make(name)))
        if (property->elem_size == sizeof value)
            std::memcpy(data + property->offset, &value, sizeof value);
}

void clear_primary_tracker(World& world, Object* weapon) {
    if (Object* tracker = world.get_object(weapon, "MeleeAttackActorList"); tracker && tracker->outer == weapon)
        for (const char* name : {"AttackActorList", "AttackPawnList"})
            if (auto list = hit_list(tracker, name); list.array) list.array->num = 0;
}

void advance_tracker(Object* info, float dt) {
    for (const char* name : {"AttackActorList", "AttackPawnList"}) {
        const auto list = hit_list(info, name);
        for (int32_t i = 0; list.array && i < list.array->num; ++i) {
            auto* row = list.item(i);
            if (field<int32_t>(list.type, row, "LeftTriggerCount") <= 0) continue;
            const float time = field<float>(list.type, row, "LeftRetriggerTime") - dt;
            write_field(list.type, row, "LeftRetriggerTime", time < .0001f ? -1.f : time);
        }
    }
}

const ConfigKey* weapon_config(World& world, Object* weapon, const std::string& key) {
    const ConfigDb* db = world.game_config();
    const ConfigFile* file = db ? db->file_for_config("AliceWeapon") : nullptr;
    if (!file) return nullptr;
    for (const Class* cls = weapon->cls; cls; cls = cls->super_class())
        if (const ConfigSection* section = file->section(cls->path()))
            if (const ConfigKey* entry = section->find(key)) return entry;
    return nullptr;
}

void project_body_knockback(World& world, Object* weapon, Object* target,
                            Vec3 owner_location, Vec3 victim_location,
                            std::optional<int32_t> row_override = {}, std::optional<uint8_t> strength_override = {}) {
    Object* mesh = field<Object*>(target->cls, target->props, "Mesh");
    if (!mesh) return;
    bool knockback = false;
    const auto strength = strength_override.value_or(world.get_byte(weapon, "CurrentDamageStrength"));
    if (!world.event_parms(target, "ShouldDoKnockBack",
            [&](Function* fn, uint8_t* parms) { write_field(fn, parms, "DmgStrength", strength); },
            [&](Function* fn, const uint8_t* parms) {
                if (auto* p = fn->return_prop) knockback = bool_get(p, parms + p->offset);
            })) {
        world.note_once("MeleeAttackPawnCollisionCheck: victim knockback predicate is unavailable");
        return;
    }
    if (!world.is_live(weapon) || !world.is_live(target) ||
        !mesh->props || field<Object*>(target->cls, target->props, "Mesh") != mesh) return;
    float scale = 0.f;
    float total_time = -1.f;
    Rot3 rotation{};
    if (knockback) {
        const float override_scale = world.get_float(target, "AbsKnockBackScale");
        const float override_time = world.get_float(target, "AbsKnockBackTotalTime");
        const int row = row_override.value_or(field<int32_t>(weapon->cls, weapon->props, "CurrentKnockBackParamID"));
        if (override_scale > -.0001f && override_time > -.0001f) {
            scale = override_scale;
            total_time = override_time;
        } else {
            const ConfigKey* entry = weapon_config(world, weapon, "KnockBackParameter[" + std::to_string(row) + "]");
            if (!entry || !entry->read_float(&scale, "KnockBackScale") ||
                !entry->read_float(&total_time, "KnockBackTotalTime")) {
                world.note_once("MeleeAttackPawnCollisionCheck: selected knockback config is unavailable for " + weapon->cls->path());
                return;
            }
        }
        constexpr float units_per_rad = 65536.f / 6.28318530718f;
        rotation.yaw = ue_round(detmath::atan2(owner_location.y - victim_location.y,
                                             owner_location.x - victim_location.x) * units_per_rad);
    }
    // Project the mesh state for the ordinary planar W1 lanes. Displacement
    // remains the responsibility of the fake-root-motion movement consumer.
    world.set_float(mesh, "FakeRootMotionScale", scale);
    world.set_float(mesh, "FakeRootMotionTotalTime", total_time);
    world.set_float(mesh, "FakeRootMotionPreviousTime", 0.f);
    world.set_float(mesh, "FakeRootMotionCurrentTime", 0.f);
    write_field(mesh->cls, mesh->props, "FakeRootMotionPrecision", int32_t(10));
    const float half_yaw = float(rotation.yaw) * (3.14159265359f / 65536.f);
    const Quat front{0.f, 0.f, detmath::sin(half_yaw), detmath::cos(half_yaw)};
    write_field(mesh->cls, mesh->props, "FakeRootMotionFront", front);
    if (knockback) world.set_byte(mesh, "FakeRootMotionMode", 3);
    world.note_once("MeleeAttackPawnCollisionCheck: fake-root-motion displacement is not integrated");
}

struct ShieldProbe {
    ShieldSelection selection;
    const Struct* type = nullptr;
    const uint8_t* info = nullptr;
    Object* hit_body = nullptr;
};

bool shield_flag(const ShieldProbe& shield, const char* name) {
    const auto* prop = shield.type ? shield.type->find_prop(names().make(name)) : nullptr;
    return prop && prop->pk == PropKind::Bool && bool_get(prop, shield.info + prop->offset);
}

bool dispatch_pawn_hit(World& world, Object* weapon, Object* owner, Object* target,
                       bool npc_attack, const ShieldProbe* shield = nullptr) {
    Object* info = world.get_object(weapon, "MeleeAttackActorList");
    if (!info || info->outer != weapon) {
        Class* type = world.linker().find_class("AliceGame.AttackActorInfo");
        info = type ? world.new_subobject(type, weapon, nullptr) : nullptr;
        if (!info) return false;
        world.set_object(weapon, "MeleeAttackActorList", info);
    }
    const auto list = hit_list(info, "AttackPawnList");
    if (!list.array) return false;
    auto* row = tracked_actor(list, target);
    const int32_t count = row ? field<int32_t>(list.type, row, "LeftTriggerCount")
                              : field<int32_t>(weapon->cls, weapon->props, "MeleeAttackMaxTriggerCount");
    if (row && (count <= 0 || field<float>(list.type, row, "LeftRetriggerTime") >= .0001f)) return true;
    const auto other = hit_list(world.get_object(weapon, "RadiusAttackActorList"), "AttackPawnList");
    if (auto* r = tracked_actor(other, target))
        if (field<int32_t>(other.type, r, "LeftTriggerCount") > 0) return true;

    const int mode = npc_attack ? world.get_byte(weapon, "CurrentFireMode") : 1;
    Object* damage_type = object_at(weapon, "InstantHitDamageTypes", mode);
    Object* controller = world.get_object(owner, "Controller");
    if (!damage_type || !controller) return false;
    const auto hit = world.get_vec(owner, "Location");
    const auto victim = world.get_vec(target, "Location");
    Vec3 delta{victim.x-hit.x, victim.y-hit.y, victim.z-hit.z};
    const float squared = delta.x*delta.x + delta.y*delta.y + delta.z*delta.z;
    Vec3 momentum = squared < 1e-8f ? Vec3{} : squared == 1.f ? delta
                                   : multiply(delta, 1.f / detmath::sqrt(squared));
    momentum.y = 0.f;

    int32_t damage = 0;
    if (!weapon_melee_damage(world, weapon, owner, target, npc_attack, &damage)) return false;
    weapon_pre_attack_hit(world, weapon, target, 1, shield != nullptr, shield ? shield->selection.row : -1);
    if (!row) {
        const auto i = list.array->num;
        array_resize(*list.array, i + 1, list.stride);
        row = list.item(i);
        write_field(list.type, row, "AttackActor", target);
        note_reference(info, target);
    }
    write_field(list.type, row, "LeftTriggerCount", std::max(0, count - 1));
    write_field(list.type, row, "LeftRetriggerTime", world.get_float(weapon, "MeleeAttackRetriggerTime"));
    if (shield) {
        const int32_t index = shield->selection.row;
        if (!world.event_parms(target, "ShieldDamage", [&](Function* fn, uint8_t* parms) {
            write_field(fn, parms, "Damage", damage);
            write_field(fn, parms, "InstigatedBy", controller);
            write_field(fn, parms, "HitLocation", hit);
            write_field(fn, parms, "Momentum", momentum);
            write_field(fn, parms, "DamageType", damage_type);
            write_field(fn, parms, "DamageCauser", weapon);
            write_field(fn, parms, "ShieldIndex", index);
        })) return false;
        const bool alice_react = shield_flag(*shield, "PlayAliceReactAnimVorpalBlade");
        if (alice_react && owner->is_a(world.linker().find_class("AliceGame.AlicePawn")))
            world.event_parms(owner, "DoHitShieldReaction", [&](Function* fn, uint8_t* parms) {
                write_field(fn, parms, "HitPawn", target);
                write_field(fn, parms, "ShieldPawn", target);
                write_field(fn, parms, "ShieldIndex", index);
            });
        auto* service = world.sphinx_service();
        const Name reaction = field<Name>(shield->type, shield->info, "ReactByVorpalBladePackage");
        const int32_t package = service ? service->shield_reaction_index(target, reaction) : -1;
        if (package >= 0)
            notify_shield_react(world, world.get_object(target, "Controller"), package,
                                shield_flag(*shield, "CanBreakStrikBack"));
        // The extra live collision rows are a separate virtual. The authored
        // Madcap has none and the retail return is 2 on that lane.
        if (vorpal_shield_fx(MeleeLane::Shield, 2,
                            shield_flag(*shield, "ReactByVorpalBladeSkipPlayPhysMaterialEffect"), package)) {
            world.event_parms(weapon, "PlayShieldPhysicsMaterialEffect", [&](Function* fn, uint8_t* parms) {
                write_field(fn, parms, "TargetPawn", target);
                auto* row_prop = fn->find_prop(names().make("ShieldResult"));
                if (auto* type = prop_struct_type(row_prop))
                    write_field(type, parms + row_prop->offset, "ShieldIndex", index);
                auto* prop = fn->find_prop(names().make("CollisionResult"));
                if (auto* type = prop_struct_type(prop)) {
                    write_field(type, parms + prop->offset, "HitBodySetUp", shield->hit_body);
                    write_field(type, parms + prop->offset, "EffectSocketIndex", int32_t(-1));
                }
            });
        }
        trace(world, weapon, ("ShieldDamage " + target->path() + " row=" + std::to_string(index) +
              " shield_result=" + std::to_string(int(shield->selection.test)) +
              " health=" + std::to_string(field<int32_t>(target->cls, target->props, "Health"))).c_str());
        return true;
    }
    world.set_byte(target, "CurrentDmgStrength", world.get_byte(weapon, "CurrentDamageStrength"));
    project_body_knockback(world, weapon, target, hit, victim);
    const int32_t before = field<int32_t>(target->cls, target->props, "Health");
    const bool dispatched = world.event_parms(target, "TakeDamage", [&](Function* fn, uint8_t* parms) {
        // Script overrides preserve parameter positions but rename these two.
        write_field(fn, parms, "Damage", damage);
        write_field(fn, parms, "DamageAmount", damage);
        write_field(fn, parms, "InstigatedBy", controller);
        write_field(fn, parms, "EventInstigator", controller);
        write_field(fn, parms, "HitLocation", hit);
        write_field(fn, parms, "Momentum", momentum);
        write_field(fn, parms, "DamageType", damage_type);
        write_field(fn, parms, "DamageCauser", weapon);
    });
    const int32_t after = field<int32_t>(target->cls, target->props, "Health");
    trace(world, weapon, ("TakeDamage " + owner->path() + " -> " + target->path() +
                         " damage=" + std::to_string(damage) + " health=" +
                         std::to_string(before) + " -> " + std::to_string(after)).c_str());
    return dispatched;
}

std::string trace_point(const Vec3& p) {
    return std::to_string(p.x) + "," + std::to_string(p.y) + "," + std::to_string(p.z);
}

void trace_melee_cylinder(World& world, Object* weapon, Object* victim, const MeleeCylinder& cylinder) {
    auto* kismet = world.kismet();
    if (!kismet || !kismet->trace_enabled()) return;
    trace(world, weapon, ("victim cylinder " + victim->path() + " center=" + trace_point(cylinder.center) +
                          " radius=" + std::to_string(cylinder.radius) +
                          " halfHeight=" + std::to_string(cylinder.half_height)).c_str());
}

void trace_melee_bounds(World& world, Object* weapon, Object* actor, const char* role,
                        const std::vector<MeleeBounds>& bounds) {
    auto* kismet = world.kismet();
    if (!kismet || !kismet->trace_enabled()) return;
    std::string result = std::string(role) + " bounds " + actor->path();
    for (const auto& box : bounds) result += " [" + trace_point(box.min) + " -> " + trace_point(box.max) + "]";
    trace(world, weapon, result.c_str());
}


MeleeBounds component_bounds(Object* component) {
    if (!component || !component->props) return {};
    const auto* bounds = component->cls->find_prop(names().make("Bounds"));
    const auto* type = bounds ? prop_struct_type(bounds) : nullptr;
    if (!type) return {};
    const uint8_t* data = component->props + bounds->offset;
    const auto center = field<Vec3>(type, data, "Origin");
    const auto extent = field<Vec3>(type, data, "BoxExtent");
    if (extent.x <= 0.f && extent.y <= 0.f && extent.z <= 0.f) return {};
    return {add(center, multiply(extent, -1.f)), add(center, extent), true};
}

struct ReflectedRow {
    const Struct* type = nullptr;
    const uint8_t* data = nullptr;
};

ReflectedRow array_row(Object* owner, const char* name, int32_t index) {
    if (!owner || index < 0) return {};
    const auto* prop = owner->cls->find_prop(names().make(name));
    const auto* elem = prop_inner(prop);
    const auto* type = prop_struct_type(elem);
    const auto list = field<ScriptArray>(owner->cls, owner->props, name);
    if (!type || !list.data || index >= list.num) return {};
    return {type, static_cast<const uint8_t*>(list.data) + size_t(index) * prop_element_stride(elem)};
}

ShieldProbe vorpal_shield_probe(World& world, Object* weapon, Object* owner, Object* target, uint8_t mode,
                                Vec3 victim_center, bool victim_valid, const std::vector<MeleeBounds>& attack) {
    ShieldProbe result;
    if (!victim_valid || !npc_can_shield(world, target)) return result;
    const auto shields = field<ScriptArray>(target->cls, target->props, "ShieldComponentsArray");
    for (int32_t i = 0; i < shields.num; ++i) {
        if (!npc_is_shield_active(world, target, i)) continue;
        const auto row = array_row(target, "ShieldComponentsArray", i);
        const auto* info = row.type ? row.type->find_prop(names().make("ShieldInfo")) : nullptr;
        ShieldProbe candidate;
        candidate.type = prop_struct_type(info);
        if (!candidate.type) continue;
        candidate.info = row.data + info->offset;
        if (shield_flag(candidate, "bNoBlockVorpalBlade")) continue;
        auto* asset = field<Object*>(candidate.type, candidate.info, "ShieldPhysicsAsset");
        const auto part = array_row(target, "NPCAttachmentComponentsArray",
                                    field<int32_t>(row.type, row.data, "ComponentIndex", 0, -1));
        auto* mesh = field<Object*>(part.type, part.data, "CurrentAttachmentMeshComponent");
        auto* tree = animtree_runtime(world, mesh);
        if (!asset || !tree) {
            trace(world, weapon, ("shield row " + std::to_string(i) + " missing live mesh or asset").c_str());
            continue;
        }
        const Vec3 attack_origin = world.get_vec(owner, "Location");
        Vec3 facing = mode == 2 ? Vec3{} : victim_center;
        Rot3 rotation = mode == 2 ? Rot3{} : world.get_rot(target, "Rotation");
        if (mode != 2)
            animtree_world_socket(world, mesh, target,
                field<Name>(candidate.type, candidate.info, "ShieldOrientSocket"), &facing, &rotation);
        const float direction[] = {attack_origin.x-facing.x, attack_origin.y-facing.y, attack_origin.z-facing.z};
        const float squared = direction[0]*direction[0] + direction[1]*direction[1] + direction[2]*direction[2];
        if (squared >= .0001f) {
            int32_t angles[3];
            vector_to_rot(direction, angles);
            if (field<uint8_t>(candidate.type, candidate.info, "ShieldOrient") != 0 ||
                !vorpal_front_angles({angles[0], angles[1], angles[2]}, rotation,
                    field<Rot3>(candidate.type, candidate.info, "ShieldOrientRefAngle"),
                    field<float>(candidate.type, candidate.info, "ShieldAreaAngle0"),
                    field<float>(candidate.type, candidate.info, "ShieldAreaAngle1"), squared)) {
                trace(world, weapon, ("shield row " + std::to_string(i) + " facing rejected facing=" +
                    std::to_string(rotation.yaw) + "/" + std::to_string(rotation.pitch) + " attacker=" +
                    std::to_string(angles[1]) + "/" + std::to_string(angles[0])).c_str());
                continue;
            }
        }
        const auto bodies = field<ScriptArray>(asset->cls, asset->props, "BodySetup");
        bool usable = false;
        bool overlap = false;
        for (int32_t j = 0; bodies.data && j < bodies.num && !overlap; ++j) {
            auto* body = static_cast<Object* const*>(bodies.data)[j];
            if (!body) continue;
            Vec3 bone;
            Quat basis;
            if (!tree->bone_transform(field<Name>(body->cls, body->props, "BoneName"), 1, &bone, &basis) ||
                !animtree_component_to_world(world, mesh, target, &bone)) continue;
            const auto rotate = [&](Vec3 point) {
                point = quat_rotate(basis, point);
                animtree_component_to_world(world, mesh, target, &point, true);
                return point;
            };
            collect_body_bounds(body, bone, {1,1,1}, 1.f, false, rotate, [&](const MeleeBounds& box) {
                usable = true;
                for (const auto& blade : attack) if (melee_bounds_overlap(blade, box)) {
                    candidate.hit_body = body;
                    overlap = true;
                    break;
                }
            });
        }
        if (!usable) {
            trace(world, weapon, ("shield row " + std::to_string(i) + " has no posed shapes").c_str());
            continue;
        }
        const auto test = overlap ? ShieldTest::Overlap : ShieldTest::Miss;
        candidate.selection = result.selection;
        const bool stop = candidate.selection.consider(test, i);
        result = candidate;
        if (stop) break;
    }
    return result;
}

MeleeBounds breakable_collision_bounds(World& world, Object* target, Object* component,
                                        const Vec3& query_center, float radius) {
    Object* mesh = world.get_object(component, "StaticMesh");
    Vec3 center{}, extent{};
    if (!cached_static_mesh_bounds(mesh, center, extent)) return {};
    float actor_matrix[16], actor_axes[3];
    collision_component_parent_transform(target, component, actor_matrix, actor_axes);
    const auto translation = world.get_vec(component, "Translation");
    const auto rotation = world.get_rot(component, "Rotation");
    const auto scale = multiply(world.get_vec(component, "Scale3D"), world.get_float(component, "Scale"));
    float x[3], y[3], z[3];
    collision_rot_axes(rotation.pitch, rotation.yaw, rotation.roll, x, y, z);
    const auto to_world = [&](Vec3 p) {
        const auto q = add(translation, {p.x*scale.x*x[0] + p.y*scale.y*y[0] + p.z*scale.z*z[0],
                                         p.x*scale.x*x[1] + p.y*scale.y*y[1] + p.z*scale.z*z[1],
                                         p.x*scale.x*x[2] + p.y*scale.y*y[2] + p.z*scale.z*z[2]});
        return transform_collision_point<4>(actor_matrix, {actor_axes[0], actor_axes[1], actor_axes[2]}, q);
    };
    const auto origin = to_world(center);
    const Vec3 offset{query_center.x - origin.x, query_center.y - origin.y, query_center.z - origin.z};
    float max_scale = 0.f;
    for (int row = 0; row < 3; ++row)
        for (int axis = 0; axis < 3; ++axis)
            max_scale = std::max(max_scale, std::fabs(actor_matrix[row * 4 + axis] * actor_axes[row]));
    const float reach = 3.f * max_scale * (std::fabs(extent.x * scale.x) +
                                          std::fabs(extent.y * scale.y) + std::fabs(extent.z * scale.z));
    // Reject distant components before building their exact world AABB.
    const float limit = radius + reach + 1.f;
    if (std::fabs(offset.x) > limit || std::fabs(offset.y) > limit || std::fabs(offset.z) > limit)
        return {};
    return transform_box(add(center, multiply(extent, -1.f)), add(center, extent), to_world);
}

void inspect_breakable_contacts(World& world, Object* weapon, Object* pawn, float radius) {
    const auto* clone = world.linker().find_class("AliceGame.AliceClonePawn");
    const auto* breakable = world.linker().find_class("AliceGame.GameBreakableActor");
    if (!breakable) return;
    const auto attacker_alive = [&] {
        return world.is_live(pawn) && world.is_live(weapon) &&
               world.get_object(weapon, "Instigator") == pawn;
    };
    MeleeBounds weapon_box;
    bool sampled_weapon = false;
    std::vector<Object*> dispatched_targets;
    size_t cursor = 0;
    while (auto* target = world.next_actor_of_class(breakable, &cursor)) {
        if (!attacker_alive()) return;
        if (!world.is_live(target) || !world.get_bool(target, "bCollideActors") ||
            std::find(dispatched_targets.begin(), dispatched_targets.end(), target) != dispatched_targets.end())
            continue;
        auto* controller = world.get_object(pawn, "Controller");
        const bool player = controller && world.get_bool(controller, "bIsPlayer");
        const bool alice = player || (clone && pawn->is_a(clone));
        const auto center = world.get_vec(pawn, "Location");
        const bool alice_lane = alice && world.get_bool(target, "bCanBreakByAlice");
        const bool npc_lane = !player && world.get_bool(target, "bCanBreakByNPC");
        if (!alice_lane && !npc_lane) continue;
        auto* component = field<Object*>(target->cls, target->props, "CollisionComponent");
        if (!component || !world.get_bool(component, "CollideActors")) continue;
        const auto target_box = breakable_collision_bounds(world, target, component, center, radius);
        if (!target_box.valid) continue;
        const float dx = center.x - std::clamp(center.x, target_box.min.x, target_box.max.x);
        const float dy = center.y - std::clamp(center.y, target_box.min.y, target_box.max.y);
        const float dz = center.z - std::clamp(center.z, target_box.min.z, target_box.max.z);
        if (dx*dx + dy*dy + dz*dz > radius*radius) continue;

        if (!sampled_weapon) {
            sampled_weapon = true;
            auto* mesh = field<Object*>(weapon->cls, weapon->props, "Mesh");
            const auto assets = field<ScriptArray>(weapon->cls, weapon->props, "SelfCollisionPhysicsAsset");
            const auto index = field<int32_t>(weapon->cls, weapon->props, "CurrentCollisionPhysicsAssetID");
            // A negative ID leaves the asset unselected. The render or mesh
            // component bounds are the fallback for an unselected asset.
            auto* asset = index >= 0 && assets.num > 0
                ? object_at(weapon, "SelfCollisionPhysicsAsset", std::min(index, assets.num - 1)) : nullptr;
            if (asset) {
                std::vector<MeleeBounds> shapes;
                if (weapon_melee_bounds(world, weapon, mesh, asset, shapes, pawn))
                    for (const auto& box : shapes) { weapon_box.include(box.min); weapon_box.include(box.max); }
            } else {
                weapon_box = component_bounds(field<Object*>(weapon->cls, weapon->props, "RenderComponent"));
                if (!weapon_box.valid) weapon_box = component_bounds(mesh);
            }
            if (!weapon_box.valid) return;
        }
        if (!melee_bounds_overlap(weapon_box, target_box)) continue;
        int32_t damage = 0;
        if (!weapon_melee_damage(world, weapon, pawn, nullptr, !alice_lane, &damage)) continue;
        const auto types = field<ScriptArray>(weapon->cls, weapon->props, "InstantHitDamageTypes");
        Object* damage_type = types.num >= 2 ? object_at(weapon, "InstantHitDamageTypes", 1)
                                            : world.linker().find_class("Engine.DamageType");
        // Script callbacks can remove actors from earlier slots or append
        // new ones. Restart at a moved cursor without hitting a target twice.
        const auto repair_cursor = [&] {
            const auto& actors = world.actors();
            if (cursor > actors.size() || actors[cursor - 1] != target) cursor = 0;
        };
        bool valid_type = true;
        world.event_parms(target, "IsValidDamageType", [&](Function* fn, uint8_t* parms) {
            write_field(fn, parms, "DamageType", damage_type);
        }, [&](Function* fn, const uint8_t* parms) {
            if (const auto* result = fn->return_prop)
                valid_type = bool_get(result, parms + result->offset);
        });
        sampled_weapon = false;
        weapon_box = {};
        if (!attacker_alive()) return;
        if (!world.is_live(target)) {
            repair_cursor();
            continue;
        }
        controller = world.get_object(pawn, "Controller");
        if (alice_lane && !valid_type)
            world.note_once("Breakable melee: optional rejected-damage effect is unavailable");
        dispatched_targets.push_back(target);
        const bool dispatched = world.event_parms(target, "TakeDamage", [&](Function* fn, uint8_t* parms) {
            write_field(fn, parms, "Damage", damage);
            write_field(fn, parms, "EventInstigator", controller);
            write_field(fn, parms, "DamageType", damage_type);
        });
        repair_cursor();
        if (world.kismet() && world.kismet()->trace_enabled()) {
            trace(world, weapon, ("breakable TakeDamage " + target->path() + " damage=" +
                  std::to_string(damage) + " class=" + (damage_type ? damage_type->path() : "None") +
                  " dispatched=" + std::to_string(dispatched) +
                  " collides=" + std::to_string(world.get_bool(target, "bCollideActors")) +
                  " hidden=" + std::to_string(world.get_bool(target, "bHidden"))).c_str());
        }
    }
}

// These two zero-extent traces are world/mover/terrain queries, not pawn
// admission. 0x2886 differs from 0x2086 only by requesting material.
std::vector<CollisionHit> radius_world_ray(World& world, Object* weapon, const RadiusRay& ray) {
    ActorLineTrace policy{weapon, ActorTraceTargets::World};
    auto hits = actor_trace_hits(world, weapon, ray.start, ray.end, {}, false, &policy);
    if (auto* geometry = collision_world()) {
        auto query = policy.geometry_query(&hits);
        CollisionHit nearest;
        geometry->line_trace(ray.start, ray.end, {}, &nearest, nullptr, -2.f, false, SweepContact::Any, &query);
    }
    std::stable_sort(hits.begin(), hits.end(), [](const auto& a, const auto& b) { return a.time < b.time; });
    return hits;
}

Object* radius_surface_material(World& world, Object* component) {
    if (auto* mat = world.get_object(component, "PhysMaterialOverride")) return mat;
    if (auto* mat = world.get_object(component, "PhysMaterial")) return mat;
    Object* material = object_at(component, "Materials", 0);
    if (component && field<ScriptArray>(component->cls, component->props, "Materials").num == 1) {
        for (int i = 0; material && i < 32; ++i) {
            if (auto* mat = world.get_object(material, "PhysMaterial")) return mat;
            material = world.get_object(material, "Parent");
        }
    }
    return nullptr;
}

void radius_material_fx(World& world, Object* weapon, const CollisionHit& hit, Object* material) {
    if (!hit.actor || !material) return;
    world.event_parms(weapon,"PlayPhysicalMaterialHitWall",[&](Function* fn,uint8_t* parms) {
        write_field(fn,parms,"HitLocation",hit.location);
        write_field(fn,parms,"HitNormal",hit.normal);
        write_field(fn,parms,"HitMaterial",material);
        write_field(fn,parms,"HitActor",hit.actor);
    });
}

void inspect_radius_pawns(World& world, Object* weapon, bool clock_bomb = false) {
    if (!world.get_bool(weapon,"bRadiusAttackCollisionTestActive")) return;
    auto* owner = world.get_object(weapon,"Instigator");
    if (!world.is_live(owner)) return;
    Vec3 origin = world.get_vec(owner,"Location");
    const auto socket = world.get_name(weapon,"RadiusAttackSocket");
    if (!socket.none()) {
        auto* mesh = field<Object*>(weapon->cls,weapon->props,"Mesh");
        if (!mesh) mesh = field<Object*>(owner->cls,owner->props,"Mesh");
        animtree_world_socket(world,mesh,owner,socket,&origin,nullptr);
    }
    if (world.get_bool(weapon,"bTraceAttackLocationOnGround")) {
        const float depth = world.get_float(weapon,"TraceGroundZDiff");
        const auto hits = radius_world_ray(world,weapon,{origin,add(origin,{0,0,-depth}),0x2086u});
        for (const auto& hit : hits) if (hit.actor) { origin = hit.location; break; }
    }
    world.set_vec(weapon,"RadiusAttackLocation",origin);
    const CombatSphere sphere{origin,world.get_float(weapon,"RadiusDamageLength")};
    auto* npc_class = world.linker().find_class("AliceGame.AliceGameKynapsePawn");
    auto* alice_class = world.linker().find_class("AliceGame.AlicePawn");
    auto* clone_class = world.linker().find_class("AliceGame.AliceClonePawn");
    std::vector<Object*> candidates;
    for (auto* target : world.actors()) {
        if (!world.is_live(target) || !target->is_a(world.pawn_class()) || target == owner) continue;
        const auto shape = actor_shape(world,target);
        const auto center = shape.valid() ? shape.location : world.get_vec(target,"Location");
        if (combat_sphere_overlaps(sphere,{add(center,multiply(shape.half_extent,-1.f)),
                                         add(center,shape.half_extent),true}))
            candidates.push_back(target);
    }
    for (auto* target : candidates) {
        if (!world.is_live(owner) || !world.is_live(weapon)) return;
        if (!world.is_live(target)) continue;
        const auto list = hit_list(world.get_object(weapon,"RadiusAttackActorList"),"AttackPawnList");
        if (!list.array || !list.type) return;
        const auto melee = hit_list(world.get_object(weapon,"MeleeAttackActorList"),"AttackPawnList");
        const auto shape = actor_shape(world,target);
        auto* component = field<Object*>(target->cls,target->props,"CollisionComponent");
        auto box = component_bounds(component);
        if (!box.valid && shape.valid()) {
            const auto center = collision_component_origin(world,target,component);
            box = {add(center,multiply(shape.half_extent,-1.f)),add(center,shape.half_extent),true};
        }
        const float delta_z = box.valid ? origin.z-(box.min.z+box.max.z)*.5f : 0.f;
        const float extent_z = box.valid ? (box.max.z-box.min.z)*.5f : 0.f;
        auto* seen = tracked_actor(list,target);
        auto* melee_seen = tracked_actor(melee,target);
        const auto remaining = [](const MeleeQueue& q, const uint8_t* row) -> std::optional<int32_t> {
            return row ? std::optional<int32_t>(field<int32_t>(q.type,row,"LeftTriggerCount")) : std::nullopt;
        };
        const bool npc = target->is_a(npc_class);
        const bool alice = target->is_a(alice_class);
        const bool valid = world.get_bool(target,"bCollideActors") && !world.get_bool(target,"bHidden") &&
                           field<int32_t>(target->cls,target->props,"Health") > 0;
        const bool clone_target = target->is_a(clone_class);
        // The shipped dummy weapon's clone-target permission is clear.
        const bool common = weapon_radius_target_admitted(valid,false,npc,alice || clone_target,
            clock_bomb || world.get_bool(weapon,"CanRadiusHitOtherNPC"),remaining(melee,melee_seen),remaining(list,seen),
            field<float>(list.type,seen,"LeftRetriggerTime"),
            component && box.valid && world.get_bool(weapon,"bUseRadiusZDiffCheck"),delta_z,extent_z,
            world.get_float(weapon,"RadiusZDiffCheckHeight"));
        if (!common || (clock_bomb && !npc)) continue;
        std::vector<MeleeBounds> bodies;
        const auto mode = std::min(world.get_byte(weapon,"AttackCollisionMode"),world.get_byte(target,"PawnDamageCollisionModeFilter"));
        const bool body_hit = combat_pawn_geometry(world,target,mode,bodies) &&
            std::any_of(bodies.begin(),bodies.end(),[&](const auto& b){ return combat_sphere_overlaps(sphere,b); });
        if (!body_hit) continue;
        const bool shield_hit = world.get_bool(target,"bInShield") || npc_can_shield(world,target);
        if (clock_bomb) {
            if (!clone_radius_body_admitted(npc, clone_target, false, common, body_hit, shield_hit)) continue;
        } else if (shield_hit) {
            trace(world,weapon,("unresolved NPC weapon-radius shield +0x438 at 0x82AF6B80 target="+target->path()).c_str());
            return;
        }
        const auto count = seen ? field<int32_t>(list.type,seen,"LeftTriggerCount") :
                                 field<int32_t>(weapon->cls,weapon->props,"RadiusDamageMaxTriggerCount");
        if (!seen) {
            const auto index = list.array->num;
            array_resize(*list.array,index+1,list.stride);
            seen = list.item(index);
            write_field(list.type,seen,"AttackActor",target);
            note_reference(world.get_object(weapon,"RadiusAttackActorList"),target);
        }
        write_field(list.type,seen,"LeftTriggerCount",std::max(0,count-1));
        write_field(list.type,seen,"LeftRetriggerTime",world.get_float(weapon,"RadiusDamageRetriggerTime"));
        auto* alice_owner = world.get_object(owner, "MyAlicePawn");
        const auto base_damage = world.get_float(weapon,"RadiusDamageValue");
        const int32_t damage = clock_bomb ?
            clone_radius_damage(base_damage,
                                world.is_live(alice_owner) ? world.get_float(alice_owner, "AttackInc_Percent") : 0.f,
                                alice, world.get_bool(weapon, "bDecreaseHPWhenHitAlice")) :
            radius_damage_packet(base_damage, field<int32_t>(weapon->cls,weapon->props,"RadiusDamageForNPCs",0,-1),npc);
        auto* controller = world.get_object(owner,"Controller");
        auto* type = object_at(weapon,"InstantHitDamageTypes",world.get_byte(weapon,"CurrentFireMode"));
        const Vec3 momentum = combat_safe_normal(multiply(world.get_vec(owner,"Location"),-1.f));
        world.set_byte(target,"CurrentDmgStrength",world.get_byte(weapon,"CurrentDamageStrength"));
        project_body_knockback(world,weapon,target,origin,world.get_vec(target,"Location"));
        if (!world.is_live(owner) || !world.is_live(weapon)) return;
        if (!world.is_live(target)) continue;
        if (!world.event_parms(target,"TakeDamage",[&](Function* fn,uint8_t* parms) {
            write_field(fn,parms,"Damage",damage);
            write_field(fn,parms,"DamageAmount",damage);
            write_field(fn,parms,"InstigatedBy",controller);
            write_field(fn,parms,"EventInstigator",controller);
            write_field(fn,parms,"HitLocation",Vec3{});
            write_field(fn,parms,"Momentum",momentum);
            write_field(fn,parms,"DamageType",type);
        })) return;
        if (!world.is_live(owner) || !world.is_live(weapon)) return;
        if (alice)
            if (auto* sphinx = world.sphinx_service()) sphinx->notify_player_hit(owner);
        trace(world,weapon,(std::string(clock_bomb ? "Clock Bomb radius TakeDamage " : "NPC weapon radius TakeDamage ")+target->path()+" raw="+std::to_string(damage)).c_str());
        if (!world.is_live(weapon)) return;
    }
}

void inspect_pawn_contacts(World& world, Object* weapon) {
    if (!world.get_bool(weapon, "bMeleeWeaponAbility")) return;
    Object* owner = world.get_object(weapon, "Owner");
    if (!owner || !world.is_live(owner) || !owner->is_a(world.pawn_class())) return;
    const float radius = world.get_float(weapon, "WeaponMeleeRange");
    if (!(radius > 0.f)) return;
    const Vec3 from = world.get_vec(owner, "Location");
    Class* npc = world.linker().find_class("AliceGame.AliceGameKynapsePawn");
    const bool npc_attack = owner->is_a(npc);
    const bool allow_npc_targets = world.melee_activation(weapon).allow_npc_targets;
    std::vector<Object*> candidates;
    for (Object* target : world.actors()) {
        if (!target || target == owner || !target->is_a(world.pawn_class()) ||
            !world.is_live(target) || world.get_bool(target, "bHidden") ||
            field<int32_t>(target->cls, target->props, "Health") <= 0 ||
            (npc_attack && target->is_a(npc) && !allow_npc_targets)) continue;
        const Vec3 to = world.get_vec(target, "Location");
        const Vec3 delta{from.x - to.x, from.y - to.y, from.z - to.z};
        if (delta.x*delta.x + delta.y*delta.y + delta.z*delta.z <= radius*radius)
            candidates.push_back(target);
    }
    const bool vorpal = !npc_attack && owner && world.get_byte(weapon, "WeaponTypeEnum") == 1 &&
        weapon->is_a(world.linker().find_class("AliceGame.WeaponForAlice"));
    std::vector<MeleeBounds> attack;
    bool prepared = false;
    for (Object* target : candidates) {
        if (!world.is_live(target)) continue;
        if (!npc_attack && target->is_a(npc)) {
            const char* bypass = nullptr;
            if (weapon->is_a(world.linker().find_class("AliceGame.HobbyHorse"))) bypass = "bSkipCheckHobbyHorse";
            else if (vorpal && world.get_byte(target, "CollisionType") == 3) bypass = "bSkipCheckVorpalBlade";
            if (bypass && world.get_bool(target, bypass)) continue;
        }
        if (world.get_byte(weapon, "SelfCollisionMode") != 1) {
            world.note_once("MeleeAttackPawnCollisionCheck: attacking mode requires a shape handler");
            return;
        }
        if (!prepared) {
            Object* mesh_owner = npc_attack ? owner : weapon;
            Object* mesh = field<Object*>(mesh_owner->cls, mesh_owner->props, "Mesh");
            const int32_t selected = field<int32_t>(weapon->cls, weapon->props, "CurrentCollisionPhysicsAssetID");
            Object* asset = object_at(weapon, "SelfCollisionPhysicsAsset", selected);
            if (!asset) asset = world.get_object(mesh, "PhysicsAsset");
            if (!weapon_melee_bounds(world, mesh_owner, mesh, asset, attack, npc_attack ? nullptr : owner)) {
                attack.clear();
                if (!vorpal) {
                    world.note_once("MeleeAttackPawnCollisionCheck: selected attacking asset has no supported live bone bounds");
                    return;
                }
                auto bounds = component_bounds(field<Object*>(weapon->cls, weapon->props, "CollisionComponent"));
                if (!bounds.valid) bounds = component_bounds(mesh);
                if (bounds.valid) attack.push_back(bounds);
            }
            prepared = true;
            trace_melee_bounds(world, weapon, owner, "attacker", attack);
        }
        const uint8_t mode = std::min(world.get_byte(weapon, "AttackCollisionMode"),
                                       world.get_byte(target, "PawnDamageCollisionModeFilter"));
        bool overlap = false;
        MeleeBounds victim_bounds;
        if (mode == 0) {
            const MeleeCylinder cylinder = melee_cylinder(world, target);
            trace_melee_cylinder(world, weapon, target, cylinder);
            const auto shape = actor_shape(world, target);
            if (shape.valid())
                victim_bounds = {add(shape.location, multiply(shape.half_extent, -1.f)),
                                 add(shape.location, shape.half_extent), true};
            for (const auto& shape : attack)
                if (cylinder_contact(cylinder, shape)) { overlap = true; break; }
        } else if (mode == 1) {
            std::vector<MeleeBounds> victim;
            Object* mesh = field<Object*>(target->cls, target->props, "Mesh");
            const int32_t index = field<int32_t>(target->cls, target->props, "CurrentCollisionPhysicsAssetID");
            Object* asset = object_at(target, "CollisionPhysicsAssets", index);
            if (!asset) asset = world.get_object(mesh, "PhysicsAsset");
            if (!asset) asset = world.get_object(world.get_object(mesh, "SkeletalMesh"), "PhysicsAsset");
            if (asset && !weapon_melee_bounds(world, target, mesh, asset, victim)) {
                world.note_once("MeleeAttackPawnCollisionCheck: selected victim asset has no supported live bone bounds");
                continue;
            }
            for (const auto& shape : victim) {
                if (shape.valid) {
                    victim_bounds.include(shape.min);
                    victim_bounds.include(shape.max);
                }
            }
            const MeleeCylinder fallback = victim.empty() ? melee_cylinder(world, target) : MeleeCylinder{};
            if (victim.empty()) trace_melee_cylinder(world, weapon, target, fallback);
            else trace_melee_bounds(world, weapon, target, "victim", victim);
            for (const auto& a : attack) {
                if (victim.empty()) overlap = cylinder_contact(fallback, a);
                for (const auto& v : victim) {
                    overlap = a.min.x <= v.max.x && a.max.x >= v.min.x &&
                              a.min.y <= v.max.y && a.max.y >= v.min.y &&
                              a.min.z <= v.max.z && a.max.z >= v.min.z;
                    if (overlap) break;
                }
                if (overlap) break;
            }
        } else {
            world.note_once("MeleeAttackPawnCollisionCheck: per-bone shapes are not implemented");
            continue;
        }
        const auto shield = vorpal ? vorpal_shield_probe(world, weapon, owner, target, mode,
            multiply(add(victim_bounds.min, victim_bounds.max), .5f), victim_bounds.valid && !attack.empty() &&
            field<Object*>(owner->cls, owner->props, "CollisionComponent"), attack) : ShieldProbe{};
        const auto lane = vorpal_primary_lane(shield.selection.test, overlap ? ShieldTest::Overlap : ShieldTest::Miss);
        if (lane != MeleeLane::Neither) {
            if (!vorpal && (world.get_bool(target, "bInShield") || npc_can_shield(world, target))) {
                trace(world, weapon, ("unresolved other-weapon shield contact at 0x82AF7180 target=" + target->path()).c_str());
                continue;
            }
            if (overlap) trace(world, weapon, ("shape overlap " + owner->path() + " -> " + target->path()).c_str());
            if (!dispatch_pawn_hit(world, weapon, owner, target, npc_attack,
                                   lane == MeleeLane::Shield ? &shield : nullptr))
                world.note_once("MeleeAttackPawnCollisionCheck: damage dispatch failed");
        }
    }
}

}  // namespace

bool weapon_melee_damage(World& world, Object* weapon, Object* owner, Object* target,
                         bool npc_attack, int32_t* damage) {
    const auto active = world.melee_activation(weapon);
    if (npc_attack) {
        const Class* npc = world.linker().find_class("AliceGame.AliceGameKynapsePawn");
        if (target && target->is_a(npc)) {
            if (!active.allow_npc_targets) return false;
            const int32_t override = active.npc_damage >= 0 ? active.npc_damage :
                field<int32_t>(weapon->cls, weapon->props, "DamageForNPCs", 0, -1);
            if (override >= 0) { *damage = override; return true; }
        }
        const auto instant = field<ScriptArray>(weapon->cls, weapon->props, "InstantHitDamage");
        const int32_t mode = world.get_byte(weapon, "CurrentFireMode");
        if (!instant.data || mode >= instant.num) return false;
        *damage = ue_trunc(static_cast<const float*>(instant.data)[mode]);
        return true;
    }
    const Property* damage_field = world.prop_of(weapon, "MeleeDamage");
    if (!damage_field || damage_field->pk != PropKind::Int) return false;
    const int32_t bound = field<int32_t>(weapon->cls, weapon->props, "ComboMaxIndex");
    const int32_t combo = world.get_byte(weapon, "CurrentComboState");
    const bool combo_valid = combo > 0 && combo <= bound && combo <= damage_field->array_dim;
    const int32_t index = combo_valid ? combo - 1 : 0;
    int32_t base = field<int32_t>(weapon->cls, weapon->props, "MeleeDamage", index);
    if (active.override_damage > 0.f) {
        base = ue_trunc(active.override_damage);
    } else if (!weapon->is_a(world.linker().find_class("AliceGame.HobbyHorse"))) {
        const int32_t level = std::max(1, field<int32_t>(weapon->cls, weapon->props, "WeaponLevel"));
        if (const auto* row = weapon_config(world, weapon, "MeleeDamage[" + std::to_string(level - 1) + "]"))
            if (!row->read_int(&base, "DamageVelue[" + std::to_string(index) + "]")) return false;
    }
    auto* game = world.get_object(world.world_info(), "Game");
    if (!game) return false;
    const int difficulty = ue_trunc(world.get_float(game, "GameDifficulty"));
    const Property* multipliers = game->cls->find_prop(names().make("AliceWeaponDamageMultiplier"));
    if (!multipliers || multipliers->pk != PropKind::Float || difficulty < 0 || difficulty >= multipliers->array_dim)
        return false;
    const float multiplier = field<float>(game->cls, game->props, "AliceWeaponDamageMultiplier", difficulty);
    // IncraseDamagePercent is the Hysteria percentage applied by cooked
    // TakeDamage for an owner in Hysteria. It is not a fractional bonus on
    // the ordinary blade strike (its pawn default is 250).
    const float owner_multiplier = weapon->is_a(world.linker().find_class("AliceGame.HobbyHorse"))
        ? field<float>(owner ? owner->cls : nullptr, owner ? owner->props : nullptr, "DamageScaling", 0, 1.f)
        : 1.f;
    *damage = ue_trunc(float(base) * owner_multiplier * multiplier);
    return true;
}

bool weapon_melee_notify(World& world, Object* pawn, Object* notify) {
    if (!notify || !notify->cls ||
        notify->cls->path() != "AliceGame.AliceAnimNotify_ToggleMeleeAttackCollision") return false;
    Object* weapon = notify_weapon(world, pawn, notify);
    if (!weapon || !world.get_bool(weapon, "bMeleeWeaponAbility")) return true;
    const auto queue = queue_of(world, weapon);
    if (!queue.array) return true;
    const bool active = world.get_bool(notify, "Active");
    auto* row = queue.append(active ? Message::Active : Message::Deactive);
    if (active) {
        for (const char* name : {"AttackDamage", "WeaponAttackCollisionMode", "PawnAttackCollisionMode",
                                 "AttackPhysicsAssetConfigID", "KnockBackParamConfigID", "RetriggerTime",
                                 "MaxTriggerCount", "DmgStrength", "FFWaveform",
                                 "bNPCWeaponCanAttackOtherNPC", "DamageForNPCs", "ActivateOnWeaponHit"}) {
            Property* from = world.prop_of(notify, name);
            Property* to = queue.type->find_prop(names().make(name));
            if (!from || !to || from->pk != to->pk || from->elem_size != to->elem_size) continue;
            if (from->pk == PropKind::Bool)
                bool_set(to, row + to->offset, bool_get(from, notify->props + from->offset));
            else
                std::memcpy(row + to->offset, notify->props + from->offset, size_t(from->elem_size));
            note_store(weapon, to, row + to->offset);
        }
    }
    trace(world, weapon, active ? "notify queues type 1" : "notify queues type 2");
    return true;
}

bool melee_prediction_cone(Vec3 wielder, Rot3 wielder_rotation, Vec3 target, float max_distance, Rot3 angle) {
    const Vec3 d{target.x - wielder.x, target.y - wielder.y, target.z - wielder.z};
    const float distance = detmath::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    if (distance < 0.0001f) return true;
    if (distance > max_distance) return false;
    constexpr double kUnits = 32768.0 / 3.14159265358979323846;
    // Convert to UE rotation units before rounding, retaining double precision.
    const double horizontal = detmath::sqrt(double(d.x) * d.x + double(d.y) * d.y);
    const int32_t yaw = int32_t(std::lround(detmath::atan2(double(d.y), double(d.x)) * kUnits));
    const int32_t pitch = int32_t(std::lround(detmath::atan2(double(d.z), horizontal) * kUnits));
    auto normalize = [](int32_t a) { a &= 65535; return a > 32767 ? a - 65536 : a; };
    const int32_t dyaw = normalize(yaw - wielder_rotation.yaw), dpitch = normalize(pitch - wielder_rotation.pitch);
    return std::abs(dyaw) < angle.yaw && std::abs(dpitch) < angle.pitch;
}

bool melee_slomo_admitted(uint8_t condition, bool death_gate, bool area_success, bool death_success,
                          bool has_death_target, bool secondary_death) {
    switch (condition) {
    case 0: return true;
    case 1: return area_success;
    case 2: return death_gate && death_success && has_death_target && !secondary_death;
    default: return false;
    }
}

Object* alice_dummy_notify_weapon(World& world, Object* pawn, Object* notify) {
    auto* dummy_class = world.linker().find_class("AliceGame.AliceDummyWeapon");
    auto* weapon_class = field<Object*>(notify->cls, notify->props, "WeaponClass");
    if (!dummy_class || weapon_class != dummy_class ||
        !pawn->is_a(world.linker().find_class("AliceGame.AlicePawn")) ||
        !field<Object*>(pawn->cls, pawn->props, "Mesh") ||
        !world.get_object(pawn, "InvManager")) return nullptr;
    auto* weapon = world.get_object(pawn, "DummyWeapon");
    return world.is_live(weapon) && weapon->cls == dummy_class ? weapon : nullptr;
}

bool alice_melee_prediction_notify(World& world, Object* owner, Object* notify) {
    if (!notify || !notify->cls) return false;
    const std::string cls = notify->cls->path();
    const bool area = cls == "AliceGame.AliceAnimNotify_TriggerMeleeAttackPrePawnAreaCollision";
    const bool death = cls == "AliceGame.AliceAnimNotify_TriggerMeleeAttackPrePawnDeathCheck";
    const bool slomo = cls == "AliceGame.AliceAnimNotify_TriggerMeleeAttackSlomo";
    if (!area && !death && !slomo) return false;
    Class* pawn_class = world.pawn_class();
    if (!owner || !world.is_live(owner) || !pawn_class || !owner->is_a(pawn_class)) return true;
    if (!world.get_object(owner, "InvManager")) return true;
    const auto* authored_class = field<Object*>(notify->cls, notify->props, "WeaponClass");
    if (slomo && authored_class && authored_class == world.linker().find_class("AliceGame.AliceDummyWeapon")) {
        if (auto* dummy = alice_dummy_notify_weapon(world, owner, notify)) {
            const bool admitted = melee_slomo_admitted(world.get_byte(notify, "SlomoTriggerCondition"),
                world.get_bool(world.world_info(), "bDeathSlomoEnable"),
                world.get_bool(dummy, "bPreCalcAreaCheckSucess"), world.get_bool(dummy, "bPreCalcDeathCheckSucess"),
                world.get_object(dummy, "PreCalcDeathDamageTarget") != nullptr,
                world.get_bool(dummy, "bPreCalcDeathDamageTargetShield"));
            if (admitted) {
                if (world.submit_slomo({world.get_float(notify, "MinScale"), world.get_float(notify, "DecTime"),
                        world.get_float(notify, "FrzTime"), world.get_float(notify, "IncTime"),
                        world.get_byte(notify, "Priority")}))
                    trace(world, dummy, "Hysteria clip submitted slomo");
                if (world.get_bool(notify, "EnableSlomoSound")) world.event(notify, "SetSlomoSoundMode");
            }
        }
        // A missing authored dummy cannot fall back to an unrelated weapon.
        return true;
    }
    if (authored_class) {
        // The authored-class inventory lookup and SetNewWeapon are only for
        // Kynapse pawns. A non-Kynapse Alice keeps her current weapon after
        // the exact DummyWeapon substitution above (W1 combo-notifies spec).
        const auto* kynapse_pawn = world.linker().find_class("AliceGame.AliceGameKynapsePawn");
        if (owner->is_a(kynapse_pawn)) {
            world.note_once("TriggerMeleeAttack*: the Kynapse authored WeaponClass branch is not implemented");
            return true;
        }
    }
    Object* weapon = world.get_object(owner, "Weapon");
    Class* game_weapon = world.linker().find_class("AliceGame.AliceGameWeapon");
    if (!weapon || !game_weapon || !weapon->is_a(game_weapon) || !world.get_bool(weapon, "bMeleeWeaponAbility"))
        return true;
    if (slomo) {
        Object* info = world.world_info();
        const bool admitted = melee_slomo_admitted(world.get_byte(notify, "SlomoTriggerCondition"),
            world.get_bool(info, "bDeathSlomoEnable"), world.get_bool(weapon, "bPreCalcAreaCheckSucess"),
            world.get_bool(weapon, "bPreCalcDeathCheckSucess"), world.get_object(weapon, "PreCalcDeathDamageTarget") != nullptr,
            world.get_bool(weapon, "bPreCalcDeathDamageTargetShield"));
        if (admitted) {
            trace(world, weapon, "slomo admitted (no game-speed controller; not applied)");
            world.note_once("TriggerMeleeAttackSlomo: admitted requests are not applied; the runtime has no "
                            "GameEffectSpeedSlomoController runtime");
            if (world.get_bool(notify, "EnableSlomoSound")) world.event(notify, "SetSlomoSoundMode");
        }
        return true;
    }
    const float distance = world.get_float(notify, "AttackRangeDist");
    const Rot3 angle = world.get_rot(notify, "AttackRangeAngle");
    world.set_float(weapon, "PreCalcDist", distance);
    world.set_rot(weapon, "PreCalcAngle", angle);
    const char* success = area ? "bPreCalcAreaCheckSucess" : "bPreCalcDeathCheckSucess";
    const char* secondary = area ? "bPreCalcDamageTargetShield" : "bPreCalcDeathDamageTargetShield";
    const char* target_field = area ? "PreCalcDamageTarget" : "PreCalcDeathDamageTarget";
    world.set_bool(weapon, success, false);
    world.set_bool(weapon, secondary, false);
    world.set_object(weapon, target_field, nullptr);
    // Candidates: the controller's TargetingActor first, then the pawns
    // within AttackRangeDist + 100 in world order (the retail spatial list
    // order is not specified). The weapon victim predicate is approximated
    // by a live pawn other than the wielder with positive health.
    const Vec3 at = world.get_vec(owner, "Location");
    const Rot3 facing = world.get_rot(owner, "Rotation");
    std::vector<Object*> candidates;
    if (Object* controller = world.get_object(owner, "Controller"))
        if (Object* preferred = world.get_object(controller, "TargetingActor")) candidates.push_back(preferred);
    for (Object* actor : world.actors()) {
        if (!actor || actor == owner || !actor->is_a(pawn_class) ||
            std::find(candidates.begin(), candidates.end(), actor) != candidates.end()) continue;
        const Vec3 p = world.get_vec(actor, "Location");
        const float dx = p.x - at.x, dy = p.y - at.y, dz = p.z - at.z;
        if (dx * dx + dy * dy + dz * dz <= (distance + 100.f) * (distance + 100.f)) candidates.push_back(actor);
    }
    for (Object* candidate : candidates) {
        if (!candidate || candidate == owner || !world.is_live(candidate) || !candidate->is_a(pawn_class) ||
            field<int32_t>(candidate->cls, candidate->props, "Health") <= 0) continue;
        if (death) {
            int32_t damage = 0;
            if (!weapon_melee_damage(world, weapon, owner, candidate, false, &damage)) continue;
            bool lethal = false;
            world.event_parms(candidate, "WillBeKilledByDamage", [&](Function* fn, uint8_t* parms) {
                const float value = float(damage);
                for (Property* p : fn->own_props)
                    if ((p->prop_flags & CPF_Parm) && !(p->prop_flags & CPF_ReturnParm) && p->pk == PropKind::Float)
                        std::memcpy(parms + p->offset, &value, sizeof value);
            }, [&](Function* fn, const uint8_t* parms) {
                if (fn->return_prop && fn->return_prop->pk == PropKind::Bool)
                    lethal = bool_get(fn->return_prop, parms + fn->return_prop->offset);
            });
            if (!lethal) continue;
        }
        if (!melee_prediction_cone(at, facing, world.get_vec(candidate, "Location"), distance, angle)) continue;
        world.set_bool(weapon, success, true);
        world.set_object(weapon, target_field, candidate);
        trace(world, weapon, (std::string(area ? "area" : "death") + " prediction " + candidate->path()).c_str());
        break;
    }
    return true;
}

bool alice_combo_notify(World& world, Object* owner, Object* notify) {
    if (!notify || !notify->cls) return false;
    const std::string cls = notify->cls->path();
    const char* event = cls == "AliceGame.AliceAnimNotify_ComboInputAcceptStart" ? "ComboInputAcceptStart"
                      : cls == "AliceGame.AliceAnimNotify_ComboInputAcceptFinish" ? "ComboInputAcceptFinish"
                      : cls == "AliceGame.AliceAnimNotify_ComboBlendingStart" ? "NotifyComboBlendingStart"
                      : nullptr;
    if (!event) return false;
    // Node -> mesh -> Owner -> pawn; a missing link returns.
    Class* pawn_class = world.pawn_class();
    if (!owner || !world.is_live(owner) || !pawn_class || !owner->is_a(pawn_class)) return true;
    Object* receiver = nullptr;
    if (world.get_bool(notify, "bAffectDodge")) {
        Object* controller = world.get_object(owner, "Controller");
        Class* alice = world.linker().find_class("AliceGame.AlicePlayerController");
        if (controller && alice && controller->is_a(alice)) receiver = controller;
    } else {
        receiver = world.get_object(owner, "Weapon");
    }
    // The dispatch helper returns when the receiver has no such function.
    if (receiver && world.is_live(receiver)) world.event(receiver, event);
    return true;
}

bool alice_allow_facing_notify(World& world, Object* owner, Object* notify) {
    if (!notify || !notify->cls || notify->cls->path() != "AliceGame.AliceAnimNotify_AllowFacingTarget") return false;
    Class* alice = world.linker().find_class("AliceGame.AlicePawn");
    if (owner && alice && owner->is_a(alice) && world.is_live(owner))
        world.set_bool(owner, "bAllowFacingTargetInSpeicalMove", world.get_bool(notify, "bAllowFacingTargetInSpecialMove"));
    return true;
}

void npc_projectile_prepare_knockback(World& world, Object* projectile, Object* target, Vec3 position) {
    auto* weapon = world.get_object(projectile,"WeaponOwner");
    if (!world.is_live(weapon)) return;
    const auto index = field<int32_t>(projectile->cls,projectile->props,"KnockBackID",0,-1);
    if (index >= 0)
        project_body_knockback(world,weapon,target,position,world.get_vec(target,"Location"),index,
                               world.get_byte(projectile,"DamageStrength"));
}

bool clone_radius_body_admitted(bool npc, bool clone, bool allow_clone, bool common_admission,
                                bool body_hit, bool shield_hit) {
    return (npc || (clone && allow_clone)) && common_admission && body_hit && !shield_hit;
}

int32_t clone_radius_damage(float damage, float bonus, bool alice, bool decrease_hp_when_hit_alice) {
    return alice && !decrease_hp_when_hit_alice ? 0 : ue_trunc(damage * (1.f + bonus));
}

void weapon_trigger_clone_radius(World& world, Object* weapon) {
    auto* clone = world.get_object(weapon, "Instigator");
    if (!world.is_live(weapon) || !world.is_live(clone) ||
        !clone->is_a(world.linker().find_class("AliceGame.AliceClonePawn"))) return;
    auto* info = world.get_object(weapon, "RadiusAttackActorList");
    if (!info || info->outer != weapon) {
        auto* cls = world.linker().find_class("AliceGame.AttackActorInfo");
        if (!cls) return;
        info = world.new_subobject(cls, weapon, info);
        world.set_object(weapon, "RadiusAttackActorList", info);
    }
    const auto set_int = [&](const char* name, int32_t value) {
        const auto* p = world.prop_of(weapon, name);
        if (p && p->pk == PropKind::Int) put_int(weapon->props + p->offset, value);
    };
    world.set_float(weapon, "RadiusDamageLeftTime", .1f);
    world.set_float(weapon, "RadiusDamageValue", world.get_float(clone, "ExplosionDamage"));
    world.set_float(weapon, "RadiusDamageLength", world.get_float(clone, "ExplosionRadiusDamage"));
    world.set_name(weapon, "RadiusAttackSocket", world.get_name(clone, "ExplosionSocket"));
    world.set_byte(weapon, "CurrentDamageStrength", uint8_t(field<int32_t>(clone->cls, clone->props, "ExplosionDmgStrength")));
    set_int("CurrentKnockBackParamID", field<int32_t>(clone->cls, clone->props, "ExplosionKnockBackID"));
    set_int("RadiusDamageMaxTriggerCount", 1);
    world.set_bool(weapon, "bRadiusAttackCollisionTestActive", true);
    world.event_parms(info, "Reset", {}, {}, true);
    inspect_radius_pawns(world, weapon, true);
    if (!world.is_live(weapon)) return;
    world.event_parms(info, "Reset", {}, {}, true);
    world.set_bool(weapon, "bRadiusAttackCollisionTestActive", false);
}

void weapon_begin_radius(World& world, Object* weapon) {
    if (!world.is_live(weapon)) return;
    auto* owner = world.get_object(weapon, "Instigator");
    Object* info = world.get_object(weapon,"RadiusAttackActorList");
    if (!info || info->outer != weapon) {
        auto* cls = world.linker().find_class("AliceGame.AttackActorInfo");
        if (!cls) return;
        info = world.new_subobject(cls,weapon,info);
        world.set_object(weapon,"RadiusAttackActorList",info);
    }
    world.event_parms(info,"Reset",{},{},true);
    if (!world.is_live(weapon) || (owner && !world.is_live(owner))) return;
    const auto ray = radius_surface_ray(world.get_vec(weapon,"RadiusAttackLocation"));
    const auto hits = radius_world_ray(world,weapon,ray);
    const char* lane = weapon->is_a(world.linker().find_class("AliceGame.AliceDummyWeapon"))
        ? "Alice dummy weapon" : "NPC weapon";
    trace(world,weapon,(std::string(lane)+" initial radius ray flags=0x2886 start="+trace_point(ray.start)+
                         " end="+trace_point(ray.end)+" hits="+std::to_string(hits.size())).c_str());
    for (const auto& hit : hits) {
        if (!world.is_live(hit.actor)) continue;
        auto* material = radius_surface_material(world,hit.component);
        if (!radius_surface_effect_admitted(hit.actor != nullptr, material != nullptr)) continue;
        // The weapon slot's inherited hit callback precedes the surface event.
        world.event_parms(weapon,"HitWall",[&](Function* fn,uint8_t* parms) {
            write_field(fn,parms,"HitNormal",hit.normal);
            write_field(fn,parms,"Wall",hit.actor);
            write_field(fn,parms,"WallComp",hit.component);
        });
        if (!world.is_live(weapon) || (owner && !world.is_live(owner))) return;
        if (world.is_live(hit.actor)) radius_material_fx(world,weapon,hit,material);
        if (!world.is_live(weapon) || (owner && !world.is_live(owner))) return;
    }
}

void weapon_melee_tick(World& world, Object* weapon, float dt) {
    const auto queue = queue_of(world, weapon);
    if (!queue.array) return;
    const bool npc_weapon = queue.array->num > 0 && weapon->is_a(world.linker().find_class("AliceGame.WeaponForNPC"));
    world.set_bool(weapon, "bNeedMeleeAttackCollisionCheckThisFrame", false);
    const auto msg_offset = queue.type->find_prop(names().make("MeleeAttackMsg"))->offset;
    for (int32_t i = 0; i < queue.array->num; ++i) {
        const uint8_t* row = queue.item(i);
        switch (Message(row[msg_offset])) {
        case Message::Active: {
            world.set_bool(weapon, "bMeleeAttackCollisionTestActive", true);
            world.set_bool(weapon, "bNeedMeleeAttackCollisionCheckThisFrame", true);
            copy_field(*queue.type, row, "WeaponAttackCollisionMode", *weapon, "SelfCollisionMode");
            copy_field(*queue.type, row, "PawnAttackCollisionMode", *weapon, "AttackCollisionMode");
            copy_field(*queue.type, row, "AttackPhysicsAssetConfigID", *weapon, "CurrentCollisionPhysicsAssetID");
            copy_field(*queue.type, row, "MaxTriggerCount", *weapon, "MeleeAttackMaxTriggerCount");
            copy_field(*queue.type, row, "RetriggerTime", *weapon, "MeleeAttackRetriggerTime");
            copy_field(*queue.type, row, "KnockBackParamConfigID", *weapon, "CurrentKnockBackParamID");
            copy_field(*queue.type, row, "DmgStrength", *weapon, "CurrentDamageStrength");
            clear_primary_tracker(world, weapon);
            const float authored_damage = field<float>(queue.type, row, "AttackDamage");
            const auto* npc_targets = queue.type->find_prop(names().make("bNPCWeaponCanAttackOtherNPC"));
            world.set_melee_activation(weapon, {authored_damage,
                npc_weapon && npc_targets && bool_get(npc_targets, row + npc_targets->offset),
                field<int32_t>(queue.type, row, "DamageForNPCs", 0, -1)});
            const auto damage = field<ScriptArray>(weapon->cls, weapon->props, "InstantHitDamage");
            if (npc_weapon) {
                world.set_byte(weapon, "CurrentFireMode", 1);
                // The typed NPC start lane writes slot 1 even when the
                // notify inherits zero (e.g. Ice Snark freezing breath).
                if (damage.data && damage.num > 1)
                    static_cast<float*>(damage.data)[1] = authored_damage;
            }
            trace(world, weapon, "tick consumes type 1");
            break;
        }
        case Message::Deactive: {
            world.set_bool(weapon, "bMeleeAttackCollisionTestActive", false);
            if (npc_weapon) {
                auto activation = world.melee_activation(weapon);
                activation.allow_npc_targets = false;
                world.set_melee_activation(weapon, activation);
            }
            clear_primary_tracker(world, weapon);
            trace(world, weapon, "tick consumes type 2");
            break;
        }
        case Message::KeyPose:
            // The retail base weapon tick has no consumer for this record.
            trace(world, weapon, "tick discards type 3");
            break;
        }
    }
    queue.array->num = 0;
    if (Object* tracker = world.get_object(weapon, "MeleeAttackActorList"); tracker && tracker->outer == weapon)
        advance_tracker(tracker, dt);
    auto* radius_tracker = world.get_object(weapon,"RadiusAttackActorList");
    if (radius_tracker && radius_tracker->outer == weapon) advance_tracker(radius_tracker,dt);
    if (world.get_bool(weapon, "bMeleeAttackCollisionTestActive") ||
        world.get_bool(weapon, "bNeedMeleeAttackCollisionCheckThisFrame")) {
        inspect_pawn_contacts(world, weapon);
        auto* instigator = world.get_object(weapon, "Instigator");
        const float range = world.get_float(weapon, "WeaponMeleeRange");
        if (range > 0.f && world.get_bool(weapon, "bMeleeWeaponAbility") &&
            instigator && world.is_live(instigator) && instigator->is_a(world.pawn_class()))
            inspect_breakable_contacts(world, weapon, instigator, range);
    }
    const float radius_left = world.get_float(weapon,"RadiusDamageLeftTime");
    const bool npc_radius = radius_left > .0001f &&
        weapon->is_a(world.linker().find_class("AliceGame.WeaponForNPC"));
    const bool dummy_radius = radius_left > .0001f &&
        weapon->is_a(world.linker().find_class("AliceGame.AliceDummyWeapon"));
    if (npc_radius || dummy_radius) {
        const auto tick = weapon_radius_tick_plan(radius_left,dt);
        if (tick.query && npc_radius) inspect_radius_pawns(world,weapon);
        // Keep the shared timer/tracker lifecycle. The established NPC
        // receiver lane is not evidence for AliceDummyWeapon's hit packet.
        if (tick.query && dummy_radius)
            world.note_once("AliceDummyWeapon: player radius hit admission and damage are not qualified");
        if (world.is_live(weapon)) {
            world.set_float(weapon,"RadiusDamageLeftTime",tick.left);
            if (tick.reset) world.event_parms(world.get_object(weapon,"RadiusAttackActorList"),"Reset",{},{},true);
        }
    }
}

// Retail body 0x82AE2BF0. The entry script timer and the clip notifies
// independently reach the shared weapon arm continuation.
void trigger_enter_hysteria_radius(Vm& vm, Frame& frame, Object* pawn, uint8_t*) {
    vm.finish(frame);
    if (!vm.world || !pawn) return;
    auto& world = *vm.world;
    auto* weapon = world.get_object(pawn, "DummyWeapon");
    if (!world.is_live(weapon)) return;
    world.set_bool(pawn, "ActivateRumbleOnWeaponHit", false);
    world.set_bool(weapon, "bRadiusAttackCollisionTestActive", true);
    world.set_name(weapon, "RadiusAttackSocket", names().make("RadiusDamage"));
    world.set_float(weapon, "RadiusDamageLeftTime", 0.5f);
    world.set_float(weapon, "RadiusDamageLength", 700.f);
    world.set_float(weapon, "RadiusDamageValue", 0.f);
    write_field(weapon->cls, weapon->props, "CurrentKnockBackParamID", int32_t(6));
    world.set_byte(weapon, "CurrentDamageStrength", 3);
    world.set_float(weapon, "RadiusDamageRetriggerTime", 0.1f);
    write_field(weapon->cls, weapon->props, "RadiusDamageMaxTriggerCount", int32_t(5));
    world.event(weapon, "TriggerRadiusDamageLight");
    trace(world, weapon, "Hysteria native dispatched radius light");
    weapon_begin_radius(world, weapon);
    if (world.submit_slomo({0.2f, 0.2f, 1.5f, 0.2f, 0}))
        trace(world, weapon, "Hysteria native submitted slomo");
}

void register_weapon_melee_natives(Vm& vm) {
    (void)vm.register_native("AliceGame.AlicePawn.TriggerEnterHysteriaRadiusDamage", trigger_enter_hysteria_radius);
    (void)vm.register_native("AliceGame.AliceGameWeaponBase.SendActiveMeleeAttackMessage", active_message);
    (void)vm.register_native("AliceGame.AliceGameWeaponBase.SendDeactiveMeleeAttackMessage", deactivate_message);
    (void)vm.register_native("AliceGame.AliceGameWeaponBase.SendKeyPoseMeleeAttackCollisionMessage", key_pose_message);
}

}  // namespace amr
