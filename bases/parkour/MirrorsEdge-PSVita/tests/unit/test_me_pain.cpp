// Contact lifecycle without retail files, then retail script and timer probes.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <string>

#include "core/actor_collision.h"
#include "core/instance.h"
#include "core/me_sp01.h"
#include "core/movement.h"
#include "core/natives_engine.h"
#include "core/particle_source.h"
#include "core/script.h"
#include "core/props.h"
#include "me_opening_locks.h"
#include "synthetic_package.h"
#include "temp_dir.h"
#include "test.h"
#include "vita/me_sp01_vita.h"

using namespace amr;

namespace {
int contacts(Object* actor, Object* other) {
    auto list = apt::property(actor, "Touching");
    int count = 0;
    for (int i = 0; i < list.array().num; ++i)
        if (list.element(i).object() == other) ++count;
    return count;
}

void pair_count(Object* a, Object* b, int expected) {
    CHECK_EQ(contacts(a, b), expected);
    CHECK_EQ(contacts(b, a), expected);
}

int entries, exits, hits, volume_entries;

// Tutorial checkpoints can publish Touching without a collision pass.
void reflect_contact(World& w, Object* actor, Object* other) {
    auto* field = w.prop_of(actor, "Touching");
    auto& array = *reinterpret_cast<ScriptArray*>(actor->props + field->offset);
    CHECK_EQ(array.num, 0);
    array_resize(array, 1, sizeof(Object*));
    std::memcpy(array.data, &other, sizeof other);
}

void touch(Vm& vm, Frame& frame, Object* volume, uint8_t*) {
    auto* other = vm.get_object(frame);
    vm.finish(frame);
    pair_count(volume, other, 1);
    ++entries;
    if (vm.world->get_bool(volume, "bPainCausing")) ++hits;
}

void untouch(Vm& vm, Frame& frame, Object* volume, uint8_t*) {
    auto* other = vm.get_object(frame);
    vm.finish(frame);
    pair_count(volume, other, 0);
    ++exits;
}

// Drive the real TouchingActors iterator from a synthetic timer callback.
// Its body is foreach TouchingActors(Pawn, A) Probe(), using linked ids.
void timer_pop(Vm& vm, Frame& frame, Object* volume, uint8_t*) {
    vm.finish(frame);
    if (!vm.world->get_bool(volume, "bPainCausing")) return;
    auto* fn = vm.find_function(volume, names().make("TouchingActors"));
    if (!fn || !vm.native_of(fn)) throw std::runtime_error("missing TouchingActors");
    auto* out = fn->find_prop(names().make("Actor"));
    if (!out) throw std::runtime_error("missing TouchingActors output");
    std::vector<uint8_t> code;
    auto ref = [&](uint8_t token, Object* field) {
        code.push_back(token);
        auto at = code.size();
        code.resize(at + Linker::kScriptPtrSize);
        std::memcpy(code.data() + at, &field->id, sizeof field->id);
    };
    ref(EX_ObjectConst, vm.linker().find_class("Engine.Pawn"));
    ref(EX_LocalVariable, out);
    code.push_back(EX_EndFunctionParms);
    auto hole = code.size();
    code.resize(hole + 2);
    ref(EX_FinalFunction, vm.find_function(volume, names().make("Probe")));
    code.push_back(EX_EndFunctionParms);
    code.push_back(EX_IteratorNext);
    const auto end = uint16_t(code.size());
    std::memcpy(code.data() + hole, &end, sizeof end);
    code.push_back(EX_IteratorPop);
    std::vector<uint8_t> locals(fn->props_size);
    Frame iterator{};
    iterator.node = fn;
    iterator.object = volume;
    iterator.code = code.data();
    iterator.code_size = int32_t(code.size());
    iterator.locals = locals.data();
    vm.native_of(fn)(vm, iterator, volume, nullptr);
}

void add_timers(amrtest::Pkg& e, int actor) {
    auto timer_data = e.new_export(e.struct_cls, actor, "TimerData");
    e.write_struct(timer_data, {e.add_prop(timer_data, "bLoop", e.boolp),
        e.add_prop(timer_data, "FuncName", e.namep), e.add_prop(timer_data, "Rate", e.floatp),
        e.add_prop(timer_data, "Count", e.floatp), e.add_prop(timer_data, "TimerObj", e.objp)});
    auto timer_inner = e.add_prop(0, "TimerInner", e.structp, 0, timer_data);
    e.append_field(actor, e.add_prop(actor, "Timers", e.arrp, 0, timer_inner));
}

void synthetic(TouchBroadphaseMode mode, bool teardown = false) {
    amrtest::Pkg e, level;
    auto vec = e.add_struct("Vector", {e.floatp, e.floatp, e.floatp});
    auto inner = e.add_prop(0, "TouchingInner", e.objp);
    auto actor = e.add_class("Actor", e.imp("Core", "Class", "Object"), {
        {"Location", e.structp, 0, vec}, {"CollisionRadius", e.floatp}, {"CollisionHeight", e.floatp},
        {"Touching", e.arrp, 0, inner}, {"bCollideActors", e.boolp}, {"PhysicsVolume", e.objp},
        {"bDeleteMe", e.boolp}}, {
        {"TouchingActors", {{"BaseClass", e.classp, CPF_Parm},
                            {"Actor", e.objp, CPF_Parm | CPF_OutParm}}}});
    add_timers(e, actor);
    e.add_class("VolumeTimer", actor, {}, {});
    e.add_class("Pawn", actor, {}, {});
    e.add_class("WorldInfo", actor, {}, {});
    auto base = e.add_class("Volume", actor, {}, {
        {"ActorEnteredVolume", {{"Other", e.objp, CPF_Parm}}}});
    e.add_class("ScriptVolume", base, {}, {{"Touch", {{"Other", e.objp, CPF_Parm}}}});
    e.add_class("PhysicsVolume", base, {{"bPainCausing", e.boolp}, {"bPhysicsOnContact", e.boolp}},
        {{"Touch", {{"Other", e.objp, CPF_Parm}}}, {"UnTouch", {{"Other", e.objp, CPF_Parm}}},
         {"TimerPop", {}}, {"Probe", {}}});
    level.add_actor_export(level.imp("Engine", "Class", "WorldInfo"), "WorldInfo_0");
    level.add_actor_export(level.imp("Engine", "Class", "VolumeTimer"), "Clock");
    level.add_actor_export(level.imp("Engine", "Class", "Pawn"), "Player");
    level.add_actor_export(level.imp("Engine", "Class", "PhysicsVolume"), "Fence");
    level.add_actor_export(level.imp("Engine", "Class", "ScriptVolume"), "ScriptOnly");
    Linker lk;
    lk.add_package(Package::load("Engine", e.b.build(), nullptr));
    lk.add_package(Package::load("Chapter1_L1_P", level.b.build(), nullptr));
    lk.link();
    InstanceStats stats;
    instantiate_all(lk, &stats);
    Vm vm(lk);
    World w(lk, vm);
    vm.register_core_natives();
    w.register_natives();
    register_engine_actor_natives(vm, w);
    CHECK(vm.register_native("Engine.Volume.ActorEnteredVolume", [](Vm& v, Frame& f, Object*, uint8_t*) {
        v.get_object(f);
        v.finish(f);
        ++volume_entries;
    }));
    CHECK(vm.register_native("Engine.PhysicsVolume.Probe", [](Vm& v, Frame& f, Object*, uint8_t*) {
        v.finish(f);
        ++hits;
    }));
    CHECK(vm.register_native("Engine.PhysicsVolume.Touch", touch));
    CHECK(vm.register_native("Engine.ScriptVolume.Touch", touch));
    CHECK(vm.register_native("Engine.PhysicsVolume.UnTouch", untouch));
    CHECK(vm.register_native("Engine.PhysicsVolume.TimerPop", timer_pop));
    std::string error;
    if (!w.adopt_levels({"Chapter1_L1_P"}, &error)) throw std::runtime_error(error);
    actor_collision_reset();
    actor_collision_bind(lk);
    w.configure_touch_broadphase(mode);
    auto* pawn = lk.find("Chapter1_L1_P.Player");
    auto* vol = lk.find("Chapter1_L1_P.Fence");
    if (!pawn || !vol) throw std::runtime_error("missing synthetic contact actors");
    for (auto* a : {pawn, vol}) {
        w.set_float(a, "CollisionRadius", 10);
        w.set_float(a, "CollisionHeight", 20);
        w.set_bool(a, "bCollideActors", true);
    }
    entries = exits = hits = volume_entries = 0;
    auto tick = [&] { tick_actor_collision(w, pawn); };
    auto* timer = lk.find("Chapter1_L1_P.Clock");
    w.set_timer(timer, 1.f, true, names().make("TimerPop"), vol);
    CHECK(w.tick(.125f));
    auto pop = [&] { for (int i = 0; i < 8; ++i) CHECK(w.tick(.125f)); };
    tick();
    pair_count(pawn, vol, 1);
    CHECK_EQ(volume_entries, 1);
    if (teardown) return; // Leave the active pair for the overlapping-world test.
    pop();
    CHECK_EQ(hits, 0);
    w.set_bool(vol, "bPainCausing", true);
    tick();
    pop();
    pop();
    CHECK_EQ(entries, 1);
    CHECK_EQ(hits, 2);
    w.set_bool(vol, "bPainCausing", false);
    tick();
    pop();
    CHECK_EQ(hits, 2);
    w.set_bool(vol, "bCollideActors", false);
    tick();
    pair_count(pawn, vol, 0);
    CHECK_EQ(exits, 1);
    w.set_bool(vol, "bCollideActors", true);
    w.set_bool(vol, "bPainCausing", true);
    tick();
    actor_refresh_destination_touches(w, pawn);
    actor_refresh_destination_touches(w, vol);
    tick();
    CHECK_EQ(entries, 2);
    CHECK_EQ(hits, 3);
    const auto saved = actor_contacts(w, pawn);
    actor_collision_reset();
    pair_count(pawn, vol, 0);
    actor_collision_bind(lk);
    restore_actor_contacts(w, pawn, saved);
    tick();
    pair_count(pawn, vol, 1);
    CHECK_EQ(entries, 2);
    w.set_vec(pawn, "Location", {50, 0, 0});
    tick();
    pop();
    CHECK_EQ(hits, 3);
    CHECK_EQ(exits, 2);
    w.set_vec(pawn, "Location", {});
    actor_refresh_destination_touches(w, pawn);
    tick();
    CHECK_EQ(entries, 3);
    actor_collision_remove(w, {vol});
    pair_count(pawn, vol, 0);
    pop();
    CHECK_EQ(hits, 4);
    CHECK_EQ(exits, 3);
    CHECK(actor_contacts(w, pawn).volumes.empty());
    tick();
    pair_count(pawn, vol, 1);
    actor_clear_collision_touches(w, pawn);
    w.set_bool(pawn, "bCollideActors", false);
    tick();
    pair_count(pawn, vol, 0);
    CHECK_EQ(exits, 4);
    w.set_bool(pawn, "bCollideActors", true);
    tick();
    pair_count(pawn, vol, 1);
    actor_collision_forget_objects({pawn});
    pair_count(pawn, vol, 0);
    CHECK(actor_contacts(w, pawn).volumes.empty());

    // Neither endpoint has a tracked pair. Both operations must still
    // remove both array entries, and a second cleanup must be silent.
    w.set_vec(pawn, "Location", {50, 0, 0});
    for (bool refresh : {false, true}) {
        reflect_contact(w, pawn, vol);
        reflect_contact(w, vol, pawn);
        const int before = exits;
        for (int i = 0; i < 2; ++i) {
            if (refresh) actor_refresh_destination_touches(w, pawn);
            else actor_clear_collision_touches(w, vol);
        }
        pair_count(pawn, vol, 0);
        CHECK_EQ(exits, before + 1);
        CHECK(actor_contacts(w, pawn).volumes.empty());
    }

    w.set_vec(pawn, "Location", {});
    tick();
    pair_count(pawn, vol, 1);
    const int entered = volume_entries;
    for (bool refresh : {true, false}) {
        const int before = exits;
        w.set_bool(vol, "bCollideActors", false);
        if (refresh) actor_refresh_destination_touches(w, pawn);
        else actor_clear_collision_touches(w, pawn);
        pair_count(pawn, vol, 0);
        CHECK(actor_contacts(w, pawn).volumes == std::vector<Object*>{vol});
        tick();
        CHECK_EQ(exits, before + 1);
        CHECK_EQ(volume_entries, entered);
        // A tracked geometric overlap can also have a script-only pair.
        reflect_contact(w, pawn, vol);
        reflect_contact(w, vol, pawn);
        if (refresh) actor_refresh_destination_touches(w, pawn);
        else actor_clear_collision_touches(w, vol);
        pair_count(pawn, vol, 0);
        CHECK_EQ(exits, before + 2);
        w.set_bool(vol, "bCollideActors", true);
        tick();
        pair_count(pawn, vol, 1);
        CHECK_EQ(volume_entries, entered);
    }

    // Reset owns only the contact it published, not the independently
    // reflected checkpoint pair on a disabled overlap.
    w.set_bool(vol, "bCollideActors", false);
    tick();
    reflect_contact(w, pawn, vol);
    reflect_contact(w, vol, pawn);
    actor_collision_reset();
    pair_count(pawn, vol, 1);
    actor_collision_bind(lk);
    actor_clear_collision_touches(w, pawn);
    pair_count(pawn, vol, 0);

    // A non-physics subclass can implement its own Touch without being a trigger.
    auto* scripted = lk.find("Chapter1_L1_P.ScriptOnly");
    w.set_bool(vol, "bCollideActors", false);
    w.set_float(scripted, "CollisionRadius", 10);
    w.set_float(scripted, "CollisionHeight", 20);
    actor_refresh_collision_components(scripted);
    w.set_bool(scripted, "bCollideActors", true);
    const int before = entries;
    tick();
    tick();
    pair_count(pawn, scripted, 1);
    CHECK_EQ(entries, before + 1);
    CHECK(w.event_errors().empty());
}

Object* placed(World& w, const char* level, int id) {
    for (auto* a : w.actors())
        if (a && a->package && a->package->name() == level && a->export_index + 1 == id) return a;
    throw std::runtime_error(std::string(level) + " missing actor #" + std::to_string(id));
}

int hp(Object* pawn) {
    return apt::property(pawn, "Health").as<int32_t>(PropKind::Int);
}

enum class Approach { Audit, Jump, Hold };

std::vector<int> flight(const std::string& data, const std::string& stage, int hz,
                        TouchBroadphaseMode mode, Approach approach) {
    const auto root = stage + "/E0";
    const auto& levels = campaign::chapter_for_map("Escape_p")->zones.front();
    amrtest::TempDir cache("me-pain-XXXXXX");
    std::filesystem::create_directory_symlink(std::filesystem::absolute(root + "/collision"), cache.path + "/zone0");
    MeRuntime runtime;
    sp01::boot(runtime, data, root + "/plain", levels, "FRA");
    sp01::Session session(runtime);
    session.prepare(levels, cache.path);
    auto& w = session.scene.world;
    w.configure_touch_broadphase(mode);
    const auto game = session.start();
    auto* pawn = game.pawn;
    if (!pawn) throw std::runtime_error(game.error);
    // The opening of Flight locks her input on the first tick and takes no damage while it runs.
    me_keep_input_in_opening(w, "Escape_Intro_Spt.TheWorld.PersistentLevel.Main_Sequence",
                             {"SeqAct_TdDisablePlayerInput_1", "SeqAct_AttachToActor_3"});
    auto* fence = placed(w, "Escape_Intro", 8253);
    auto* weak = placed(w, "Escape_Intro", 8254);
    auto* ladder = placed(w, "Escape_Intro", 12037);
    PadSample pad{};
    pad.dt = 1.f / hz;
    for (int i = 0; i < 75 * hz / 30; ++i) CHECK(session.tick(pad));
    const Vec3 start{14125, -3770, 11552};
    w.set_vec(pawn, "Location", start);
    w.set_rot(pawn, "Rotation", {0, 32768, 0});
    w.set_rot(pawn, "DesiredRotation", {0, 32768, 0});
    w.set_rot(game.player_controller, "Rotation", {0, 32768, 0});
    CHECK(place_pawn_on_floor(w, pawn));
    CHECK_EQ(hp(pawn), 100);
    auto* timer = w.get_object(fence, "PainTimer");
    if (!timer) throw std::runtime_error("missing PhysicsVolume.PainTimer");
    CHECK_NEAR(w.timer_rate(timer, names().make("Timer"), timer), 1, .001);
    std::vector<int> trace;
    if (approach == Approach::Hold) {
        // Pin the pawn through knockback. The looping timer is already
        // phased by PostBeginPlay and is not restarted on contact.
        auto move = [&](Vec3 pos) {
            w.set_vec(pawn, "Location", pos);
            w.set_vec(pawn, "Velocity", {});
            tick_actor_collision(w, pawn);
        };
        auto center = actor_shape(w, fence).location;
        move(center);
        pair_count(pawn, fence, 1);
        CHECK_EQ(hp(pawn), 75);
        actor_refresh_destination_touches(w, pawn);
        tick_actor_collision(w, pawn);
        CHECK_EQ(hp(pawn), 75);
        int repeats = 0;
        int previous = 75;
        int last = -1;
        for (int i = 0; i < 2 * hz; ++i) {
            w.set_vec(pawn, "Location", center);
            w.set_vec(pawn, "Velocity", {});
            CHECK(session.tick(pad));
            pair_count(pawn, fence, 1);
            if (hp(pawn) != previous) {
                CHECK(w.timer_count(timer, names().make("Timer"), timer) <= pad.dt + .001f);
                CHECK_EQ(hp(pawn), previous - 25);
                if (last >= 0) CHECK(std::abs(i - last - hz) <= 1);
                last = i;
                previous = hp(pawn);
                ++repeats;
            }
        }
        CHECK_EQ(repeats, 2);
        move(start);
        pair_count(pawn, fence, 0);
        for (int i = 0; i < hz + 1; ++i) CHECK(session.tick(pad));
        CHECK_EQ(hp(pawn), 25);
        move(actor_shape(w, weak).location);
        pair_count(pawn, weak, 1);
        CHECK_EQ(hp(pawn), 10);
        move(actor_shape(w, ladder).location);
        pair_count(pawn, weak, 0);
        pair_count(pawn, ladder, 1);
        CHECK_EQ(hp(pawn), 10);
        CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
        return trace;
    }
    pad.ly = 0;
    int first = -1, entries_seen = 0;
    bool inside = false, jumped = false;
    const int jump = approach == Approach::Jump ? 14 : 42;
    for (int i = 0; i < 75 * hz / 30; ++i) {
        const int frame = i * 30 / hz;
        pad.buttons = frame >= jump && frame < jump + 14 ? MeL1 : 0;
        CHECK(session.tick(pad));
        jumped |= w.get_byte(pawn, "MovementState") == 2;
        const bool touching = contacts(fence, pawn) != 0;
        pair_count(pawn, fence, touching ? 1 : 0);
        if (touching && !inside) {
            ++entries_seen;
            if (!trace.empty()) CHECK_EQ(hp(pawn), trace.back() / 2 - 25);
        }
        inside = touching;
        trace.push_back(2 * hp(pawn) + int(touching));
        if (first < 0 && touching) {
            first = i;
            CHECK_EQ(hp(pawn), 75);
            CHECK_NEAR(w.get_float(pawn, "TaserDamageLevel"), 25, .001);
            CHECK_NEAR(w.get_vec(pawn, "Velocity").z, 60, .001);
        }
    }
    CHECK(first >= 0);
    if (approach == Approach::Audit) CHECK(entries_seen >= 2);
    if (approach == Approach::Jump || hz == 30) CHECK(jumped);
    CHECK(w.event_errors().empty());
    CHECK(runtime.vm->missing_natives().empty());
    return trace;
}

void edge(const std::string& data, const std::string& root, bool pt2) {
    auto levels = sp01::read_levels(root + (pt2 ? "/zone2.levels" : "/zone0.levels"));
    amrtest::TempDir cache("me-wire-XXXXXX");
    std::filesystem::create_directory(cache.path + "/zone0");
    for (auto zone : {"/zone0", "/zone2"})
        for (const auto& file : std::filesystem::directory_iterator(root + zone)) {
            auto path = std::filesystem::path(cache.path) / "zone0" / file.path().filename();
            if (!std::filesystem::exists(path))
                std::filesystem::create_symlink(std::filesystem::absolute(file.path()), path);
        }
    MeRuntime runtime;
    sp01::boot(runtime, data, root + "/plain", levels, "FRA");
    sp01::Session session(runtime);
    session.prepare(levels, cache.path);
    auto& w = session.scene.world;
    auto game = session.start();
    Object* pawn = game.pawn;
    if (!pawn) throw std::runtime_error(game.error);
    me_keep_story_input(w);  // the opening of Edge takes no damage either
    PadSample pad{};
    pad.dt = 1.f / 30;
    for (int i = 0; i < 30; ++i) CHECK(session.tick(pad));
    const auto checkpoint = session.active_checkpoint();
    auto* wire = pt2 ? placed(w, "Edge_Pt2", 10223) : placed(w, "Edge_Pt1", 8677);
    CHECK(wire->is_a(w.linker().find_class("TdGame.TdBarbedWireVolume")));
    CHECK(w.get_bool(wire, "bPainCausing"));
    CHECK_EQ(hp(pawn), 100);
    if (pt2) {
        auto* diagonal = placed(w, "Edge_Pt2", 10224);
        // Empty corner of the diagonal brush's enclosing box. The PC tests the box around her cylinder: it
        // still reaches 8 units into the wire at 90.
        const auto bounds = actor_shape(w, diagonal);
        auto corner = bounds.location;
        corner.x -= 105;
        corner.y += 105;
        w.set_vec(pawn, "Location", corner);
        CHECK(shapes_overlap(bounds, actor_shape(w, pawn)));
        CHECK(!volume_encompasses(w, diagonal, pawn));
        CHECK(!volume_encompasses(w, wire, pawn));
        actor_refresh_destination_touches(w, pawn);
        tick_actor_collision(w, pawn);
        pair_count(pawn, diagonal, 0);
        CHECK_EQ(hp(pawn), 100);
    }
    auto pos = actor_shape(w, wire).location;
    pos.y += 55;
    w.set_vec(pawn, "Location", pos);
    tick_actor_collision(w, pawn);
    pair_count(pawn, wire, 1);
    CHECK_EQ(hp(pawn), 65);
    CHECK_EQ(w.get_byte(pawn, "MovementState"), 35);
    auto* stumble = apt::property(pawn, "Moves").element(35).object();
    const auto momentum = w.get_vec(stumble, "damageMomentum");
    CHECK_NEAR(momentum.x, 0, .001);
    // The shortest way out is along the side of her box, not along the inclined face (PC 0x00dd2f50).
    CHECK_NEAR(momentum.y, 1, .001);
    CHECK_NEAR(momentum.z, 0, .001);
    CHECK(session.active_checkpoint() == checkpoint);
    actor_refresh_destination_touches(w, pawn);
    tick_actor_collision(w, pawn);
    CHECK_EQ(hp(pawn), 65);
    CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
}
} // namespace

// Run this case under LeakSanitizer. Every firing owns a fresh local, even
// when several calls are due in one tick or the callback exits via VmError.
TEST(me_timer_releases_string_locals) {
    amrtest::Pkg e, level;
    auto actor = e.add_class("Actor", e.imp("Core", "Class", "Object"), {}, {
        {"Fire", {{"Message", e.strp}}}});
    add_timers(e, actor);
    e.add_class("WorldInfo", actor, {}, {});
    level.add_actor_export(level.imp("Engine", "Class", "WorldInfo"), "WorldInfo_0");
    level.add_actor_export(level.imp("Engine", "Class", "Actor"), "Clock");
    Linker lk;
    lk.add_package(Package::load("Engine", e.b.build(), nullptr));
    lk.add_package(Package::load("Room", level.b.build(), nullptr));
    CHECK(lk.link());
    InstanceStats stats;
    CHECK(instantiate_all(lk, &stats));
    Vm vm(lk);
    World w(lk, vm);
    std::string error;
    if (!w.adopt_levels({"Room"}, &error)) throw std::runtime_error(error);
    auto* clock = lk.find("Room.Clock");
    if (!clock) throw std::runtime_error("missing timer actor");
    static int calls;
    calls = 0;
    CHECK(vm.register_native("Engine.Actor.Fire", [](Vm& v, Frame& frame, Object*, uint8_t*) {
        const auto* p = frame.node->find_prop(names().make("Message"));
        if (!p) throw std::runtime_error("missing timer local");
        auto& local = *reinterpret_cast<ScriptArray*>(frame.locals + p->offset);
        CHECK(!local.data);
        str_set(local, "first");
        str_set(local, std::string(80, 'x'));
        CHECK_EQ(local.num, 81);
        if (++calls == 2) v.fail(&frame, "test timer error");
    }));
    const auto fire = names().make("Fire");
    w.set_timer(clock, .25f, true, fire, nullptr);
    w.update_timers(clock, .875f);
    CHECK_EQ(calls, 3);
    CHECK_EQ(w.event_errors().size(), size_t(1));
    CHECK_NEAR(w.timer_count(clock, fire, nullptr), .125f, 1.e-6f);
}

TEST(test_me_pain_synthetic) {
    for (auto mode : {TouchBroadphaseMode::Off, TouchBroadphaseMode::Check}) synthetic(mode);
}

TEST(test_me_pain_reset_after_linker_destruction) {
    // World teardown resets collision only for the last world. Keep another
    // one alive so that the tracked objects are freed before explicit reset.
    Linker keeper;
    Vm vm(keeper);
    World world(keeper, vm);
    const auto generation = linker_generation();
    synthetic(TouchBroadphaseMode::On, true);
    CHECK(linker_generation() != generation);
    actor_collision_reset();
}

TEST(test_me_pain_shared_linker_spawned_world_teardown) {
    // A nested {Vm; World;} sharing a live Linker and another live World frees
    // Vm::created_ spawned actors without bumping linker_generation(). Teardown
    // must unlink cooked volumes' Touching arrays and drop world state before Vm
    // destruction, leaving forget/reset safe under ASan.
    amrtest::Pkg e, level;
    auto vec = e.add_struct("Vector", {e.floatp, e.floatp, e.floatp});
    auto inner = e.add_prop(0, "TouchingInner", e.objp);
    auto actor = e.add_class("Actor", e.imp("Core", "Class", "Object"), {
        {"Location", e.structp, 0, vec}, {"CollisionRadius", e.floatp}, {"CollisionHeight", e.floatp},
        {"Touching", e.arrp, 0, inner}, {"bCollideActors", e.boolp}, {"PhysicsVolume", e.objp},
        {"bDeleteMe", e.boolp}}, {});
    e.add_class("Pawn", actor, {}, {});
    e.add_class("WorldInfo", actor, {}, {});
    auto base = e.add_class("Volume", actor, {}, {});
    e.add_class("PhysicsVolume", base, {{"bPainCausing", e.boolp}, {"bPhysicsOnContact", e.boolp}}, {});
    level.add_actor_export(level.imp("Engine", "Class", "WorldInfo"), "WorldInfo_0");
    level.add_actor_export(level.imp("Engine", "Class", "Pawn"), "CookedPeer");
    level.add_actor_export(level.imp("Engine", "Class", "PhysicsVolume"), "Fence");

    Linker lk;
    lk.add_package(Package::load("Engine", e.b.build(), nullptr));
    lk.add_package(Package::load("Chapter1_L1_P", level.b.build(), nullptr));
    lk.link();
    InstanceStats stats;
    instantiate_all(lk, &stats);

    auto* vol = lk.find("Chapter1_L1_P.Fence");
    auto* peer = lk.find("Chapter1_L1_P.CookedPeer");
    if (!vol || !peer) throw std::runtime_error("missing shared-linker test actors");

    Vm outer_vm(lk);
    World outer_world(lk, outer_vm);
    const auto gen_before = linker_generation();

    {
        Vm inner_vm(lk);
        World inner_world(lk, inner_vm);
        std::string error;
        if (!inner_world.adopt_levels({"Chapter1_L1_P"}, &error)) throw std::runtime_error(error);
        actor_collision_reset();
        actor_collision_bind(lk);
        for (auto* a : {vol, peer}) {
            inner_world.set_float(a, "CollisionRadius", 10);
            inner_world.set_float(a, "CollisionHeight", 20);
            inner_world.set_bool(a, "bCollideActors", true);
        }
        std::string why;
        Object* spawned = inner_world.spawn(lk.find_class("Engine.Pawn"), nullptr, Name{},
                                            Vec3{0.f, 0.f, 0.f}, Rot3{}, nullptr, &why);
        if (!spawned) throw std::runtime_error("spawn failed: " + why);
        inner_world.set_float(spawned, "CollisionRadius", 10);
        inner_world.set_float(spawned, "CollisionHeight", 20);
        inner_world.set_bool(spawned, "bCollideActors", true);

        tick_actor_collision(inner_world, spawned);
        pair_count(spawned, vol, 1);
        pair_count(spawned, peer, 1);
    }

    // Linker stayed alive, so linker_generation() did not change, yet inner_vm
    // already freed `spawned`. Cooked actors must have no dangling entries and
    // forget/reset must not dereference freed memory.
    CHECK_EQ(linker_generation(), gen_before);
    CHECK_EQ(apt::property(vol, "Touching").array().num, 0);
    CHECK_EQ(apt::property(peer, "Touching").array().num, 0);
    actor_collision_forget_objects({vol, peer});
    actor_collision_reset();

    // P2: Streaming bumps linker_generation() while a world stays alive.
    // Surviving live pairs must still be unlinked on forget and reset.
    actor_collision_bind(lk);
    std::string error;
    if (!outer_world.adopt_levels({"Chapter1_L1_P"}, &error)) throw std::runtime_error(error);
    for (auto* a : {vol, peer}) {
        outer_world.set_float(a, "CollisionRadius", 10);
        outer_world.set_float(a, "CollisionHeight", 20);
        outer_world.set_bool(a, "bCollideActors", true);
    }
    tick_actor_collision(outer_world, peer);
    pair_count(peer, vol, 1);
    { Linker transient; }
    CHECK(linker_generation() != gen_before);
    actor_collision_forget_objects({vol});
    pair_count(peer, vol, 0);

    tick_actor_collision(outer_world, peer);
    pair_count(peer, vol, 1);
    const auto gen_mid = linker_generation();
    { Linker transient; }
    CHECK(linker_generation() != gen_mid);
    actor_collision_reset();
    pair_count(peer, vol, 0);

    // P1-1: actor_collision_reset() before inner_world teardown must unlink
    // reflected g_touching pairs (as in MeWorld::~MeWorld() ordering) so no
    // Vm-spawned pointer survives in CookedPeer.Touching.
    actor_collision_bind(lk);
    {
        Vm inner_vm(lk);
        World inner_world(lk, inner_vm);
        if (!inner_world.adopt_levels({"Chapter1_L1_P"}, &error)) throw std::runtime_error(error);
        std::string why;
        Object* spawned = inner_world.spawn(lk.find_class("Engine.Pawn"), nullptr, Name{},
                                            Vec3{0.f, 0.f, 0.f}, Rot3{}, nullptr, &why);
        if (!spawned) throw std::runtime_error("spawn failed: " + why);
        inner_world.set_float(spawned, "CollisionRadius", 10);
        inner_world.set_float(spawned, "CollisionHeight", 20);
        inner_world.set_bool(spawned, "bCollideActors", true);
        tick_actor_collision(inner_world, spawned);
        pair_count(spawned, peer, 1);
        actor_collision_reset();
        pair_count(spawned, peer, 0);
    }
    CHECK_EQ(apt::property(peer, "Touching").array().num, 0);
    actor_clear_collision_touches(outer_world, peer);

    // P1-2: Shared cooked actor ticked by both live worlds must not lose
    // world 1's tracked pairs when world 2 ticks the same actor.
    actor_collision_bind(lk);
    {
        Vm inner_vm(lk);
        World inner_world(lk, inner_vm);
        if (!inner_world.adopt_levels({"Chapter1_L1_P"}, &error)) throw std::runtime_error(error);
        std::string why;
        Object* spawned = inner_world.spawn(lk.find_class("Engine.Pawn"), nullptr, Name{},
                                            Vec3{0.f, 0.f, 0.f}, Rot3{}, nullptr, &why);
        if (!spawned) throw std::runtime_error("spawn failed: " + why);
        inner_world.set_float(spawned, "CollisionRadius", 10);
        inner_world.set_float(spawned, "CollisionHeight", 20);
        inner_world.set_bool(spawned, "bCollideActors", true);
        Object* spawned_vol = inner_world.spawn(lk.find_class("Engine.PhysicsVolume"), nullptr, Name{},
                                                Vec3{0.f, 0.f, 0.f}, Rot3{}, nullptr, &why);
        if (!spawned_vol) throw std::runtime_error("spawn volume failed: " + why);
        inner_world.set_float(spawned_vol, "CollisionRadius", 10);
        inner_world.set_float(spawned_vol, "CollisionHeight", 20);
        inner_world.set_bool(spawned_vol, "bCollideActors", true);

        tick_actor_collision(inner_world, peer);
        pair_count(peer, spawned, 1);
        pair_count(peer, spawned_vol, 1);
        // Outer world ticks the same cooked peer while inner_world is alive.
        tick_actor_collision(outer_world, peer);
    }
    // inner_world + inner_vm are now destroyed; peer must keep only live outer
    // pairs (no dangling spawned or spawned_vol pointers).
    actor_clear_collision_touches(outer_world, peer);
    CHECK_EQ(apt::property(peer, "Touching").array().num, 0);
    actor_collision_reset();
}

TEST(test_me_pain_flight) {
    const auto* data = std::getenv("ME_SP01_DATA");
    const auto* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) return;
    for (int hz : {30, 60}) {
        auto indexed = flight(data, stage, hz, TouchBroadphaseMode::On, Approach::Audit);
        CHECK(indexed == flight(data, stage, hz, TouchBroadphaseMode::Off, Approach::Audit));
        // At 60 Hz the audit approach can kill the pawn on re-entry before
        // frame 42. Also jump before first contact to exercise airborne shock.
        if (hz == 60) flight(data, stage, hz, TouchBroadphaseMode::On, Approach::Jump);
        flight(data, stage, hz, TouchBroadphaseMode::On, Approach::Hold);
    }
}

TEST(test_me_pain_edge) {
    const auto* data = std::getenv("ME_SP01_DATA");
    const auto* stage = std::getenv("ME_SP01_STAGE");
    if (data && stage) for (bool pt2 : {false, true}) edge(data, stage, pt2);
}

// The whole game, nothing left out. The opening of Flight holds her for the 17 s of its scene, in god mode by the script.
// In the tick that gives her back the wire hurts.
TEST(me_pain_wire_hurts_her_when_the_opening_of_flight_ends) {
    const auto *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) return;
    amr::vita::Sp01VitaOptions opt;
    opt.chapter = "SP01b";
    opt.language = "FRA";
    opt.root = data;
    opt.stage = stage;
    amr::vita::Sp01VitaSession session;
    std::string why;
    if (!session.boot(opt, why) || !session.start(why)) throw std::runtime_error(why);
    auto& w = session.story().scene.world;
    auto* pc = w.local_player()->controller();
    auto* pawn = w.get_object(pc, "Pawn");
    auto* wire = placed(w, "Escape_Intro", 8253);
    const auto lost = [&] {
        const int before = hp(pawn);
        const auto place = w.get_vec(pawn, "Location"), speed = w.get_vec(pawn, "Velocity");
        w.set_vec(pawn, "Location", actor_shape(w, wire).location);
        tick_actor_collision(w, pawn);
        const int after = hp(pawn);
        w.set_vec(pawn, "Location", place);
        w.set_vec(pawn, "Velocity", speed);
        tick_actor_collision(w, pawn);
        return before - after;
    };
    PadSample pad{};
    pad.dt = 1.f / 30;
    int held = 0;
    for (; held < 600; ++held) {
        CHECK(session.tick_pad(pad));
        const bool scene = w.get_bool(pc, "bCinematicMode");
        CHECK_EQ(w.get_bool(pc, "bGodMode"), scene);
        CHECK_EQ(w.get_byte(pc, "bIgnoreMoveInput") != 0, scene);
        if (!scene) break;
        if (held % 60 == 0) CHECK_EQ(lost(), 0);
    }
    CHECK_EQ(held, 510);
    CHECK_EQ(lost(), 25);
}
