#include "clock_bomb.h"

#include "props.h"
#include "ue_math.h"
#include "weapon_contact.h"
#include "world.h"

namespace amr {
namespace {

void detonate(World& world, Object* clone) {
    auto* hp = world.prop_of(clone, "Health");
    if (!world.is_live(clone) || !hp || world.get_byte(clone, "CloneState") == 4) return;
    if (hp->pk != PropKind::Int) return;
    int32_t health = 0;
    std::memcpy(&health, clone->props + hp->offset, sizeof health);
    world.event_parms(clone, "TakeDamage", [&](Function* fn, uint8_t* parms) {
        for (auto* p : fn->own_props) {
            if (!(p->prop_flags & CPF_Parm)) continue;
            const auto param = names().str(p->name);
            auto* out = parms + p->offset;
            if (param == "Damage" || param == "DamageAmount") put_int(out, health);
            else if (param == "InstigatedBy" || param == "EventInstigator")
                put_object(out, world.get_object(clone, "Controller"));
            else if (param == "HitLocation") put_vec(out, world.get_vec(clone, "Location"));
            else if (param == "DamageType") put_object(out, world.linker().find_class("Engine.DamageType"));
        }
    });
}

void n_detonate(Vm& vm, Frame& frame, Object* clone, uint8_t*) {
    vm.finish(frame);
    detonate(*vm.world, clone);
}

void n_trigger_clone_radius(Vm& vm, Frame& frame, Object* weapon, uint8_t*) {
    vm.finish(frame);
    weapon_trigger_clone_radius(*vm.world, weapon);
}

void start_critical(World& world, Object* clone) {
    if (auto* start = world.get_object(clone, "CriticalStartSound"))
        world.event_parms(clone, "PlaySound", [&](Function* fn, uint8_t* parms) {
            for (auto* p : fn->own_props) {
                if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Object) {
                    put_object(parms + p->offset, start);
                    break;
                }
            }
        });
    const auto component = [&](const char* name) {
        Object* value = nullptr;
        if (const auto* p = world.prop_of(clone, name); p && p->pk == PropKind::Component)
            std::memcpy(&value, clone->props + p->offset, sizeof value);
        return value;
    };
    auto* ambient = component("AmbientSoundComponent");
    if (auto* loop = world.get_object(clone, "CriticalSound"); ambient && loop) {
        world.event(ambient, "Stop");
        world.set_object(ambient, "SoundCue", loop);
        world.event(ambient, "Play");
    }
    const auto* change = world.prop_of(clone, "ChangeMaterials");
    const auto* inner = prop_inner(change);
    if (auto* mesh = component("Mesh"); mesh && inner && inner->pk == PropKind::Object) {
        const auto& materials = *reinterpret_cast<const ScriptArray*>(clone->props + change->offset);
        const auto stride = prop_element_stride(inner);
        for (int32_t index = 0; materials.data && index < materials.num; ++index) {
            Object* material = nullptr;
            std::memcpy(&material, static_cast<const uint8_t*>(materials.data) + size_t(index) * stride,
                        sizeof material);
            if (!material) continue;
            world.event_parms(mesh, "SetMaterial", [&](Function* fn, uint8_t* parms) {
                for (auto* p : fn->own_props) {
                    if (!(p->prop_flags & CPF_Parm)) continue;
                    if (p->pk == PropKind::Int) put_int(parms + p->offset, index);
                    if (p->pk == PropKind::Object) put_object(parms + p->offset, material);
                }
            }, {}, true);
        }
    }
}
}  // namespace

ClockBombFuse advance_clock_bomb_fuse(ClockBombFuse fuse, float delta, bool paused) {
    fuse.detonate = false;
    if (paused) return fuse;
    if (fuse.state == 2 && fuse.countdown > 0.f) {
        fuse.countdown -= delta;
        if (fuse.countdown <= 0.f) fuse.state = 3;
    }
    if (fuse.state == 3 && fuse.critical > 0.f) {
        fuse.critical -= delta;
        fuse.detonate = fuse.critical <= 0.f;
    }
    return fuse;
}

void tick_clock_bomb(World& world, Object* clone, float delta) {
    if (world.get_bool(clone, "bShouldPause")) return;
    const auto state = world.get_byte(clone, "CloneState");
    if (state < 2) {
        const float falling = world.get_float(clone, "FallingTime") + delta;
        world.set_float(clone, "FallingTime", falling);
        if (falling >= world.get_float(clone, "MaxFallingTime")) {
            detonate(world, clone);
            return;
        }
        if (!world.get_bool(clone, "bInitSpeed")) {
            const auto rotation = world.get_rot(clone, "InitSocketRotator");
            float direction[3]{};
            rot_to_vector(rotation.pitch, rotation.yaw, direction);
            const float speed = world.get_float(clone, "InitSpeed");
            Vec3 velocity{direction[0]*speed, direction[1]*speed, direction[2]*speed};
            if (velocity.z > 0.f) velocity.z *= .5f;
            world.set_vec(clone, "Velocity", velocity);
            world.set_vec(clone, "vInitSpeed", velocity);
            world.set_bool(clone, "bInitSpeed", true);
        }
        return;
    }
    const auto fuse = advance_clock_bomb_fuse({state, world.get_float(clone, "CountdownTime"),
                                             world.get_float(clone, "CriticalTime")}, delta, false);
    world.set_float(clone, "CountdownTime", fuse.countdown);
    world.set_float(clone, "CriticalTime", fuse.critical);
    if (fuse.state != state) {
        world.set_byte(clone, "CloneState", fuse.state);
        start_critical(world, clone);
    }
    if (fuse.detonate) detonate(world, clone);
}

void register_clock_bomb_natives(Vm& vm) {
    vm.register_native("AliceGame.AliceClonePawn.Detonate", n_detonate);
    vm.register_native("AliceGame.AliceClonePawnDummyWeapon.TriggerRadiusDamage", n_trigger_clone_radius);
}
}  // namespace amr
