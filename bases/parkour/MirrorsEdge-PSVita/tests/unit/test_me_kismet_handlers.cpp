// Every action that the PC sends to its targets (USequenceAction::Activated, 0x00e12820) reaches them: each map of the
// game alone, each action fired once, and each target that owns a handler must have run it.
// ME_KISMET_MAPS names the maps, separated by commas. ME_CAMPAIGN_PLAIN holds their packages.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/actor_collision.h"
#include "core/animtree.h"
#include "core/instance.h"
#include "core/kismet.h"
#include "core/me_campaign.h"
#include "core/me_parkour.h"
#include "core/me_runtime.h"
#include "core/me_sp01.h"
#include "core/me_training.h"
#include "core/me_world.h"
#include "core/natives_engine.h"
#include "core/package.h"
#include "core/particle_source.h"
#include "core/player.h"
#include "core/vm.h"
#include "core/world.h"
#include "test.h"
#include "vita/me_sp01_vita.h"

using namespace amr;

namespace {

const std::vector<std::string> kActions{
    "Engine.SeqAct_Toggle", "Engine.SeqAct_SetSkeletalMesh", "Engine.SeqAct_SetParticleSysParam",
    "Engine.SeqAct_PlayFaceFXAnim", "Engine.SeqAct_ForceFeedback", "TdGame.SeqAct_TdPlayerFail",
    "TdGame.SeqAct_TdDisableReactionTime", "TdGame.SeqAct_TdEnableReactionTime", "TdGame.SeqAct_TdPauseTimer",
    "TdGame.SeqAct_TdFallOnBack", "TdGame.SeqAct_SetHeliSpeed", "TdGame.SeqAct_AISetSniperBlindAimSpot"};

std::string handler_of(const Object* op) {
    const auto name = names().str(op->cls->name);
    return "On" + name.substr(name.find('_') + 1);
}

// Runs of `handler` on `target` that the trace has from line `from` on.
size_t runs(const Kismet& k, size_t from, const std::string& handler, const Object* target) {
    size_t n = 0, i = 0;
    const std::string want = " handler " + handler + " " + target->path();
    for (const auto& line : k.trace_lines()) {
        const auto& text = line.second;
        if (i++ >= from && text.size() >= want.size() && text.compare(text.size() - want.size(), want.size(), want) == 0) ++n;
    }
    return n;
}

struct Count { int actions = 0, linked = 0, ran = 0; std::map<std::string, int> types; };

// The world of one map alone, with its Kismet.
struct OneMap {
    MeRuntime rt;
    std::unique_ptr<World> world;
    OneMap(const std::string& map, const std::string& data, const std::string& plain);
};

OneMap::OneMap(const std::string& map, const std::string& data, const std::string& plain) {
    std::string why;
    auto wanted = campaign::chapter_packages(campaign::chapter_for_map("Escape_p")->zones.front());
    wanted.resize(8);  // the scripts and the start-up package
    wanted.push_back(map);
    for (const auto& name : wanted) {
        auto p = Package::load_file(plain + "/" + name + ".upk", Package::Mode::kStream, &why);
        if (!p) p = Package::load_file(data + "/plain/" + name + ".upk", Package::Mode::kStream, &why);
        if (!p) throw std::runtime_error(name + ": " + why);
        rt.linker.add_package(std::move(p));
    }
    rt.linker.link();
    if (!load_pc_config(data + "/game", "INT", &rt.config, &why)) throw std::runtime_error(why);
    instantiate_all(rt.linker, &rt.instances, [&] { rt.applied = apply_config(rt.linker, rt.config, rt.config); });
    (void)take_native_export_errors();  // a map alone misses the meshes and sounds of its neighbours
    rt.vm = std::make_unique<Vm>(rt.linker);
    rt.vm->register_core_natives();
    world = std::make_unique<World>(rt.linker, *rt.vm);
    rt.vm->world = world.get();
    if (!world->adopt_levels({map}, &why)) throw std::runtime_error(map + ": " + why);
    register_kismet_natives(*rt.vm, *world);
    world->register_natives();
    register_engine_actor_natives(*rt.vm, *world);
    register_anim_natives(*rt.vm, *world);
    register_me_pc_startup_natives(*rt.vm);
    register_me_gameplay_natives(*rt.vm);
    register_me_player_natives(*rt.vm);
    register_me_parkour_natives(*world, *rt.vm);
    world->kismet()->set_trace(true);
}

void one_map(const std::string& map, const std::string& data, const std::string& plain, std::map<std::string, Count>& counts) {
    OneMap game(map, data, plain);
    auto& rt = game.rt;
    auto& world = *game.world;
    auto& kismet = *world.kismet();
    for (const auto& type : kActions) {
        auto* cls = rt.linker.find_class(type.c_str());
        CHECK(cls);
        for (auto* op : rt.linker.objects()) {
            if (!op || op->cls != cls || !op->props || !op->package || op->package->name() != map) continue;
            auto& c = counts[type];
            ++c.actions;
            const auto handler = names().make(handler_of(op));
            std::vector<Object*> targets;
            for (auto* target : kismet.linked_object_values(op, "Target"))
                if (target && world.is_live(target) && rt.vm->find_function(target, handler)) targets.push_back(target);
            if (targets.empty()) continue;
            const size_t from = kismet.trace_lines().size();
            int pin = 0;  // the first input that the author left on
            while (pin < 2 && apt::property(op, "InputLinks").element(pin).field("bDisabled").flag()) ++pin;
            kismet.activate_input(op, pin);
            for (auto* target : targets) {
                ++c.linked;
                const bool ran = runs(kismet, from, handler_of(op), target) > 0;
                c.ran += ran;
                if (ran) ++c.types[target->cls->path()];
                else std::printf("    %s %s did not reach %s\n", map.c_str(), op->path().c_str(), target->path().c_str());
            }
        }
    }
    for (const auto& e : world.event_errors()) std::printf("    %s error %s\n", map.c_str(), e.first.c_str());
    for (const auto& n : rt.vm->missing_natives()) std::printf("    %s missing %s\n", map.c_str(), n.c_str());
    CHECK(world.event_errors().empty());
}

}  // namespace

TEST(me_kismet_each_linked_target_runs_its_handler) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN"), *maps = std::getenv("ME_KISMET_MAPS");
    if (!data || !plain) {
        amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN");
        return;
    }
    std::map<std::string, Count> counts;
    std::istringstream list(maps ? maps : "Escape_Off-R1_Spt,Escape_R1_Spt,Edge_Pt1_Spt");
    for (std::string map; std::getline(list, map, ',');) one_map(map, data, plain, counts);
    for (const auto& [type, c] : counts) {
        std::printf("    COUNT %s actions %d linked %d ran %d", type.c_str(), c.actions, c.linked, c.ran);
        for (const auto& [target, n] : c.types) std::printf(" %s=%d", target.c_str(), n);
        std::printf("\n");
        CHECK_EQ(c.ran, c.linked);
    }
}

TEST(me_kismet_collection_waits_before_firing_finished) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN");
    if (!data || !plain) { amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN"); return; }
    OneMap game("Mall_Mall_Spt", data, plain);
    auto* request = static_cast<Function*>(game.rt.linker.find("Engine.WorldInfo.ForceGarbageCollection", "Function"));
    CHECK(request && game.rt.vm->native_of(request));
    auto& w = *game.world;
    w.begin_play();
    auto& k = *w.kismet();
    Object* collect = nullptr;
    for (auto* op : game.rt.linker.objects())
        if (op && op->package && op->package->name() == "Mall_Mall_Spt" && op->cls && op->cls->path() == "Engine.SeqAct_ForceGarbageCollection" &&
            apt::property(op, "OutputLinks").element(0).field("Links").array().num)
            collect = op;
    CHECK(collect && collect->cls->path() == "Engine.SeqAct_ForceGarbageCollection");
    auto* next = apt::property(collect, "OutputLinks").element(0).field("Links").element(0).field("LinkedOp").object();
    CHECK(next);
    const auto count = [&] { return apt::property(next, "ActivateCount").as<int32_t>(PropKind::Int, -1); };
    const int before = count();
    k.force_input(collect, 0);
    k.tick(1.f / 30);
    CHECK(w.get_bool(collect, "bActive"));
    CHECK_EQ(count(), before);
    k.tick(1.f / 30);
    CHECK(!w.get_bool(collect, "bActive"));
    CHECK_EQ(count(), before + 1);
    k.tick(1.f / 30);
    CHECK_EQ(count(), before + 1);
}

// GameInfo.StartMatch calls WorldInfo.NotifyMatchStarted. The chase of chapter 7 then turns its seven steams off, by a remote
// event; a valve that breaks later turns them on.
TEST(me_kismet_start_of_the_match_turns_the_steam_of_the_chase_off) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN");
    if (!data || !plain) { amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN"); return; }
    OneMap game("Boat_Chase_Spt", data, plain);
    auto& w = *game.world;
    w.begin_play();
    std::vector<Object*> steams;
    for (Object* o : game.rt.linker.objects())
        if (o && o->package && o->package->name() == "Boat_Chase_Spt" && o->export_index >= 1511 && o->export_index <= 1518) steams.push_back(o);
    const auto toggled = [&] {
        size_t n = 0;
        for (Object* o : steams) n += runs(*w.kismet(), 0, "OnToggle", o);
        return n;
    };
    for (int i = 0; i < 5; ++i) w.kismet()->tick(1.f / 30);
    CHECK_EQ(toggled(), size_t(0));
    w.kismet()->match_started(true, true);
    for (int i = 0; i < 5; ++i) w.kismet()->tick(1.f / 30);
    std::printf("    %zu of %zu emitters toggled, %zu graphs asked\n", toggled(), steams.size(), w.kismet()->match_sequences());
    CHECK_EQ(toggled(), size_t(8));
}

// These actions reach the player, whom no map holds: the same check with the live pawn of the flight.
TEST(me_kismet_actions_on_the_player_run_their_handler) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        amrtest::skip("requires ME_SP01_DATA and ME_FLIGHT_STAGE");
        return;
    }
    vita::Sp01VitaSession session;
    vita::Sp01VitaOptions opt;
    opt.chapter = "SP01b";
    opt.language = "FRA";
    opt.root = data;
    opt.stage = stage;
    std::string why;
    if (!session.boot(opt, why) || !session.start(why) || !session.advance_to_playable_start(why)) throw std::runtime_error(why);
    auto& w = session.story().scene.world;
    auto& kismet = *w.kismet();
    kismet.set_trace(true);
    auto* pc = w.local_player()->controller();
    auto* pawn = w.get_object(pc, "Pawn");
    Object* sequence = nullptr;
    for (auto* o : w.linker().objects())
        if (o && o->cls == w.linker().find_class("Engine.Sequence") && o->props && !sequence) sequence = o;
    CHECK(pawn && sequence);
    struct Row { const char* type; Object* receiver; };
    for (const Row& row : {Row{"TdGame.SeqAct_TdDisableReactionTime", pawn}, Row{"TdGame.SeqAct_TdEnableReactionTime", pawn},
                           Row{"TdGame.SeqAct_TdPauseTimer", pawn}, Row{"TdGame.SeqAct_TdFallOnBack", pawn},
                           Row{"Engine.SeqAct_ForceFeedback", pc}, Row{"TdGame.SeqAct_TdPlayerFail", pc}}) {
        auto* op = w.new_subobject(w.linker().find_class(row.type), sequence);
        w.set_object(op, "ParentSequence", sequence);
        auto& targets = *reinterpret_cast<ScriptArray*>(op->props + w.prop_of(op, "Targets")->offset);
        array_resize(targets, 1, sizeof(Object*));
        std::memcpy(targets.data, &pawn, sizeof pawn);
        const size_t from = kismet.trace_lines().size();
        CHECK(kismet.activate_input(op, 0));
        const auto n = runs(kismet, from, handler_of(op), row.receiver);
        std::printf("    %s on %s: %zu\n", row.type, row.receiver->cls->path().c_str(), n);
        CHECK_EQ(n, size_t(1));
    }
    // The locks of the input are counters, so the number of runs shows. With a HUD, and the player on the link as in
    // the maps, the handler once ran twice.
    const auto input = [&](const char* type) {
        auto* op = w.new_subobject(w.linker().find_class(type), sequence);
        w.set_object(op, "ParentSequence", sequence);
        if (w.prop_of(op, "bSetCinematicMode")) w.set_bool(op, "bSetCinematicMode", false);
        auto* her = w.new_subobject(w.linker().find_class("Engine.SeqVar_Object"), sequence);
        w.set_object(her, "ObjValue", w.get_object(w.local_player()->controller(), "Pawn"));
        auto link = apt::property(op, "VariableLinks").element(0).field("LinkedVariables");
        CHECK(link.data != nullptr);
        if (!link.data) return;
        auto& vars = *reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(static_cast<const uint8_t*>(link.data)));
        array_resize(vars, 1, sizeof(Object*));
        std::memcpy(vars.data, &her, sizeof her);
        CHECK(kismet.activate_input(op, 0));
    };
    w.set_bool(pc, "bCinematicMode", false);
    for (const char* lock : {"bIgnoreMoveInput", "bIgnoreButtonInput"}) w.set_byte(pc, lock, 0);
    struct Step { const char* type; int buttons, move; };
    for (const Step& s : {Step{"TdGame.SeqAct_TdDisablePlayerInput", 1, 1}, Step{"TdGame.SeqAct_TdDisablePlayerInput", 2, 2},
                          Step{"TdGame.SeqAct_TdEnablePlayerInput", 1, 2}, Step{"TdGame.SeqAct_TdEnablePlayerInput", 0, 0},
                          Step{"TdGame.SeqAct_TdEnablePlayerInput", 0, 0}}) {
        input(s.type);
        const int buttons = w.get_byte(pc, "bIgnoreButtonInput"), move = w.get_byte(pc, "bIgnoreMoveInput");
        std::printf("    %s: buttons %d move %d\n", s.type, buttons, move);
        CHECK_EQ(buttons, s.buttons);
        CHECK_EQ(move, s.move);
    }
    // The panel of a level that loads opens and closes while a script holds her: she stays held once.
    const auto locks = [&](const char* when, int buttons, int move) {
        auto* now = w.local_player()->controller();
        std::printf("    %s: buttons %d move %d\n", when, w.get_byte(now, "bIgnoreButtonInput"), w.get_byte(now, "bIgnoreMoveInput"));
        CHECK_EQ(int(w.get_byte(now, "bIgnoreButtonInput")), buttons);
        CHECK_EQ(int(w.get_byte(now, "bIgnoreMoveInput")), move);
    };
    const auto panel = [&](bool open) {
        CHECK(w.event_parms(w.get_object(pc, "myHUD"), "NotifyDiskAccess", [&](Function* fn, uint8_t* parms) {
            auto* access = fn->find_prop(names().make("IsAccessing"));
            bool_set(access, parms + access->offset, open);
            parms[fn->find_prop(names().make("AccessType"))->offset] = 10;
        }));
    };
    input("TdGame.SeqAct_TdDisablePlayerInput");
    locks("one Disable", 1, 1);
    panel(true);
    locks("the panel of a load opens", 2, 2);
    panel(false);
    locks("the panel closes", 1, 1);
    // A checkpoint that is reached by a dead player does not count (TdCheckpoint.ShouldDoCheckpoint).
    Object* reach = nullptr;
    for (auto* o : w.linker().objects()) {
        if (!o || !o->cls || !o->props || o->cls->path() != "TdGame.SeqAct_TdCheckpoint" || o->package != w.world_info()->package) continue;
        for (auto* start : kismet.linked_object_values(o, "Checkpoint"))
            if (start && str_get(*reinterpret_cast<const ScriptArray*>(apt::property(start, "CheckpointName").data)) == "Avenue") reach = o;
    }
    CHECK(reach);
    const auto before = session.story().active_checkpoint();
    const auto health = [&](int32_t n) { std::memcpy(pawn->props + w.prop_of(pawn, "Health")->offset, &n, sizeof n); };
    health(0);
    CHECK(kismet.activate_input(reach, 0));
    std::printf("    checkpoint before %s, dead %s", before.c_str(), session.story().active_checkpoint().c_str());
    CHECK(session.story().active_checkpoint() == before);
    // A restart forgets what a script had locked: the opening of the checkpoint holds her as after any restart. Then the
    // same trigger counts.
    std::printf("\n");
    PadSample pad;
    pad.dt = 1.f / 30;
    const auto restart = [&] {
        CHECK(session.story().reload_last_checkpoint());
        for (int i = 0; i < 30; ++i) CHECK(session.story().tick(pad));
        CHECK(session.story().active_checkpoint() == before);
    };
    health(100);
    restart();
    auto* now = w.local_player()->controller();
    const int buttons = w.get_byte(now, "bIgnoreButtonInput"), move = w.get_byte(now, "bIgnoreMoveInput");
    input("TdGame.SeqAct_TdDisablePlayerInput");
    locks("one more Disable", buttons + 1, move + 1);
    restart();
    locks("restart", buttons, move);
    CHECK(kismet.activate_input(reach, 0));
    std::printf("    alive %s\n", session.story().active_checkpoint().c_str());
    CHECK(session.story().active_checkpoint() == "Avenue");
    for (const auto& e : w.event_errors()) std::printf("    error %s\n", e.first.c_str());
    CHECK(w.event_errors().empty());
}

// A restart in a lift ends what waits in the persistent level. The input of an action that waited goes with it, or the
// next activation of the action finds two. The Stop that the Reset of a Matinee has set stays: it ends the Matinee.
TEST(me_kismet_ended_work_leaves_no_input_behind) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        amrtest::skip("requires ME_SP01_DATA and ME_FLIGHT_STAGE");
        return;
    }
    vita::Sp01VitaSession session;
    vita::Sp01VitaOptions opt;
    opt.chapter = "SP01b";
    opt.language = "FRA";
    opt.root = data;
    opt.stage = stage;
    std::string why;
    if (!session.boot(opt, why) || !session.start(why) || !session.advance_to_playable_start(why)) throw std::runtime_error(why);
    auto& w = session.story().scene.world;
    auto& kismet = *w.kismet();
    const auto waits = [](Object* op, int pin) { return apt::property(op, "InputLinks").element(pin).field("bHasImpulse").flag(); };
    auto* persistent = w.world_info()->package;
    const auto first = [&](const char* type, bool here) {
        for (auto* o : w.linker().objects())
            if (o && o->props && o->cls == w.linker().find_class(type) && o->outer && o->outer->cls == w.linker().find_class("Engine.Sequence") &&
                (o->package == persistent) == here)
                return o;
        return static_cast<Object*>(nullptr);
    };
    auto *hide = first("Engine.SeqAct_ToggleHidden", true), *film = first("Engine.SeqAct_Interp", false);
    CHECK(hide && film);
    if (!hide || !film) return;
    // This chapter has no Matinee in its persistent level: one of another level counts as if it were there.
    auto* sequence = film->outer;
    auto* home = std::exchange(sequence->package, persistent);
    kismet.force_input(hide, 1);
    kismet.force_input(film, 0);
    CHECK(waits(hide, 1) && waits(film, 0) && !waits(film, 2));
    w.set_bool(film, "bActive", true);
    CHECK(w.event(film, "Reset"));
    CHECK(waits(film, 2));
    kismet.force_input(film, 2);  // it waits in the list as well
    kismet.end_persistent_work();
    sequence->package = home;
    CHECK(!waits(hide, 1));
    CHECK(!waits(film, 0));
    CHECK(waits(film, 2));
}
