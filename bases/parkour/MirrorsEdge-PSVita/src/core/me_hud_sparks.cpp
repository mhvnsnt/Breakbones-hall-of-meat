// The sparks before the eye when a bullet or a taser hits her. docs/engine/rule-hud-hit-sparks.md
#include "me_hud_sparks.h"

#include <cmath>
#include <cstring>

#include "detmath.h"
#include "names.h"
#include "field_row.h"
#include "pc_placement.h"
#include "props.h"
#include "ue_math.h"
#include "world.h"

namespace amr {
namespace {
constexpr int kSlots = 4;

struct Slot {
    uint8_t* at = nullptr;
    int emitter = 0, direction = 0, origin = 0;
    Object* thing() const {
        Object* o = nullptr;
        std::memcpy(&o, at + emitter, sizeof o);
        return o && o->props ? o : nullptr;
    }
};

bool slot_of(World& w, Object* manager, int index, Slot& out) {
    static FieldRows<1> rows{{{{"DirectionalParticleSystemSlots", PropKind::Struct}}}};
    const auto* fields = rows.of(w, manager, false);
    const auto* row = fields ? fields->prop : nullptr;
    if (!row || index < 0 || index >= kSlots || index >= row->array_dim) return false;
    static const Property* previous = nullptr;
    static uint64_t generation = 0;
    static Slot offsets;
    if (generation != class_generation() || previous != row) {
        const auto* type = prop_struct_type(row);
        const auto* emitter = apt::find_property(type, "EffectEmitter");
        const auto* direction = apt::find_property(type, "Direction");
        const auto* origin = apt::find_property(type, "EmitterOrigin");
        if (!emitter || !direction || !origin) return false;
        offsets = {nullptr, emitter->offset, direction->offset, origin->offset};
        previous = row;
        generation = class_generation();
    }
    out = offsets;
    out.at = manager->props + row->offset + index * row->elem_size;
    return true;
}

// The native functions of a component, by name, as the scripts call them. The values fill the parameters in order.
struct Value {
    const void* data;
    size_t size;
};
template<class T>
Value value(const T& v) { return {&v, sizeof v}; }
void call(World& w, Object* o, const char* name, std::initializer_list<Value> values = {}) {
    w.event_parms(o, name, [&](Function* fn, uint8_t* args) {
        auto next = values.begin();
        for (auto* p : fn->own_props) {
            if (next == values.end()) break;
            if (!(p->prop_flags & CPF_Parm) || (p->prop_flags & CPF_ReturnParm)) continue;
            if (p->pk == PropKind::Bool) bool_set(p, args + p->offset, *static_cast<const bool*>(next->data));
            else std::memcpy(args + p->offset, next->data, next->size);
            ++next;
        }
    }, {}, true);
}

// All four HUD slots share the same eye and inverse pawn transform during one tick.
struct SparkFrame {
    Rot3 camera;
    Vec3 eye;
    PcMatrix back;
    bool read(World& w, Object* manager, Object* pawn) {
        camera = w.get_rot(manager, "CamRot");
        eye = w.get_vec(manager, "CamLoc");
        return pc_inverse(pc_actor_matrix(w.get_vec(pawn, "Location"), w.get_rot(pawn, "Rotation"), w.get_float(pawn, "DrawScale"),
                                          w.get_vec(pawn, "DrawScale3D"), w.get_vec(pawn, "PrePivot")), &back);
    }
    Vec3 local(const Vec3& far) const {
        const Vec3 at{eye.x + far.x, eye.y + far.y, eye.z + far.z};
        const auto along = [&](int k) { return ((back.m[2][k] * at.z + back.m[1][k] * at.y) + back.m[0][k] * at.x) + back.m[3][k]; };
        return {along(0), along(1), along(2)};
    }
    void place(World& w, Object* sparks, const Vec3& origin, float side) const {
        w.set_vec(sparks, "Translation", local(me_spark_place(origin, camera, side)));
        w.set_rot(sparks, "Rotation", camera);
    }
};
}  // namespace

Vec3 me_spark_place(const Vec3& origin, const Rot3& camera, float side) {
    const double turn = double(side) * 6.2831854820251465;
    const float right = float(detmath::sin_double(turn) * double(origin.y)), up = float(detmath::sin_double(turn + 1.5707963267948966) * double(origin.z));
    float x[3], y[3], z[3];
    matrix_axes(camera.pitch, camera.yaw, camera.roll, x, y, z);
    return {((z[0] * up + y[0] * right) + x[0] * origin.x) + 0.f, ((z[1] * up + x[1] * origin.x) + y[1] * right) + 0.f,
            ((z[2] * up + x[2] * origin.x) + y[2] * right) + 0.f};
}

void me_hit_sparks(World& w, Object* manager, Object* effect, float side) {
    if (no_hit_sparks || !manager || !effect) return;
    auto* system = w.get_object(effect, "Particles");
    auto* pawn = w.get_object(manager, "ThePlayerPawn");
    const auto* pointer = w.prop_of(manager, "HitEmitterPointer");
    int32_t index = -1;
    if (pointer) std::memcpy(&index, manager->props + pointer->offset, sizeof index);
    Slot slot;
    if (!system || !pawn || !slot_of(w, manager, index, slot)) return;
    auto* emitter = slot.thing();
    if (!emitter) return;
    auto* sparks = w.get_object(emitter, "ParticleSystemComponent");
    if (!sparks) return;  // the scripts never take it away; the PC makes a new one
    call(w, sparks, "DeactivateSystem");
    if (w.get_object(sparks, "Template") == system) {
        call(w, sparks, "RewindEmitterInstances");
        call(w, sparks, "KillParticlesForced");
        w.set_bool(sparks, "bJustAttached", true);
    } else {
        call(w, sparks, "ResetToDefaults");
        call(w, sparks, "SetTemplate", {value(system)});
    }
    const auto origin = w.get_vec(effect, "ParticleOrigin");
    std::memcpy(slot.at + slot.direction, &side, sizeof side);
    std::memcpy(slot.at + slot.origin, &origin, sizeof origin);
    const Vec3 floor{0.f, 0.f, 1.f};
    const bool shown = false;
    call(w, emitter, "SetBase", {value(pawn), value(floor)});
    call(w, emitter, "SetOwner", {value(pawn)});
    call(w, emitter, "SetHidden", {value(shown)});
    SparkFrame frame;
    if (frame.read(w, manager, pawn)) frame.place(w, sparks, origin, side);
    call(w, pawn, "AttachComponent", {value(sparks)});
    static const Name turned = names().make("ParticleSystemRotation");
    call(w, sparks, "SetFloatParameter", {value(turned), value(side)});
    call(w, sparks, "ActivateSystem");
    call(w, sparks, "SetHidden", {value(shown)});
    index = index > 2 ? 0 : index + 1;
    std::memcpy(manager->props + pointer->offset, &index, sizeof index);
}

void me_step_hit_sparks(World& w, Object* manager) {
    if (no_hit_sparks) return;
    auto* pawn = w.get_object(manager, "ThePlayerPawn");
    SparkFrame frame;
    bool ready = false, cached = false;
    Vec3 last{}, local{};
    float direction = 0;
    for (int i = 0; pawn && i < kSlots; ++i) {
        Slot slot;
        if (!slot_of(w, manager, i, slot)) return;
        auto* emitter = slot.thing();
        static FieldRows<1> components{{{{"ParticleSystemComponent", PropKind::Object}}}};
        static FieldRows<1> active{{{{"bIsActive", PropKind::Bool}}}};
        auto* sparks = emitter ? FieldView<1>(components, w, emitter, false).link(0) : nullptr;
        if (!sparks) continue;
        if (!ready && !frame.read(w, manager, pawn)) return;
        ready = true;
        float side;
        Vec3 origin;
        std::memcpy(&side, slot.at + slot.direction, sizeof side);
        std::memcpy(&origin, slot.at + slot.origin, sizeof origin);
        if (FieldView<1>(active, w, sparks, false).flag(0)) {
            frame.place(w, sparks, origin, side);
            continue;
        }
        // Inactive components still expose their transform to scripts and saves. Unused slots
        // sit at the eye. Reuse that translation without evaluating any emitter angles.
        if (!cached || std::memcmp(&origin, &last, sizeof last) || side != direction) {
            last = origin;
            direction = side;
            const bool at_eye = !origin.x && !origin.y && !origin.z;
            local = frame.local(at_eye ? Vec3{} : me_spark_place(origin, frame.camera, side));
            cached = true;
        }
        w.set_vec(sparks, "Translation", local);
        w.set_rot(sparks, "Rotation", frame.camera);
    }
}

}  // namespace amr
