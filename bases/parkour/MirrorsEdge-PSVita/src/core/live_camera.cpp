// Native glue for the cooked Alice camera.
#include "live_camera.h"
#include "kismet.h"
#include "matinee.h"
#include "player.h"
#include "props.h"
#include "movement.h"
#include "package.h"
#include "actor_collision.h"
#include "ue_math.h"
#include <algorithm>
#include "world.h"
#include "linker.h"
#include <cstdlib>
#include <cstring>
#include <map>
#include <utility>
#include <vector>
namespace amr {

Object* LiveCameraTarget::select(const World& world, Object* current, Object* controller_view,
                                 Object* pawn, Object* camera, bool handoff) {
    const bool owned = directed_ && current == directed_;
    // A handoff may keep the last cut through a queued teleport. It must
    // never acquire a camera or override an explicit replacement target.
    if (world.is_live(camera) && (!handoff || (owned && camera == directed_))) {
        if (!owned) previous_ = current;
        directed_ = camera;
        return camera;
    }

    // SwitchLand can replace the pawn between the first pad sample and the
    // camera tick. Check the old target again, including on an ordinary tick
    // with no Director. GetViewTarget may have copied our cut to the owner.
    Object* target = owned || !world.is_live(current) ? previous_ : current;
    if (!world.is_live(target) && controller_view != directed_) target = controller_view;
    if (!world.is_live(target)) target = pawn;
    previous_ = directed_ = nullptr;
    return world.is_live(target) ? target : nullptr;
}

void LiveCameraTarget::clear_references(const ObjectSet& removed) {
    if (removed.count(previous_)) previous_ = nullptr;
    if (removed.count(directed_)) directed_ = nullptr;
}

namespace {
// SUB_82AAF830 exposes the trace outputs; the cooked PreventCameraPenetration
// owns the closest threshold, +3 normal offset and Alice hide/translucency rule.
void penetration_check(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    uint8_t loc_temp[16]{}, norm_temp[16]{}, info_temp[256]{};
    Property *lp = nullptr, *np = nullptr, *ip = nullptr;
    uint8_t* loc = vm.get_ref(f, loc_temp, &lp);
    uint8_t* norm = vm.get_ref(f, norm_temp, &np);
    Vec3 camera{}, target{}, extent{};
    vm.get_struct(f, &camera, sizeof camera);
    vm.get_struct(f, &target, sizeof target);
    const bool actors = vm.get_bool(f);
    vm.get_struct(f, &extent, sizeof extent);
    vm.get_int(f); // ExtraTraceFlags: world + actors; no complex materials.
    uint8_t* info = vm.get_ref(f, info_temp, &ip);
    vm.get_float(f);
    vm.get_float(f);
    vm.get_float(f); // force-translucency blend
    vm.finish(f);
    SweepHit hit;
    CollisionWorld* cw = collision_world();
    // On the W1 route a hollow tree's convex movement hull covers the
    // interior of the passage. Keep the script's desired boom and box size,
    // but test them against the render-facing mesh instead of that hull.
    const auto* wi = vm.world ? vm.world->world_info() : nullptr;
    const bool w1 = wi && wi->package && wi->package->name() == "Chapter1_W1_P";
    LineTraceQuery sight;
    sight.complex = w1;
    bool found = cw && cw->line_trace(target, camera, extent, &hit, nullptr, -2.f, false,
                                      SweepContact::Any, w1 ? &sight : nullptr);
    if (actors) {
        Object* pc = vm.world->get_object(self, "PCOwner");
        Object* pawn = vm.world->get_object(pc, "Pawn");
        CollisionHit other;
        // The large W1 Touch cylinders overlap the eye even in open space.
        // They receive gameplay contacts, but bBlockActors is false.
        if (actor_trace(*vm.world, pawn, target, camera, extent, w1, &other) &&
            (!found || other.time < hit.time)) { hit = other; found = true; }
    }
    Vec3 position = found ? hit.location : camera;
    Vec3 normal = found ? hit.normal : Vec3{};
    if (loc) std::memcpy(loc, &position, sizeof position);
    if (norm) std::memcpy(norm, &normal, sizeof normal);
    if (info && ip && ip->ref) {
        std::memset(info, 0, ip->size());
        Struct* type = static_cast<Struct*>(ip->ref);
        if (found) {
            if (auto* p = type->find_prop(names().make("Actor")))
                std::memcpy(info + p->offset, &hit.actor, sizeof hit.actor);
            if (auto* p = type->find_prop(names().make("Component")))
                std::memcpy(info + p->offset, &hit.component, sizeof hit.component);
        }
    }
    Object* actor = found ? hit.actor : nullptr;
    if (out) std::memcpy(out, &actor, sizeof actor);
    vm.world->note_once("live camera: penetration uses the shared world/actor primitives; complex materials and obstruction translucency fades are not simulated");
}
struct Preset {
    std::vector<uint8_t> bytes;
    const uint8_t* identity = nullptr;
    Object* owner = nullptr;
    const Struct* type = nullptr;  // set when bytes hold a copied record
};
struct Presets {
    Preset ability, previous_ability, preset;
    LiveCameraTarget view;
};
std::map<World*, std::map<Object*, Presets>> world_presets;
void put_bool(uint8_t* out, bool yes) {
    const uint32_t value = yes;
    if (out) std::memcpy(out, &value, sizeof value);
}
void preset_operation(Vm& vm, Frame& f, Object* self, uint8_t* out, Preset Presets::*slot, int op) {
    auto& presets = world_presets[vm.world];
    if (op == 3) {
        vm.finish(f);
        auto it = presets.find(self);
        if (it != presets.end()) (it->second.*slot) = {};
        return;
    }
    uint8_t temp[2048]{}; Property* prop = nullptr;
    uint8_t* value = vm.get_ref(f, temp, &prop);
    vm.finish(f);
    const auto* record_type = static_cast<Struct*>(
        vm.linker().find("AliceGame.AlicePawn.AliceCameraProperties", "ScriptStruct"));
    if (!record_type || !value || (prop && prop_struct_type(prop) != record_type)) {
        put_bool(out, false);
        return;
    }
    const size_t size = size_t(record_type->props_size);
    if (op == 0) { // Set: ACP is an input reference, never an output to clear.
        Preset& state = presets[self].*slot;
        state.bytes.clear();
        // A cooked out parameter can alias a persistent pawn record. A native
        // parameter buffer or script local can be reused by an unrelated call.
        const auto is_live_property = [&](const Object* owner) {
            return owner && owner->props && uintptr_t(value) >= uintptr_t(owner->props) &&
                uintptr_t(value) - uintptr_t(owner->props) + size <= size_t(owner->cls->props_size);
        };
        state.owner = nullptr;
        if (!f.parm_buffer && value != temp) {
            if (is_live_property(self)) state.owner = self;
            else if (is_live_property(vm.prop_object)) state.owner = vm.prop_object;
        }
        state.identity = state.owner ? value : nullptr;
        if (slot == &Presets::preset && !state.identity) state.bytes.assign(value, value + size);
        state.type = state.bytes.empty() ? nullptr : record_type;
        return;
    }
    auto it = presets.find(self);
    if (it == presets.end()) { put_bool(out, false); return; }
    const Preset& state = it->second.*slot;
    const uint8_t* current_record = state.identity ? state.identity : state.bytes.data();
    const bool present = state.identity || state.bytes.size() == size;
    if (op == 1) { // Get: copy only when a current preset exists.
        const bool have = present;
        if (have && value != current_record) std::memmove(value, current_record, size);
        put_bool(out, have);
    } else { // Is: cooked CameraID distinguishes the named ability presets.
        Property* id = record_type->find_prop(names().make("CameraID"));
        bool same = state.identity == value && value != temp;
        if (!same && present && id) {
            int32_t incoming = -1, current = -1;
            std::memcpy(&incoming, value + id->offset, sizeof incoming);
            std::memcpy(&current, current_record + id->offset, sizeof current);
            same = incoming >= 0 && incoming == current;
        }
        put_bool(out, same);
    }
}
void set_ability(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    preset_operation(vm, f, self, out, &Presets::ability, 0);
}
void get_ability(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    preset_operation(vm, f, self, out, &Presets::ability, 1);
}
void is_ability(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    preset_operation(vm, f, self, out, &Presets::ability, 2);
}
void clear_ability(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    preset_operation(vm, f, self, out, &Presets::ability, 3);
}
void save_previous_ability(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    auto& state = world_presets[vm.world][self];
    state.previous_ability = state.ability;
}
void get_previous_ability(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    preset_operation(vm, f, self, out, &Presets::previous_ability, 1);
}
void is_previous_ability(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    preset_operation(vm, f, self, out, &Presets::previous_ability, 2);
}
void restore_previous_ability(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    auto& presets = world_presets[vm.world];
    const auto state = presets.find(self);
    if (state != presets.end())
        state->second.ability = std::exchange(state->second.previous_ability, {});
}
void set_preset(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    preset_operation(vm, f, self, out, &Presets::preset, 0);
}
void get_preset(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    preset_operation(vm, f, self, out, &Presets::preset, 1);
}
void clear_preset(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    preset_operation(vm, f, self, out, &Presets::preset, 3);
    Property* active = vm.world ? vm.world->prop_of(self, "ActiveCameraPresets") : nullptr;
    if (active && self->props)
        array_free(*reinterpret_cast<ScriptArray*>(self->props + active->offset));
}

struct CameraMatrix { float m[4][4]; };

template<class T>
T read_field(const Struct* type, const uint8_t* storage, const char* field) {
    T value{};
    const Property* p = type ? type->find_prop(names().make(field)) : nullptr;
    if (p && storage && p->elem_size == sizeof value)
        std::memcpy(&value, storage + p->offset, sizeof value);
    return value;
}

void calc_view_matrix(Vm& vm, Frame& f, Object*, uint8_t* out) {
    Rot3 rotation{};
    Vec3 origin{};
    // Cooked parameters are Rotation followed by Location.
    vm.get_struct(f, &rotation, sizeof rotation);
    vm.get_struct(f, &origin, sizeof origin);
    vm.finish(f);
    CameraMatrix matrix{};
    const auto& math = UeMath::get();
    // Keep the 16-bit phase before adding the quarter turn for cosine.
    const auto phase = [](int32_t angle) { return int32_t(uint32_t(angle) & 0xffffu); };
    const float sy = math.sin_u(phase(rotation.yaw)), cy = math.cos_u(phase(rotation.yaw));
    const float sp = math.sin_u(phase(rotation.pitch)), cp = math.cos_u(phase(rotation.pitch));
    const float sr = math.sin_u(phase(rotation.roll)), cr = math.cos_u(phase(rotation.roll));
    // Apply inverse yaw and pitch, then inverse roll. Store the columns in Y,Z,X order.
    const float yaw_pitch[3][3] = {{cy * cp, -sy, -cy * sp},
                                  {sy * cp, cy, -sy * sp}, {sp, 0.f, cp}};
    for (int row = 0; row < 3; ++row) {
        const auto& axis = yaw_pitch[row];
        matrix.m[row][0] = axis[1] * cr - axis[2] * sr;
        matrix.m[row][1] = axis[1] * sr + axis[2] * cr;
        matrix.m[row][2] = axis[0];
    }
    for (int col = 0; col < 3; ++col)
        matrix.m[3][col] = -(matrix.m[0][col] * origin.x + matrix.m[1][col] * origin.y +
                             matrix.m[2][col] * origin.z);
    matrix.m[3][3] = 1.f;
    if (out) std::memcpy(out, &matrix, sizeof matrix);
}

void get_perspective_matrix(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.finish(f);
    const auto value = read_field<CameraMatrix>(self->cls, self->props, "PerspectiveMatrix");
    if (out) std::memcpy(out, &value, sizeof value);
}

void project_with_matrix(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    CameraMatrix scratch{};
    const auto* matrix = vm.get_ref(f, reinterpret_cast<uint8_t*>(&scratch));
    Vec3 location{};
    vm.get_struct(f, &location, sizeof location);
    vm.finish(f);
    CameraMatrix projection;
    std::memcpy(&projection, matrix, sizeof projection);
    float clip[4];
    for (int i = 0; i < 4; ++i)
        clip[i] = location.x * projection.m[0][i] + location.y * projection.m[1][i] +
                  location.z * projection.m[2][i] + projection.m[3][i];
    const float reciprocal = 1.f / clip[3];
    clip[0] = ((clip[0] * vm.world->get_float(self, "ClipX")) * reciprocal) * .5f;
    clip[1] = ((clip[1] * vm.world->get_float(self, "ClipY")) * reciprocal) * .5f;
    clip[2] *= reciprocal;
    if (out) std::memcpy(out, clip, sizeof clip);
}

void camera_track_elapsed(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    const float delta = vm.get_float(f);
    vm.finish(f);
    const Property* track = vm.world->prop_of(self, "CameraTrackInst");
    const Struct* type = track ? prop_struct_type(track) : nullptr;
    Property* elapsed = type ? type->find_prop(names().make("ElapsedTime")) : nullptr;
    if (!elapsed || !self->props) vm.fail(&f, "camera track clock field is unavailable");
    uint8_t* value = self->props + track->offset + elapsed->offset;
    float time = 0.f;
    std::memcpy(&time, value, sizeof time);
    time += delta;
    std::memcpy(value, &time, sizeof time);
    if (out) put_float(out, time);
}

void camera_track_position(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    const float elapsed = vm.get_float(f);
    Vec3 position_scratch{};
    Rot3 rotation_scratch{};
    uint8_t* position = vm.get_ref(f, reinterpret_cast<uint8_t*>(&position_scratch));
    uint8_t* rotation = vm.get_ref(f, reinterpret_cast<uint8_t*>(&rotation_scratch));
    vm.finish(f);
    const Property* track = vm.world->prop_of(self, "CameraTrackInst");
    const Struct* type = track ? prop_struct_type(track) : nullptr;
    const Property* keys = type ? type->find_prop(names().make("KeyArray")) : nullptr;
    const Property* inner = keys ? prop_inner(keys) : nullptr;
    const Struct* key_type = inner ? prop_struct_type(inner) : nullptr;
    const auto array = track && self->props ? read_field<ScriptArray>(type, self->props + track->offset, "KeyArray") : ScriptArray{};
    if (!array.data || array.num <= 0 || !key_type) { put_bool(out, false); return; }
    const auto* row = static_cast<const uint8_t*>(array.data);
    float fraction = 0.f;
    for (int i = array.num - 1; i >= 0; --i) {
        const auto* candidate = row + size_t(i) * prop_element_stride(inner);
        const float start = read_field<float>(key_type, candidate, "ElapsedTime");
        if (!(start <= elapsed)) continue;
        row = candidate;
        const float duration = read_field<float>(key_type, row, "KeyTime");
        fraction = duration > 0.f ? std::clamp((elapsed - start) / duration, 0.f, 1.f) : 1.f;
        break;
    }
    const auto p0 = read_field<Vec3>(key_type, row, "PrevPos");
    const auto p1 = read_field<Vec3>(key_type, row, "CurrentPos");
    const auto r0 = read_field<Rot3>(key_type, row, "PrevRot");
    const auto r1 = read_field<Rot3>(key_type, row, "CurrentRot");
    auto axis = [fraction](int32_t from, int32_t to) {
        int32_t delta = int32_t((uint32_t(to) - uint32_t(from)) & 0xffff);
        if (delta > 32767) delta -= 65536;
        return int32_t(uint32_t(from) + uint32_t(ue_trunc(float(delta) * fraction)));
    };
    const Vec3 point{p0.x + (p1.x-p0.x)*fraction, p0.y + (p1.y-p0.y)*fraction, p0.z + (p1.z-p0.z)*fraction};
    const Rot3 facing{axis(r0.pitch,r1.pitch), axis(r0.yaw,r1.yaw), axis(r0.roll,r1.roll)};
    std::memcpy(position, &point, sizeof point);
    std::memcpy(rotation, &facing, sizeof facing);
    put_bool(out, true);
}

void crosshair_line_check(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Vec3 start{}, end{};
    vm.get_struct(f, &start, sizeof start);
    vm.get_struct(f, &end, sizeof end);
    vm.finish(f);
    World& world = *vm.world;
    Object* pawn = world.get_object(self, "MyAlicePawn");
    if (pawn) {
        const Vec3 p = world.get_vec(pawn, "Location");
        const Vec3 d{end.x - start.x, end.y - start.y, end.z - start.z};
        const float reciprocal = 1.f / (d.x * d.x + d.y * d.y + d.z * d.z);
        const float along = (p.x - start.x) * d.x + (p.y - start.y) * d.y + (p.z - start.z) * d.z;
        const float t = std::clamp(along * reciprocal, 0.f, 1.f);
        start = {start.x + d.x * t, start.y + d.y * t, start.z + d.z * t};
    }
    const Class* obstruction = vm.linker().find_class("Engine.InterpActor");
    const Class* categories[] = {vm.linker().find_class("AliceGame.AliceGameKynapsePawn"),
        vm.linker().find_class("AliceGame.GameBreakableActor"), vm.linker().find_class("AliceGame.NoseActorBase"),
        vm.linker().find_class("AliceGame.AimSwitchActorBase")};
    const auto decides_result = [&](const Object* actor) {
        return actor && (actor->is_a(obstruction) ||
            std::any_of(std::begin(categories), std::end(categories),
                        [&](const auto* cls) { return actor->is_a(cls); }));
    };
    LineTraceQuery query;
    query.context = &decides_result;
    query.accept = [](const void* context, Object* actor, Object*, CollisionSource) {
        return (*static_cast<const decltype(decides_result)*>(context))(actor);
    };
    const auto hits = actor_trace_hits(world, self, start, end, {}, false);
    const auto first = std::find_if(hits.begin(), hits.end(),
                                    [&](const auto& hit) { return decides_result(hit.actor); });
    CollisionHit selected = first == hits.end() ? CollisionHit{} : *first;
    // Any earlier actor of another class is skipped by the retail hit walker.
    if (auto* collision = collision_world()) {
        SweepHit hit;
        if (collision->line_trace(start, end, {}, &hit, nullptr, -2.f, false, SweepContact::Any, &query) &&
            (!selected.hit || hit.time <= selected.time)) selected = hit;
    }
    if (selected.actor && selected.actor->is_a(obstruction)) selected = {};
    world.set_object(self, "AimingReticuleTarget", selected.actor);
    world.set_vec(self, "AimingReticuleLocation", selected.location);
    world.set_vec(self, "CrossHairLocation", end);
}

void adjust_fov(Vm& vm, Frame& f, Object*, uint8_t* out) {
    const float fov = vm.get_float(f); vm.get_object(f); vm.finish(f);
    // SUB_829DF178 -> SUB_829DFB68: adjustment is for split viewports.
    // This runtime has one local player and one full surface.
    if (out) std::memcpy(out, &fov, 4);
}
void cache_target_base(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* base = vm.get_object(f); vm.finish(f);
    vm.world->set_object(self, "LastTargetBase", base);
    vm.world->note_once("live camera: target base identity is cached; moving-base camera transforms are not simulated");
}
void player_update_camera(Vm& vm, Frame& f, Object*, uint8_t*) {
    Object* pawn = vm.get_object(f);
    vm.get_object(f);
    vm.get_float(f);
    uint8_t temp[512]{};
    Property* vt = nullptr;
    vm.get_ref(f, temp, &vt);
    vm.finish(f);
    // This cooked UpdateCamera invokes the native even after CalcCamera has
    // produced the pawn view. Preserve that view for the bounded Alice path;
    // never pretend to supply the generic native camera for another target.
    Class* alice = vm.linker().find_class("AliceGame.AlicePawn");
    if (!pawn || !alice || !pawn->is_a(alice) || !vt)
        vm.fail(&f, "generic third-person camera solver is not implemented");
    vm.world->note_once("live camera: preserve AlicePawn.CalcCamera POV; the generic GameThirdPersonCamera native solver is not simulated");
}
void apply_modifiers(Vm& vm, Frame& f, Object*, uint8_t*) {
    vm.get_float(f);
    uint8_t temp[128]{}; vm.get_ref(f, temp);
    vm.finish(f);
    vm.world->note_once("live camera: native post-process/shake modifiers are not simulated; pawn CalcCamera and scripted rotation/penetration remain active");
}
void check_view_target(Vm& vm, Frame& f, Object* self, uint8_t*) {
    uint8_t temp[512]{};
    Property* prop = nullptr;
    uint8_t* vt = vm.get_ref(f, temp, &prop);
    vm.finish(f);
    if (!prop || !prop->ref) return;
    Property* target = static_cast<Struct*>(prop->ref)->find_prop(names().make("Target"));
    if (!target) return;
    Object* actor = nullptr;
    std::memcpy(&actor, vt + target->offset, sizeof actor);
    World& world = *vm.world;
    auto* player = world.local_player();
    auto* view = world.prop_of(self, "ViewTarget");
    // CheckViewTarget also accepts a pending blend or a script-local copy.
    // Only the local player's actual ViewTarget belongs to the Director.
    if (player && player->player_camera() == self && view && vt == self->props + view->offset) {
        Object* camera = nullptr;
        Vec3 location;
        auto* matinee = world.kismet() ? world.kismet()->matinee() : nullptr;
        auto mode = matinee ? matinee->director_view(location, &camera) : Matinee::DirectorView::None;
        auto* owner = world.get_object(self, "PCOwner");
        auto& state = world_presets[&world][self].view;
        auto* selected = state.select(world, actor, world.get_object(owner, "ViewTarget"),
                                      world.get_object(owner, "Pawn"), camera,
                                      mode == Matinee::DirectorView::Handoff);
        if (selected && selected != actor) {
            actor = selected;
            std::memcpy(vt + target->offset, &actor, sizeof actor);
        }
    }
    if (!vm.world->is_live(actor)) vm.fail(&f, "live camera has no valid view target");
}
}
void clear_camera_preset_references(World& world, const ObjectSet& removed) {
    auto saved = world_presets.find(&world);
    if (saved == world_presets.end()) return;
    auto& presets = saved->second;
    for (auto it = presets.begin(); it != presets.end();) {
        if (removed.count(it->first)) {
            it = presets.erase(it);
            continue;
        }
        it->second.view.clear_references(removed);
        for (auto* preset : {&it->second.ability, &it->second.previous_ability, &it->second.preset}) {
            if (removed.count(preset->owner)) *preset = {};
            // A copied record can name objects of the unloading level.
            else if (preset->type && !preset->bytes.empty())
                struct_clear_references(preset->type, preset->bytes.data(), removed);
        }
        ++it;
    }
}
void release_world_camera_presets(World& world) { world_presets.erase(&world); }

void register_previous_ability_camera_natives(Vm& vm) {
    vm.register_native("AliceGame.AlicePawn.SavePreviousAbilityCamera", save_previous_ability);
    vm.register_native("AliceGame.AlicePawn.GetPreviousAbilityCamera", get_previous_ability);
    vm.register_native("AliceGame.AlicePawn.IsPreviousAbilityCamera", is_previous_ability);
    vm.register_native("AliceGame.AlicePawn.RestorePreviousAbilityCamera", restore_previous_ability);
}

void register_ability_camera_natives(Vm& vm) {
    vm.register_native("AliceGame.AlicePawn.SetCurAbilityCamera", set_ability);
    vm.register_native("AliceGame.AlicePawn.GetCurAbilityCamera", get_ability);
    vm.register_native("AliceGame.AlicePawn.IsCurAbilityCamera", is_ability);
    vm.register_native("AliceGame.AlicePawn.SetCurAbilityCameraNull", clear_ability);
    vm.register_native("AliceGame.AlicePawn.SetCurCameraPreset", set_preset);
    vm.register_native("AliceGame.AlicePawn.GetCurCameraPreset", get_preset);
    vm.register_native("AliceGame.AlicePawn.SetCurCameraPresetNull", clear_preset);
    vm.register_native("AliceGame.AlicePlayerCamera.CalcViewMatrix", calc_view_matrix);
    vm.register_native("AliceGame.AlicePlayerCamera.GetPerspectiveMatrix", get_perspective_matrix);
    vm.register_native("AliceGame.AlicePlayerCamera.ProjectWithMatrix", project_with_matrix);
    vm.register_native("AliceGame.AlicePlayerCamera.GetCameraTrackElapsedTime", camera_track_elapsed);
    vm.register_native("AliceGame.AlicePlayerCamera.GetPositionOnCameraTrack", camera_track_position);
    vm.register_native("AliceGame.AlicePlayerController.DoCrossHairLineCheck", crosshair_line_check);
}
void register_live_camera_natives(Vm& vm) {
    vm.register_native("Engine.Camera.CheckViewTarget", check_view_target);
    vm.register_native("AliceGame.AlicePlayerCamera.CameraPenetrationCheck", penetration_check);
    vm.register_native("Engine.Camera.ApplyCameraModifiers", apply_modifiers);
    vm.register_native("GameFramework.GamePlayerCamera.AdjustFOVForViewport", adjust_fov);
    vm.register_native("GameFramework.GamePlayerCamera.CacheLastTargetBaseInfo", cache_target_base);
    vm.register_native("GameFramework.GameThirdPersonCamera.PlayerUpdateCamera", player_update_camera);
    register_ability_camera_natives(vm);
}

bool director_tracks_off = std::getenv("ME_DIRECTOR_TRACKS_OFF") != nullptr;

bool me_owner_looks(World& w, Object* component) {
    auto* player = w.local_player();
    auto* target = player ? w.get_object(player->controller(), "ViewTarget") : nullptr;
    return !w.is_live(target) || !w.get_bool(component, "bOnlyOwnerSee") || target == component->outer || target == player->controller();
}
}
