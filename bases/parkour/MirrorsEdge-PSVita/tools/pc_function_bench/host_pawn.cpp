// The functions of the pawn that no script calls by itself, or that need something set up first.
#include "core/me_navigation.h"
#include "core/me_parkour.h"
#include "core/me_sp01.h"
#include "core/natives_engine.h"
#include "core/world.h"
#include "core/linker.h"
#include "core/script.h"
#include "core/vm.h"
#include "host.h"
#include "host_slots.h"
#include <array>
#include <cstring>

using namespace amr;
using pcbench::Bench;
using pcbench::SlotTree;

std::function<Object*(Object*)> SlotTree::sequence_of;
std::function<bool(Object*, Name, float, float, float, bool, bool)> SlotTree::play;

namespace {
const pcbench::Register physics("set_physics", [](Bench& b) {
    auto* pawn = b.object("self");
    const auto slide = names().make("SlideOffLedge");
    return [&b, pawn, slide] {
        b.world.set_timer(pawn, 5.f, false, slide, pawn);
        actor_set_physics(b.world, pawn, uint8_t(b.loose("to")));
        b.loose("cleared") = !b.world.is_timer_active(pawn, slide, pawn);
    };
});
const pcbench::Register special("tick_special", [](Bench& b) {
    auto* pawn = b.object("self");
    return [&b, pawn] {
        // Ours does the work of three functions of the PC. What the two others keep goes back to where it was.
        const float speed = b.world.get_float(pawn, "ASPollTimer"), sound = b.world.get_float(pawn, "ReverbVolumeTimer");
        me_tick_pawn_special(b.world, pawn, b.number("dt"));
        b.world.set_float(pawn, "ASPollTimer", speed);
        b.world.set_float(pawn, "ReverbVolumeTimer", sound);
    };
});
const pcbench::Register legs("leg_matrix", [](Bench& b) {
    auto* pawn = b.object("self");
    auto* fn = b.world.linker().find_function(pawn->cls, names().make("UpdateLegToWorldMatrix"));
    if (!fn) throw std::runtime_error("no UpdateLegToWorldMatrix");
    return [&b, pawn, fn] {
        int32_t yaw = int32_t(b.loose("yaw"));
        // Our matrix starts at the component, the one of the PC at the bones: RotOrigin (0, -16384, 16384) lies between.
        auto* mesh = b.object("mesh");
        float m[4][4];
        auto* place = mesh->props + b.world.prop_of(mesh, "LocalToWorld")->offset;
        std::memcpy(m, place, sizeof m);
        for (int k = 0; k < 3; ++k) {
            const float x = m[0][k], y = m[1][k], z = m[2][k];
            m[0][k] = z;
            m[1][k] = 0.f - x;
            m[2][k] = 0.f - y;
        }
        std::memcpy(place, m, sizeof m);
        b.vm.call(pawn, fn, reinterpret_cast<uint8_t*>(&yaw), true);
        auto* at = mesh->props + b.world.prop_of(mesh, "LocalToLegRotatedWorld")->offset;
        std::memcpy(m, at, sizeof m);
        for (int k = 0; k < 3; ++k) {
            const float x = m[0][k], y = m[1][k], z = m[2][k];
            m[0][k] = 0.f - y;
            m[1][k] = 0.f - z;
            m[2][k] = x;
        }
        std::memcpy(at, m, sizeof m);
    };
});

// The nodes for custom clips are called n0, n1... and their clips s0, s1...
std::string slot_label(Bench& b, Object* slot) {
    for (auto& [label, object] : b.objects) if (object == slot) return label;
    throw std::runtime_error("a node of no name");
}
Function* script(Bench& b, const char* name) {
    auto* fn = b.world.linker().find_function(b.object("self")->cls, names().make(name));
    if (!fn) throw std::runtime_error(std::string("no script function ") + name);
    return fn;
}
// Calls a native as the scripts do, with one word for each argument (two for a name).
std::function<void()> scripted(Bench& b, const char* name, std::vector<std::string> keys) {
    auto* fn = script(b, name);
    return [&b, fn, keys] {
        std::vector<uint8_t> parms(size_t(fn->props_size) + 8, 0);
        size_t n = 0;
        for (const Property* p : fn->own_props) {
            if (!(p->prop_flags & CPF_Parm) || p->prop_flags & CPF_ReturnParm || n >= keys.size()) continue;
            const uint32_t value = b.loose(keys[n++]);
            auto* at = parms.data() + p->offset;
            if (p->pk == PropKind::Bool) bool_set(p, at, value != 0);
            else if (p->pk == PropKind::Byte) *at = uint8_t(value);
            else std::memcpy(at, &value, sizeof value);
        }
        b.vm.call(b.object("self"), fn, parms.data(), true);
    };
}
void give_slots(Bench& b) {
    SlotTree::sequence_of = [&b](Object* slot) {
        const auto n = slot_label(b, slot);
        b.loose("asked." + n) = 1;
        return b.object("s" + n.substr(1));
    };
}
const pcbench::Register custom("get_custom_animation", [](Bench& b) {
    give_slots(b);
    return scripted(b, "GetCustomAnimation", {"kind"});
});
const pcbench::Register start("play_custom_anim", [](Bench& b) {
    give_slots(b);
    SlotTree::play = [&b](Object* slot, Name clip, float rate, float in, float out, bool loop, bool over) {
        const auto n = slot_label(b, slot);
        ++b.loose("played." + n);
        std::memcpy(&b.loose("started.name"), &clip, 4);
        b.number("started.rate") = rate;
        b.number("started.in") = in;
        b.number("started.out") = out;
        b.loose("started.loop") = loop;
        b.loose("started.over") = over;
        return true;
    };
    auto call = scripted(b, "PlayCustomAnim", {"kind", "name", "rate", "in", "out", "loop", "over", "motion", "turn"});
    return [&b, call] {
        // What a clip and its node become once it runs is another case.
        std::map<Object*, std::vector<uint8_t>> before;
        for (auto& [label, object] : b.objects)
            if (label.size() < 4) before[object].assign(object->props, object->props + object->cls->props_size);
        call();
        // The options that the clip got say what the PC would have been asked for.
        for (auto& [label, slot] : b.objects) {
            if (label[0] != 'n' || !b.loose("played." + label)) continue;
            auto* seq = b.object("s" + label.substr(1));
            b.loose("motion." + label) = b.world.get_byte(seq, "RootBoneOption") == 2;
            b.loose("started.turn") = b.world.get_byte(seq, "RootRotationOption") == 2;
        }
        for (auto& [object, bytes] : before) std::memcpy(object->props, bytes.data(), bytes.size());
    };
});

// The steps of a policeman: his start, his stop and his turns.
const pcbench::Register turn("bot_turn", [](Bench& b) {
    return [&b] { sp01::tick_bot_turn(b.world, b.object("pawn"), b.object("self"), b.number("dt")); };
});
const pcbench::Register gait("bot_gait", [](Bench& b) {
    b.answer = [&b](Object* object, const char* name, const Bench::Write& write, const Bench::Read& read) {
        auto* fn = b.world.linker().find_function(object->cls, names().make(name));
        if (!fn) throw std::runtime_error(std::string("no script function ") + name);
        std::vector<uint8_t> parms(size_t(fn->props_size) + 16, 0);
        if (!std::strcmp(name, "GetMoveToDestination")) {
            for (int k = 0; k < 3; ++k) std::memcpy(parms.data() + fn->return_prop->offset + 4 * k, &b.loose("to+" + std::to_string(4 * k)), 4);
            read(fn, parms.data());
        } else if (!std::strcmp(name, "UpdateLegToWorldMatrix")) {
            write(fn, parms.data());
            std::memcpy(&b.loose("track"), parms.data() + fn->own_props[0]->offset, 4);
        }
    };
    return [&b] { me_tick_bot_gait(b.world, b.object("pawn"), b.object("self"), b.number("dt")); };
});
// The start of a pawn.
ScriptArray& points_of(Bench& b, const char* curve) {
    auto* pawn = b.object("self");
    auto* p = b.world.prop_of(pawn, curve);
    for (auto* f : prop_struct_type(p)->own_props)
        if (f->name == names().make("Points")) return *reinterpret_cast<ScriptArray*>(pawn->props + p->offset + f->offset);
    throw std::runtime_error("no curve");
}
const pcbench::Register begin("pawn_begin", [](Bench& b) {
    auto* pawn = b.object("self");
    auto& times = *reinterpret_cast<ScriptArray*>(pawn->props + b.world.prop_of(pawn, "ASTimeData")->offset);
    auto& way = *reinterpret_cast<ScriptArray*>(pawn->props + b.world.prop_of(pawn, "ASDistanceData")->offset);
    return [&b, pawn, &times, &way] {
        me_pawn_begin(b.world, pawn);
        b.loose("ASTimeData") = uint32_t(times.num);
        b.loose("ASDistanceData") = uint32_t(way.num);
        b.loose("event.curves") = (points_of(b, "AccelCurve_LightWeapon").num == 11) + (points_of(b, "AccelCurve_HeavyWeapon").num == 11);
    };
});
const pcbench::Register thrust("accel_curve", [](Bench& b) {
    auto &speed = points_of(b, "SpeedCurve_HeavyWeapon"), &accel = points_of(b, "AccelCurve_HeavyWeapon");
    return [&b, &speed, &accel] {
        array_resize(speed, 0, 20);
        array_resize(speed, int(b.loose("speed+4")), 20);
        for (int k = 0; k < speed.num * 5; ++k) static_cast<uint32_t*>(speed.data)[k] = b.loose("points+" + std::to_string(4 * k));
        auto* pawn = b.object("self");
        std::array<uint32_t, 3> kept;
        const char* others[] = {"ASPollInterval", "ASFilterTime", "ASPollSlots"};  // the other case has them
        for (int k = 0; k < 3; ++k) std::memcpy(&kept[k], pawn->props + b.world.prop_of(pawn, others[k])->offset, 4);
        me_pawn_begin(b.world, pawn);
        for (int k = 0; k < 3; ++k) std::memcpy(pawn->props + b.world.prop_of(pawn, others[k])->offset, &kept[k], 4);
        b.loose("accel+4") = uint32_t(accel.num);
        for (int k = 0; k < accel.num * 5; ++k) b.loose("out+" + std::to_string(4 * k)) = static_cast<uint32_t*>(accel.data)[k];
    };
});
const pcbench::Register local("local_pawn", [](Bench& b) {
    static Object* info;  // The bench has no level. The script asks this object for its world.
    info = b.world.new_subobject(b.world.linker().find_class("Engine.WorldInfo"), nullptr);
    b.vm.register_native("Engine.SequenceObject.GetWorldInfo", [](Vm& vm, Frame& f, Object*, uint8_t* result) {
        vm.finish(f);
        if (result) std::memcpy(result, &info, sizeof info);
    });
    b.world.adopt_streamed_level(nullptr, {b.object("man"), b.object("player")});
    return [&b] {
        auto* var = b.object("self");
        auto* fn = script(b, "GetObjectValue");
        std::vector<uint8_t> parms(size_t(fn->props_size) + 8, 0);
        b.vm.call(var, fn, parms.data(), true);
        Object* pawn = nullptr;
        std::memcpy(&pawn, parms.data() + fn->return_prop->offset, sizeof pawn);
        b.world.set_object(var, "ObjValue", pawn);  // the PC keeps it there
    };
});
const pcbench::Register moves("moves_made", [](Bench& b) {
    const Object* kinds[4] = {};
    int n = 0;
    for (const char* name : {"Walking", "Jump", "WallRun"}) kinds[++n] = b.world.linker().find_class(std::string("TdGame.TdMove_") + name);
    return [&b, first = kinds[1], second = kinds[2], third = kinds[3]] {
        const Object* kinds[4] = {nullptr, first, second, third};
        auto* pawn = b.object("self");
        constexpr int slots = 42;
        auto& types = *reinterpret_cast<ScriptArray*>(pawn->props + b.world.prop_of(pawn, "MoveClasses")->offset);
        auto& made = *reinterpret_cast<ScriptArray*>(pawn->props + b.world.prop_of(pawn, "Moves")->offset);
        array_resize(types, slots, sizeof(Object*));
        array_resize(made, 0, sizeof(Object*));
        for (int k = 0; k < slots; ++k) static_cast<const Object**>(types.data)[k] = kinds[b.loose("types+" + std::to_string(4 * k)) & 3];
        auto* fn = script(b, "InitMoveObjects");
        std::vector<uint8_t> parms(size_t(fn->props_size) + 8, 0);
        b.vm.call(pawn, fn, parms.data(), true);
        auto* const* move = static_cast<Object* const*>(made.data);
        for (int k = 0; k < slots; ++k) {
            int same = 0, kind = 0;
            while (move[same] != move[k]) ++same;
            for (int c = 1; c < 4; ++c) if (move[k] && move[k]->cls == kinds[c]) kind = c;
            b.loose("got+" + std::to_string(4 * k)) = move[k] ? uint32_t(kind * 100 + same) : 0;
            b.loose("whose+" + std::to_string(4 * k)) = move[k] && move[k]->outer == pawn && b.world.get_object(move[k], "PawnOwner") == pawn;
        }
    };
});
}  // namespace
