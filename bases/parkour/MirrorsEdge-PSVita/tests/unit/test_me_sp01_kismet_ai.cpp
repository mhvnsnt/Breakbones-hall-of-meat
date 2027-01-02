// Real-data SP01 Kismet AI coverage: the cooked Edge_Pt2 factories must spawn
// possessed bots and the helicopter, and ticking the world must stay free of
// VM errors and missing natives. The test is gated on ME_SP01_DATA/STAGE like
// the other SP01 receipts; without retail data it passes vacuously.
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <random>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "vita/me_crowd_draw.h"
#include "automation/me_route.h"
#include "core/actor_collision.h"
#include "core/animtree.h"
#include "core/morph.h"
#include "pose_cost.h"
#include "core/crowd.h"
#include "core/field_row.h"
#include "core/kismet.h"
#include "core/me_ai.h"
#include "core/mesh.h"
#include "core/me_bot_motion.h"
#include "core/me_campaign.h"
#include "core/me_navigation.h"
#include "core/me_trace.h"
#include "core/me_parkour.h"
#include "core/me_path_fields.h"
#include "core/me_placement.h"
#include "core/me_ragdoll.h"
#include "core/me_rigid_body.h"
#include "core/me_sp01.h"
#include "core/movement.h"
#include "core/particle_source.h"
#include "core/script.h"
#include "core/skelmesh.h"
#include "core/natives_engine.h"
#include "core/test_switch.h"
#include "me_opening_locks.h"
#include "test.h"
#include "vita/me_sp01_vita.h"
#include "suite_fixture.h"
#include "core/me_force_field.h"
#include "loose_new_way.h"
#include "../../tools/hull_watch.h"

using namespace amr;

// The people of the streets are off in the game while nobody draws them. Each case of this program has them.
static amrtest::EachCase with_crowds([] { crowd_on = true; });

namespace {

int read_int_prop(World& w, Object* o, const char* name) {
    Property* p = w.prop_of(o, name);
    int v = 0;
    if (p && p->pk == PropKind::Int) std::memcpy(&v, o->props + p->offset, 4);
    return v;
}

int live_count(World& w, const char* type) {
    auto* cls = w.linker().find_class(type);
    if (!cls) return 0;
    int count = 0;
    for (auto* actor : w.actors())
        if (actor && actor->is_a(cls) && w.is_live(actor)) ++count;
    return count;
}

}  // namespace

TEST(me_sp01_playable_start_and_pause_reload) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    CHECK(data && stage);
    if (!data || !stage) return;
    const std::string root(stage);
    const auto levels = sp01::read_levels(root + "/zone0.levels");
    MeRuntime rt;
    sp01::boot(rt, data, root + "/plain", levels, "FRA");
    sp01::Session session(rt);
    session.prepare(levels, root);
    auto& hud = session.enable_hud(MeHudLanguage::FRA);
    const auto game = session.start();
    CHECK(game.error.empty());
    auto& w = session.scene.world;
    bool supers = false;
    session.set_action_observer([&](Object* node, int) {
        if (node && node->cls == rt.linker.find_class("TdGame.SeqAct_TdSupersMessage")) supers = true;
    });
    std::string why;
    if (!session.advance_to_playable_start(why)) throw std::runtime_error(why);
    auto pawn = [&] { return w.get_object(game.player_controller, "Pawn"); };
    auto* rooftop = pawn();
    CHECK(rooftop && rooftop != game.pawn);
    CHECK(session.active_checkpoint() == "After_Intro");
    CHECK(!session.scene.collision.level("Edge_Pt1_CS"));
    const auto pos = w.get_vec(rooftop, "Location");
    std::printf("    After_Intro %.2f %.2f %.2f\n", pos.x, pos.y, pos.z);
    CHECK(std::abs(pos.x - 19309.4f) < 1.f && std::abs(pos.y + 3009.49f) < 1.f);
    CHECK(std::abs(pos.z - 8520.f) < 5.f);
    PadSample pad;
    pad.dt = 1.f / 60;
    pad.ly = 0;
    for (int i = 0; i < 180; ++i) CHECK(session.tick(pad));
    CHECK(supers);
    CHECK(pawn() == rooftop);
    CHECK(w.get_vec(rooftop, "Location").x < pos.x - 100.f);
    for (const auto& e : w.event_errors()) std::printf("    error %s\n", e.first.c_str());
    for (const auto& n : w.vm().missing_natives()) std::printf("    missing %s\n", n.c_str());
    CHECK(session.press_hud(MeHudKey::Select) == MeHudAction::Objectives);
    CHECK(session.press_hud(MeHudKey::Circle) == MeHudAction::Resume);
    const auto key = names().make("XboxTypeS_A");
    CHECK(update_input_key_level(game.player_input, key, InputKeyEvent::Pressed));
    CHECK(session.press_hud(MeHudKey::Start) == MeHudAction::Pause);
    session.press_hud(MeHudKey::Down);
    CHECK(session.press_hud(MeHudKey::Cross) == MeHudAction::LastCheckpoint);
    CHECK(hud.state().menu == MeHudMenu::None);
    pad = {};
    pad.dt = 1.f / 60;
    // Half a second to white, the respawn time of 0.1 s, then the new pawn.
    for (int i = 0; i < 48 && (!pawn() || pawn() == rooftop); ++i) CHECK(session.tick(pad));
    CHECK(!input_key_is_down(game.player_input, key));
    CHECK(w.is_live(pawn()) && pawn() != rooftop);
    CHECK(std::abs(w.get_vec(pawn(), "Location").x - pos.x) < 1.f);
    CHECK(w.event_errors().empty());
    CHECK(w.vm().missing_natives().empty());
}

TEST(me_sp01_td_factories_spawn_possessed_bots_and_helicopter) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    CHECK(data && stage);
    if (!data || !stage) return;
    const std::string root(stage);
    const auto levels = sp01::read_levels(root + "/zone0.levels");
    MeRuntime rt;
    sp01::boot(rt, data, root + "/plain", levels, "FRA");
    sp01::Session session(rt);
    session.prepare(levels, root);
    const auto game = session.start();
    CHECK(game.error.empty());
    auto& w = session.scene.world;
    auto& k = *w.kismet();

    // The cooked Pt2 support sequence carries the SWAT/cop factories: 21
    // TdActorFactory actions plus one TdHelicopterFactory. All of them must
    // accept activation input 0 (the retail epilogue wiring).
    auto* base = w.linker().find_class("Engine.SeqAct_ActorFactory");
    auto* td_base = w.linker().find_class("TdGame.SeqAct_TdActorFactory");
    auto* heli_base = w.linker().find_class("TdGame.SeqAct_TdHelicopterFactory");
    CHECK(base && td_base && heli_base);
    int found = 0, td_found = 0, heli_found = 0, accepted = 0;
    PadSample pad;
    pad.dt = 1.f / 60;
    // A factory that recycles the officer of another one needs him ready.
    // Activated together, it finds nobody and makes a new one.
    for (bool recycle : {false, true}) {
        for (auto* seq : k.sequences()) {
            for (auto* node : k.sequence_objects(seq)) {
                if (!base || !node || !node->cls || !node->is_a(base) ||
                    k.variables_matching(node, nullptr, "RecycleBot 1").empty() == recycle) continue;
                ++found;
                if (td_base && node->is_a(td_base)) ++td_found;
                if (heli_base && node->is_a(heli_base)) ++heli_found;
                accepted += k.activate_input(node, 0) ? 1 : 0;
            }
        }
        for (int i = 0; i < 240; ++i) CHECK(session.tick(pad));
    }
    CHECK(found == 22);
    CHECK(td_found == 21);
    CHECK(heli_found == 1);
    CHECK(accepted == found);

    // Every spawned pair is a live pawn possessed by its AI controller, and
    // the pawn back-reference agrees.
    CHECK(!k.spawned().empty());
    int possessed = 0;
    for (const auto& pair : k.spawned()) {
        CHECK(pair.pawn && w.is_live(pair.pawn));
        if (!pair.pawn || !pair.controller) continue;
        if (w.get_object(pair.controller, "Pawn") == pair.pawn &&
            w.get_object(pair.pawn, "Controller") == pair.controller)
            ++possessed;
    }
    CHECK(possessed == int(k.spawned().size()));
    // 25 outputs, ten of them through a recycle link. A successful
    // recycle must preserve the existing pair. The first output of #8162
    // starts #8160 once more: no effect, its man is alive.
    CHECK_EQ(live_count(w, "TdGame.TdBotPawn"), 14);
    CHECK_EQ(live_count(w, "TdGame.TdAIController"), 14);
    CHECK(live_count(w, "TdGame.TdVehicle_Helicopter") >= 1);
    CHECK(live_count(w, "TdGame.TdAI_HeliController") >= 1);
    // A live actor is not a working one. Each native tick of the PC game that is missing here is
    // named once, with its address, whether the report starts before or after the first tick.
    const auto& gaps = w.native_gaps();
    CHECK(!gaps.count("TdVehicle_Helicopter.TickSpecial"));
    CHECK(!gaps.count("TdPawn.TickSpecial"));
    CHECK(!gaps.count("TdVehicle_Helicopter.moveToward"));
    std::vector<std::string> lines;
    w.report_native_gaps([&](const std::string& line) { lines.push_back(line); });
    CHECK_EQ(lines.size(), gaps.size());
    for (int i = 0; i < 30; ++i) CHECK(session.tick(pad));
    CHECK_EQ(lines.size(), gaps.size());
    w.report_native_gaps(nullptr);

    // The cooked Pt2 graphs wire AIMoveToActor actions; verify activation,
    // LatentActors tracking, and Input 1 ("Abort") cancellation.
    auto* move_base = w.linker().find_class("Engine.SeqAct_AIMoveToActor");
    CHECK(move_base);
    Object* move_node = nullptr;
    int moves = 0;
    for (auto* seq : k.sequences())
        for (auto* node : k.sequence_objects(seq))
            if (move_base && node && node->cls && node->is_a(move_base)) {
                if (!move_node) move_node = node;
                ++moves;
            }
    CHECK(moves >= 1);
    if (move_node) {
        CHECK(k.activate_input(move_node, 1));  // Abort input link
        CHECK(w.get_bool(move_node, "bAborted"));
        if (Property* lp = w.prop_of(move_node, "LatentActors"); lp && lp->pk == PropKind::Array) {
            const auto* arr = reinterpret_cast<const ScriptArray*>(move_node->props + lp->offset);
            CHECK(arr->num == 0);
        }
    }

    // Verify Engine.Pawn.IsValidEnemyTargetFor uses `self` as the target Pawn
    // and arg 0 as the querier's PlayerReplicationInfo (not a Pawn).
    Object* bot = nullptr;
    auto* bot_cls = w.linker().find_class("TdGame.TdBotPawn");
    for (const auto& pair : k.spawned())
        if (pair.pawn && bot_cls && pair.pawn->is_a(bot_cls)) {
            bot = pair.pawn;
            break;
        }
    CHECK(bot != nullptr && game.pawn != nullptr);
    if (bot && game.pawn) {
        // A cop's Player is its target pawn, not an Engine.Player. Passing
        // through a look-at volume must not advance the player's sequence.
        Object* look = nullptr;
        for (auto* seq : k.sequences())
            for (auto* o : k.sequence_objects(seq))
                if (o && o->package && o->package->name() == "Edge_LookAt" &&
                    o->export_index + 1 == 66) look = o;
        auto* ai = w.get_object(bot, "Controller");
        CHECK(look && ai && w.get_bool(look, "bPlayerOnly"));
        if (look && ai) {
            Object* volume = w.get_object(look, "Originator");
            CHECK(volume && volume->export_index + 1 == 81);
            auto* prior = w.get_object(ai, "Player");
            w.set_object(ai, "Player", game.pawn);
            CHECK(w.get_object(ai, "Player") == game.pawn);
            CHECK(k.touch_check(look, volume, game.pawn, true, true));
            CHECK(!k.touch_check(look, volume, bot, true, true));
            CHECK(!k.check_activate(look, volume, ai, nullptr, true));
            CHECK(!k.check_activate(look, volume, bot, nullptr, true));
            // The PC override on TdAIController also rejects a bot whose
            // inherited bIsPlayer bit is set. The human controller uses it.
            const bool saved = w.get_bool(ai, "bIsPlayer");
            w.set_bool(ai, "bIsPlayer", true);
            CHECK(!k.check_activate(look, volume, ai, nullptr, true));
            w.set_bool(ai, "bIsPlayer", saved);
            w.set_object(ai, "Player", prior);
            auto* human = w.get_object(game.pawn, "Controller");
            CHECK(human && w.get_bool(human, "bIsPlayer"));
            if (human) {
                CHECK(k.check_activate(look, volume, human, nullptr, true));
                auto* player = w.get_object(human, "Player");
                w.set_object(human, "Player", nullptr);
                CHECK(k.check_activate(look, volume, game.pawn, nullptr, true));
                w.set_object(human, "Player", player);
                w.set_bool(human, "bIsPlayer", false);
                CHECK(!k.check_activate(look, volume, game.pawn, nullptr, true));
                w.set_bool(human, "bIsPlayer", true);
            }
        }

        Object* player_pri = w.get_object(game.pawn, "PlayerReplicationInfo");
        if (!player_pri && w.local_player() && w.local_player()->controller())
            player_pri = w.get_object(w.local_player()->controller(), "PlayerReplicationInfo");
        Function* fn_valid = w.linker().find_function(bot->cls, names().make("IsValidEnemyTargetFor"));
        CHECK(fn_valid != nullptr);
        auto call_valid = [&](Object* target_pawn, Object* pri, bool no_pri_is_enemy) -> bool {
            std::vector<uint8_t> parms(size_t(fn_valid->props_size), 0);
            Property* ret_prop = nullptr;
            for (Property* p : fn_valid->own_props) {
                if (!(p->prop_flags & CPF_Parm)) continue;
                if (p->prop_flags & CPF_ReturnParm) {
                    ret_prop = p;
                    continue;
                }
                if (p->pk == PropKind::Object) std::memcpy(parms.data() + p->offset, &pri, sizeof pri);
                else if (p->pk == PropKind::Bool) bool_set(p, parms.data() + p->offset, no_pri_is_enemy);
            }
            rt.vm->call(target_pawn, fn_valid, parms.data(), true);
            return ret_prop && bool_get(ret_prop, parms.data() + ret_prop->offset);
        };
        if (fn_valid) {
            // Bot with player's PRI (and bNoPRIisEnemy=true when bot has no PRI) must be a valid enemy.
            CHECK(call_valid(bot, player_pri, true));
            CHECK(call_valid(bot, nullptr, true));
            CHECK(!call_valid(bot, nullptr, false));
            // Player pawn must not be a valid enemy target for its own PRI.
            if (player_pri) CHECK(!call_valid(game.pawn, player_pri, true));
        }
    }

    for (const auto& err : w.event_errors()) std::printf("    event-error %dx %s\n", err.second, err.first.c_str());
    for (const auto& miss : rt.vm->missing_natives()) std::printf("    missing-native %s\n", miss.c_str());
    CHECK(w.event_errors().empty());
    CHECK(rt.vm->missing_natives().empty());
}

namespace {

// The start of chapter 1 with the policemen factories of Edge_Pt2_Spt.
struct FactoryScene {
    MeRuntime rt;
    std::unique_ptr<sp01::Session> session;
    Object* player = nullptr;
    PadSample pad;

    static bool given() { return std::getenv("ME_SP01_DATA") && std::getenv("ME_SP01_STAGE"); }
    FactoryScene() {
        const std::string root(std::getenv("ME_SP01_STAGE"));
        const auto levels = sp01::read_levels(root + "/zone0.levels");
        sp01::boot(rt, std::getenv("ME_SP01_DATA"), root + "/plain", levels, "FRA");
        session = std::make_unique<sp01::Session>(rt);
        session->prepare(levels, root);
        const auto game = session->start();
        if (!game.error.empty()) throw std::runtime_error(game.error);
        player = game.pawn;
        pad.dt = 1.f / 30;
    }
    World& world() { return session->scene.world; }
    Object* node(int id) {
        for (auto* o : world().linker().objects())
            if (o && o->export_index + 1 == id && o->package && o->package->name() == "Edge_Pt2_Spt") return o;
        throw std::runtime_error("missing factory node");
    }
    Object* spawn(int action, int variable) {
        CHECK(world().kismet()->activate_input(node(action), 0));
        for (int i = 0; i < 34 && !world().get_object(node(variable), "ObjValue"); ++i) CHECK(session->tick(pad));
        auto* pawn = world().get_object(node(variable), "ObjValue");
        if (!pawn) throw std::runtime_error("no pawn from the factory");
        return pawn;
    }
};

}  // namespace

// The factory builds the text of its trace only for a reader. With a reader every line is there.
TEST(me_sp01_factory_trace_has_its_text_only_for_a_reader) {
    if (!FactoryScene::given()) return;
    FactoryScene scene;
    auto& w = scene.world();
    auto& k = *w.kismet();
    k.set_trace(false);
    CHECK(w.get_object(scene.spawn(8162, 8449), "Controller"));
    CHECK(k.trace_lines().empty());

    k.set_trace(true);
    auto* pawn = scene.spawn(8158, 8410);
    k.set_trace(false);
    const size_t lines = k.trace_lines().size();
    auto* controller = w.get_object(pawn, "Controller");
    CHECK(controller);
    if (!controller) return;
    const std::string factory = " factory TdGame.SeqAct_TdActorFactory ";
    const auto has = [&](const std::string& start, const std::string& end) {
        return std::any_of(k.trace_lines().begin(), k.trace_lines().end(), [&](const auto& line) {
            const auto& text = line.second;
            const auto at = text.find(start);
            return text.rfind("f" + std::to_string(line.first) + " ", 0) == 0 && at != std::string::npos &&
                   text.find(end, at + start.size()) != std::string::npos;
        });
    };
    CHECK(has(" activate ", "SeqAct_TdActorFactory"));
    CHECK(has(factory, " spawn " + pawn->path() + " class " + pawn->cls->path() + " at ("));
    CHECK(has(factory, " controller " + controller->path() + " class " + controller->cls->path() +
                           " Possess " + pawn->path()));
    CHECK(has(factory, " SpawnedByKismet " + pawn->path()));
    CHECK(has(factory, " -> " + scene.node(8410)->path()));
    CHECK(has(" spawned " + pawn->path() + " class ", " Controller " + controller->path()));
    CHECK(has(" out ", "SeqAct_TdActorFactory"));

    for (int i = 0; i < 3; ++i) CHECK(scene.session->tick(scene.pad));
    CHECK_EQ(k.trace_lines().size(), lines);
}

// A script that asks for one bone composes its ancestors only. Every bone of every mesh must have
// the bytes that the whole pose gives, whatever the mesh hangs on.
TEST(me_sp01_one_bone_has_the_bytes_of_the_whole_pose) {
    if (!FactoryScene::given()) return;
    FactoryScene scene;
    auto& w = scene.world();
    auto* cop = scene.spawn(8162, 8449);
    size_t bones = 0, chains = 0;
    const auto same = [&](Object* component) {
        auto* tree = component ? animtree_runtime(w, component) : nullptr;
        if (!tree) throw std::runtime_error("a mesh without a tree");
        AnimTreeRuntime::BoneMatrices full;
        // The first question may be the one that builds a waiting pose.
        std::vector<Mat4> alone{tree->bone_matrix(0)};
        if (!tree->bone_matrices(full)) throw std::runtime_error("a mesh without a pose");
        const int count = int(full.remap ? size_t(full.remap->num) : full.pose->size());
        std::vector<Mat4> whole(static_cast<size_t>(count));
        for (int i = 0; i < count; ++i) CHECK(full.get(i, whole[size_t(i)]));
        for (int i = 1; i < count; ++i) alone.push_back(tree->bone_matrix(i));
        for (int i = 0; i < count; ++i) CHECK(!std::memcmp(alone[size_t(i)].m, whole[size_t(i)].m, sizeof whole[0].m));
        AnimTreeRuntime::BoneMatrices chain;
        CHECK(tree->bone_matrices(chain, true));
        chains += chain.skeleton != nullptr;
        bones += size_t(count);
        return whole;
    };
    const auto differs = [](const std::vector<Mat4>& a, const std::vector<Mat4>& b) {
        return a.size() != b.size() || std::memcmp(a.data(), b.data(), a.size() * sizeof a[0]) != 0;
    };
    auto* body = w.get_object(cop, "Mesh3p");
    auto* first_person = w.get_object(scene.player, "Mesh1p");
    auto* third_person = w.get_object(scene.player, "Mesh3p");
    const auto plain = same(body);
    same(first_person);
    same(third_person);
    CHECK_EQ(chains, 3u);

    // A scaled mesh on a scaled, moved and turned pawn.
    w.set_float(body, "Scale", 1.25f);
    w.set_vec(body, "Scale3D", {.9f, 1.1f, 1.3f});
    w.set_vec(body, "Translation", {3.f, -5.f, 7.f});
    w.set_rot(body, "Rotation", {1200, -3400, 560});
    w.set_float(cop, "DrawScale", .8f);
    w.set_vec(cop, "DrawScale3D", {1.2f, .7f, 1.05f});
    w.set_vec(cop, "PrePivot", {1.f, 2.f, -4.f});
    w.set_rot(cop, "Rotation", {-800, 21000, 330});
    CHECK(differs(same(body), plain));

    // Controllers that hold a bone in place, at full strength.
    auto* tree = animtree_runtime(w, body);
    const auto before = same(body);
    int held = 0;
    for (auto* o : w.linker().objects()) {
        if (!o || !o->cls || !o->props || !o->is_a(w.linker().find_class("Engine.SkelControlBase"))) continue;
        const Name name = w.get_name(o, "ControlName");
        if (!name.none() && tree->find_skel_control(name) && tree->set_control_strength(tree->find_skel_control(name), 1.f, 0.f)) ++held;
    }
    CHECK(held > 0);
    CHECK(scene.session->tick(scene.pad));
    CHECK(differs(same(body), before));

    // A mesh on a socket follows it: the whole pose of the parent is read there.
    const auto on_player = same(third_person);
    w.set_skeletal_attachment(third_person, body, names().make("RightWeapon"));
    const auto attached = same(third_person);
    CHECK(differs(attached, on_player));
    w.set_skeletal_attachment(third_person, nullptr);

    // A mesh that borrows the bones of another one through a map.
    auto* map = w.prop_of(third_person, "ParentBoneMap");
    CHECK(map != nullptr);
    if (map) {
        auto& entries = *reinterpret_cast<ScriptArray*>(third_person->props + map->offset);
        const auto kept = entries;
        entries = {};
        array_resize(entries, 3, sizeof(int32_t));
        const int32_t rows[] = {7, 0, 12};
        std::memcpy(entries.data, rows, sizeof rows);
        w.set_object(third_person, "ParentAnimComponent", body);
        CHECK_EQ(same(third_person).size(), 3u);
        w.set_object(third_person, "ParentAnimComponent", nullptr);
        array_free(entries);
        entries = kept;
    }
    std::printf("    one bone: %u bones, %u meshes by their chain\n", unsigned(bones), unsigned(chains));
}

// The first tick of the chapter starts the intro, which hangs her on a helicopter (0x00d1d770 puts her on its bone). A test of
// the roof plays without it.
static void without_intro(World& w) {
    for (auto* seq : w.kismet()->sequences())
        for (auto* op : w.kismet()->sequence_objects(seq))
            if (op && apt::is_a(op, "SeqEvent_RemoteEvent") && w.get_name(op, "EventName") == names().make("IntroCS")) w.set_bool(op, "bEnabled", false);
}

TEST(me_sp01_td_factory_reuses_pawn_controller_and_inventory) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    CHECK(data && stage);
    if (!data || !stage) return;
    const std::string root(stage);
    const auto levels = sp01::read_levels(root + "/zone0.levels");
    MeRuntime rt;
    sp01::boot(rt, data, root + "/plain", levels, "FRA");
    sp01::Session session(rt);
    session.prepare(levels, root);
    const auto game = session.start();
    CHECK(game.error.empty());
    auto& w = session.scene.world;
    auto& k = *w.kismet();
    without_intro(w);
    auto node = [&](int id) -> Object* {
        for (auto* o : w.linker().objects())
            if (o && o->export_index + 1 == id && o->package && o->package->name() == "Edge_Pt2_Spt")
                return o;
        return nullptr;
    };
    auto output = [&](int id) { return w.get_object(node(id), "ObjValue"); };
    auto spawn = [&](int action, int dst) {
        auto* factory = node(action);
        CHECK(factory && k.activate_input(factory, 0));
        PadSample pad;
        pad.dt = 1.f / 30;
        for (int i = 0; i < 34 && !output(dst); ++i) CHECK(session.tick(pad));  // two setups of eleven ticks
        auto* actor = output(dst);
        CHECK(actor && w.is_live(actor));
        return actor;
    };
    // #8162's first output activates #8160. Wait for the second
    // publication so each of the two sources is spawned exactly once.
    auto* a = spawn(8162, 8449);
    auto* b = output(8463);
    CHECK(b && w.is_live(b));
    if (!a || !b) return;
    auto* ctrl = w.get_object(a, "Controller");
    auto* manager = w.get_object(ctrl, "AIManager");
    auto* team = w.get_object(ctrl, "Team");
    auto* weapon = w.get_object(a, "Weapon");
    auto* inventory = w.get_object(a, "InvManager");
    auto* tmpl = w.get_object(ctrl, "myTemplate");
    CHECK(ctrl && manager && team && weapon && inventory && tmpl);
    CHECK(w.get_object(team, "Leader") == ctrl);
    auto count = [](Object* o, const char* name) { return apt::property(o, name).array().num; };
    const int num = count(manager, "AIControllers");
    CHECK_EQ(num, count(manager, "PathfindingData"));
    CHECK(num >= 2);
    const size_t pairs = k.spawned().size();
    PadSample pad;
    pad.dt = 1.f / 30;
    for (int i = 0; i < 3; ++i) CHECK(session.tick(pad));
    auto* before = node(7695);
    CHECK(before && w.get_object(a, "Anchor") == before && w.get_object(before, "AnchoredPawn") == a);
    CHECK_EQ(read_int_prop(w, a, "LastAnchorNetworkId"), 131078);
    CHECK(spawn(8168, 8415) == a);
    // At once: the scene has no floor there, and a man who falls can trip and leave the place.
    CHECK(std::fabs(w.get_vec(a, "Location").x + 19568.f) < 1.f);
    for (int i = 0; i < 3; ++i) CHECK(session.tick(pad));
    auto* after = node(7656);
    CHECK(!w.get_object(before, "AnchoredPawn") && w.get_float(before, "LastAnchoredPawnTime") > 0.f);
    CHECK(after && w.get_object(a, "Anchor") == after && w.get_object(after, "AnchoredPawn") == a);
    CHECK_EQ(read_int_prop(w, a, "LastAnchorNetworkId"), 65537);
    CHECK(w.get_object(a, "LastAnchor") == after && w.get_float(a, "LastValidAnchorTime") > 0.f);
    CHECK(w.get_object(manager, "PlayerNavigationPoint"));
    CHECK(w.get_object(manager, "CurrentNavPointToCheck"));
    CHECK(!output(8449));
    CHECK(output(8463) == b);
    CHECK_EQ(k.spawned().size(), pairs);
    CHECK(w.get_object(a, "Controller") == ctrl && w.get_object(ctrl, "Pawn") == a);
    CHECK(w.get_object(a, "Weapon") == weapon && w.get_object(a, "InvManager") == inventory);
    CHECK(w.get_object(ctrl, "myTemplate") == tmpl);
    CHECK_EQ(count(manager, "AIControllers"), num);
    CHECK_EQ(count(manager, "PathfindingData"), num);
    // A man who goes to another factory counts as dead here. He was the only one, so the action has
    // ended and cleared its counts.
    CHECK(!w.get_bool(node(8160), "bIsSpawning"));
    CHECK_EQ(read_int_prop(w, node(8160), "DeathCount"), 0);
    CHECK_EQ(read_int_prop(w, node(8168), "DeathCount"), 0);
    CHECK_EQ(count(team, "Members"), 0);
    CHECK(!w.get_object(team, "Leader"));
    auto* new_team = w.get_object(ctrl, "Team");
    CHECK(new_team && new_team != team && new_team == w.get_object(node(8168), "Team"));
    CHECK(w.get_object(new_team, "Leader") == ctrl);
    CHECK_EQ(count(new_team, "Members"), 1);

    // A scripted controller can release its point without losing the
    // last valid anchor. PreSuperTick must leave it alone until release.
    w.set_bool(ctrl, "scriptingActivated", true);
    CHECK(w.call_with_object(a, names().make("SetAnchor"), nullptr, "SetAnchor"));
    CHECK(session.tick(pad));
    CHECK(!w.get_object(a, "Anchor") && !w.get_object(after, "AnchoredPawn"));
    CHECK(w.get_object(a, "LastAnchor") == after);
    w.set_bool(ctrl, "scriptingActivated", false);
    CHECK(session.tick(pad));
    CHECK(w.get_object(a, "Anchor") == after);

    // RecycleBot's dead branch restores health without a second death
    // callback. A health check in the native candidate filter would skip it.
    auto* health = w.prop_of(b, "Health");
    CHECK(health && health->pk == PropKind::Int);
    if (!health || health->pk != PropKind::Int) return;
    const int zero = 0;
    std::memcpy(b->props + health->offset, &zero, sizeof zero);
    CHECK(spawn(8166, 8437) == b);
    CHECK(!output(8463));
    CHECK_EQ(read_int_prop(w, b, "Health"), 100);
    CHECK_EQ(read_int_prop(w, node(8162), "DeathCount"), 0);
    CHECK_EQ(k.spawned().size(), pairs);
    CHECK_EQ(count(manager, "AIControllers"), num);
    CHECK_EQ(count(manager, "PathfindingData"), num);

    // #8158 requests PatrolCop, but #8160's pawn uses PatrolCop2.
    // Even a rejected link is consumed. Its source must remain unchanged.
    w.set_object(node(8521), "ObjValue", a);
    auto* replacement = spawn(8158, 8410);
    CHECK(replacement && replacement != a && replacement != b);
    CHECK(!output(8521));
    CHECK_EQ(k.spawned().size(), pairs + 1);
    CHECK(w.get_object(a, "Controller") == ctrl && w.get_object(ctrl, "Team") == new_team);
    CHECK_EQ(read_int_prop(w, node(8168), "DeathCount"), 0);

    // Check membership and succession through the same natives used by
    // the factories.
    auto* second = w.get_object(b, "Controller");
    auto* third = w.get_object(replacement, "Controller");
    CHECK(second && third);
    if (!second || !third || !new_team) return;
    auto change = [&](const char* action, Object* member) {
        CHECK(w.call_with_object(new_team, names().make(action), member, action));
    };
    change("AddMember", second);
    change("AddMember", third);
    CHECK_EQ(count(new_team, "Members"), 3);
    // A second add tells him again (0x0122cb10), and OnNewTeam of the script first takes him out of the team he has.
    change("AddMember", second);
    CHECK_EQ(count(new_team, "Members"), 2);
    change("RemoveMember", second);
    CHECK_EQ(count(new_team, "Members"), 2);
    CHECK(w.get_object(new_team, "Leader") == ctrl);
    change("RemoveMember", ctrl);
    CHECK(w.get_object(new_team, "Leader") == third);
    change("RemoveMember", third);
    CHECK_EQ(count(new_team, "Members"), 0);
    CHECK(!w.get_object(new_team, "Leader") && !w.get_object(new_team, "Enemy"));
    for (const auto& err : w.event_errors()) std::printf("    event-error %dx %s\n", err.second, err.first.c_str());
    for (const auto& miss : rt.vm->missing_natives()) std::printf("    missing-native %s\n", miss.c_str());
    CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
}

namespace {

// Exercise the same native entry points as the controller state code.
template<class Result, class Arg>
Result bot_query(World& w, Object* self, const char* name, Arg value) {
    Result out{};
    if (!w.event_parms(self, name, [&](Function* fn, uint8_t* args) {
        for (auto* p : fn->own_props) {
            if (!(p->prop_flags & CPF_Parm) || (p->prop_flags & CPF_ReturnParm)) continue;
            if (p->size() != sizeof value) throw std::runtime_error(name);
            std::memcpy(args + p->offset, &value, sizeof value);
            break;
        }
    }, [&](Function* fn, const uint8_t* args) {
        auto* p = fn->return_prop;
        if (!p || p->size() != sizeof out) throw std::runtime_error(name);
        std::memcpy(&out, args + p->offset, sizeof out);
    }, true)) throw std::runtime_error(name);
    return out;
}

// A new policeman is ready eleven ticks after his factory creates him.
constexpr int kSetup = 11;

void patrol_case(const std::function<void(World&, sp01::Session&, Object*)>& run) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) { amrtest::skip("needs ME_SP01_DATA and ME_SP01_STAGE"); return; }
    if (!data || !stage) throw std::runtime_error("SP01 data and stage must be paired");
    const std::string root(stage);
    const auto levels = sp01::read_levels(root + "/zone0.levels");
    MeRuntime rt;
    sp01::boot(rt, data, root + "/plain", levels, "FRA");
    sp01::Session session(rt);
    session.prepare(levels, root);
    const auto game = session.start();
    CHECK(game.error.empty());
    auto& w = session.scene.world;
    run(w, session, game.pawn);
    for (const auto& err : w.event_errors()) std::printf("    event-error %dx %s\n", err.second, err.first.c_str());
    for (const auto& miss : rt.vm->missing_natives()) std::printf("    missing-native %s\n", miss.c_str());
    CHECK(w.event_errors().empty());
    CHECK(rt.vm->missing_natives().empty());
}

Object* pt2(World& w, int id) {
    for (auto* o : w.linker().objects())
        if (o && o->export_index + 1 == id && o->package && o->package->name() == "Edge_Pt2_Spt")
            return o;
    throw std::runtime_error("missing SP01 Pt2 object #" + std::to_string(id));
}

// These tests fire the Pt2 factories directly, bypassing Edge_p #1278.
// The zone-zero script package alone has no floor at either spawn. The
// bot inherits 012BEF70 and probes 37 UU at 012BFC5E even during move 45.
void stream_factory_floor(sp01::Session& session) {
    auto& stream = *session.streaming;
    CHECK(stream.request("Edge_Pt2", true));
    stream.tick(0);
    stream.flush_checkpoint();
    stream.tick(0);
    CHECK(stream.level_visible("Edge_Pt2"));
    for (Vec3 spawn : {Vec3{-22810, 2242, 7678}, Vec3{-14634, -3374, 6588}}) {
        SweepHit floor{};
        CHECK(session.scene.collision.sweep_cylinder(
            spawn, {spawn.x, spawn.y, spawn.z - 37.f}, 30.f, 90.f, &floor));
        CHECK(floor.time < 1.f && floor.normal.z > .99f);
    }
}

void patrol_ticks(sp01::Session& s, int count) {
    PadSample pad;
    pad.dt = 1.f / 30.f;
    for (int i = 0; i < count; ++i) CHECK(s.tick(pad));
}

}  // namespace

// Nobody plays it: the next update ends it (0x012596a1), and the report of the gaps does not name it.
TEST(me_campaign_animation_without_a_guard_ends) {
    patrol_case([](World& w, sp01::Session& s, Object*) {
        auto* seq = w.get_object(pt2(w, 8169), "ParentSequence");
        auto* action = w.new_subobject(w.linker().find_class("TdGame.SeqAct_TdAIPlayAnimation"), seq);
        if (!action) throw std::runtime_error("missing AI animation action");
        w.set_object(action, "ParentSequence", seq);
        auto& k = *w.kismet();
        CHECK(k.activate_input(action, 0));
        CHECK(w.get_bool(action, "bActive"));
        patrol_ticks(s, 2);
        CHECK(!w.get_bool(action, "bActive"));
        for (const auto& [kind, reasons] : k.stops())
            for (const auto& reason : reasons)
                CHECK(kind != "TdGame.SeqAct_TdAIPlayAnimation" || reason.first.find("not simulated") == std::string::npos);
    });
}

TEST(me_sp01_targeting_uses_visible_list_pawn_and_camera_frames) {
    patrol_case([](World& w, sp01::Session& s, Object* player) {
        auto* pc = w.get_object(player, "Controller");
        if (!pc) throw std::runtime_error("missing local controller");
        auto target = [&](const char* name, float range) {
            return bot_query<Object*>(w, pc, name, range);
        };
        // This pair of linked factories publishes two patrol cops.
        CHECK(w.kismet()->activate_input(pt2(w, 8162), 0));
        patrol_ticks(s, 12 + 2 * kSetup);
        // Use real enemies and actual list maintenance. Set the two visibility
        // bits explicitly to isolate scoring from this roof's line of sight.
        auto* a = w.get_object(pt2(w, 8449), "ObjValue");
        auto* b = w.get_object(pt2(w, 8463), "ObjValue");
        CHECK(a && b && a != b);
        if (!a || !b) return;
        const auto now = w.get_float(w.world_info(), "TimeSeconds");
        for (auto* other : {a, b}) w.set_float(other, "LastRenderTime", now);
        CHECK(w.event(pc, "MaintainEnemyList"));
        auto list = apt::property(pc, "LocalEnemies");
        CHECK_EQ(list.array().num, 2);
        if (list.array().num != 2) return;
        auto* first = list.element(0).field("Enemy").object();
        auto* second = list.element(1).field("Enemy").object();
        CHECK((first == a && second == b) || (first == b && second == a));
        auto visible = [&](int i, bool yes) {
            auto slot = list.element(i).field("bVisible");
            if (!slot.property || !slot.data) throw std::runtime_error("missing enemy visibility");
            bool_set(slot.property, const_cast<uint8_t*>(slot.data), yes);
        };
        const Vec3 origin = w.get_vec(player, "Location");
        auto place = [&](Object* enemy, float x, float y) {
            w.set_vec(enemy, "Location", {origin.x + x, origin.y + y, origin.z});
        };
        w.set_rot(pc, "Rotation", {0, 32768, 0});
        w.set_rot(player, "Rotation", {});
        place(first, 130, 0);
        place(second, 130, 0);
        visible(0, true);
        visible(1, true);
        CHECK(target("GetMeleeTarget", 100.f) == first);
        visible(0, false);
        CHECK(target("GetMeleeTarget", 100.f) == second);
        visible(1, false);
        CHECK(!target("GetMeleeTarget", 200.f));
        visible(0, true);
        place(first, -10, 0);
        CHECK(!target("GetMeleeTarget", 100.f));
        place(first, 0, 30);
        CHECK(!target("GetMeleeTarget", 100.f));
        place(first, 0, 0);
        CHECK(!target("GetMeleeTarget", 100.f));
        place(first, 530, 0);
        CHECK(!target("GetMeleeTarget", 100.f));
        place(first, 80, 0);
        place(second, 0, 60);
        visible(1, true);
        CHECK(target("GetMeleeTarget", 0.f) == nullptr);
        // An angled but closer opponent can still win the weighted score.
        place(second, 16, 8);
        CHECK(target("GetMeleeTarget", 100.f) == second);
        place(second, 0, 60);
        auto view = apt::property(w.get_object(pc, "PlayerCamera"), "CameraCache").field("POV");
        auto* loc = view.field("Location").data;
        auto* rot = view.field("Rotation").data;
        CHECK(loc && rot);
        if (!loc || !rot) return;
        Rot3 north{0, 16384, 0};
        std::memcpy(const_cast<uint8_t*>(loc), &origin, sizeof origin);
        std::memcpy(const_cast<uint8_t*>(rot), &north, sizeof north);
        CHECK(target("GetAATarget", 100.f) == second);
        CHECK(target("GetMeleeTarget", 100.f) == first);
        const Vec3 offset{origin.x, origin.y + 120.f, origin.z};
        std::memcpy(const_cast<uint8_t*>(loc), &offset, sizeof offset);
        CHECK(!target("GetAATarget", 100.f));
        CHECK(target("GetMeleeTarget", 100.f) == first);
    });
}

TEST(me_campaign_taser_selection) {
    patrol_case([](World& w, sp01::Session& s, Object* player) {
        for (int id : {8169, 8157, 8172, 8171}) CHECK(w.kismet()->activate_input(pt2(w, id), 0));
        patrol_ticks(s, 7 + kSetup);
        auto* bot = w.get_object(w.get_object(pt2(w, 8521), "ObjValue"), "Controller");
        auto* mgr = w.get_object(bot, "AIManager");
        auto* first = pt2(w, 7845);
        auto* second = pt2(w, 7850);
        if (!bot || !mgr) throw std::runtime_error("missing pursuit query fixture");
        const auto origin = w.get_vec(first, "Location");
        w.set_object(w.world_info(), "NavigationPointList", first);
        w.set_object(first, "nextNavigationPoint", second);
        w.set_object(second, "nextNavigationPoint", nullptr);
        w.set_vec(second, "Location", origin);
        w.set_float(w.world_info(), "TimeSeconds", 10.f);
        w.set_vec(mgr, "PlayerViewpointLocation",
                  {origin.x, origin.y, origin.z + 94.f - w.get_float(bot, "PlayerLookAtOffsetZ")});
        auto query = [&](float range, float height, bool expected, Object* target, bool reset = true) {
            if (reset) put_int(mgr->props + w.prop_of(mgr, "TaserSpotSearchesThisFrame")->offset, 0);
            CHECK(w.event_parms(mgr, "FindBestTaserSpot", [&](Function* fn, uint8_t* args) {
                auto arg = [&](const char* name, auto value) {
                    auto* p = fn->find_prop(names().make(name));
                    if (!p || p->size() != sizeof value) throw std::runtime_error(name);
                    std::memcpy(args + p->offset, &value, sizeof value);
                };
                arg("C", bot);
                arg("np", second);
                arg("Point", Vec3{origin.x, origin.y, origin.z - 10.f});
                arg("NetworkID", read_int_prop(w, first, "NetworkID"));
                arg("MaxDist", range);
                arg("MaxDistZ", height);
            }, [&](Function* fn, const uint8_t* args) {
                Object* point = nullptr;
                std::memcpy(&point, args + fn->find_prop(names().make("np"))->offset, sizeof point);
                CHECK(point == target);
                CHECK(bool_get(fn->return_prop, args + fn->return_prop->offset) == expected);
            }, true));
        };
        query(10, 11, false, nullptr);
        query(11, 10, false, nullptr);
        query(11, 11, true, first);
        query(11, 11, true, nullptr, false);
        w.set_object(bot, "Player", nullptr);
        query(11, 11, true, nullptr);
        CHECK_EQ(w.get_float(first, "IgnoreAsTaserSpotTimeStamp"), 10.f);
        w.set_object(bot, "Player", player);
        w.set_float(w.world_info(), "TimeSeconds", 13.f);
        query(11, 11, true, second);
        w.set_object(second, "AnchoredPawn", player);
        query(11, 11, false, nullptr);
        w.set_float(w.world_info(), "TimeSeconds", 13.01f);
        query(11, 11, true, first);

        // The pursuit state's fallback rejects a peer's goal and checks
        // horizontal separation even when that pawn is on a different floor.
        auto* peer = w.get_object(w.get_object(pt2(w, 8522), "ObjValue"), "Controller");
        auto closest = [&](float minimum_z) {
            Object* found = nullptr;
            CHECK(w.event_parms(bot, "GetNavpointClosestToPoint", [&](Function* fn, uint8_t* args) {
                const Vec3 point{origin.x, origin.y, origin.z - 10.f};
                auto arg = [&](const char* name) { return args + fn->find_prop(names().make(name))->offset; };
                std::memcpy(arg("Point"), &point, sizeof point);
                put_int(arg("NetworkID"), read_int_prop(w, first, "NetworkID"));
                put_float(arg("MaxDist"), 11.f);
                put_float(arg("MaxDistZ"), 11.f);
                put_float(arg("MinDistZ"), minimum_z);
            }, [&](Function* fn, const uint8_t* args) {
                std::memcpy(&found, args + fn->return_prop->offset, sizeof found);
            }, true));
            return found;
        };
        CHECK(closest(10.f) == nullptr);
        CHECK(closest(9.f) == first);
        w.set_object(peer, "MoveGoal", first);
        CHECK(closest(9.f) == nullptr);
        w.set_object(peer, "MoveGoal", nullptr);
        w.set_vec(w.get_object(peer, "Pawn"), "Location", {origin.x + 49.f, origin.y, origin.z + 300.f});
        CHECK(closest(9.f) == nullptr);
        w.set_vec(w.get_object(peer, "Pawn"), "Location", {origin.x + 50.f, origin.y, origin.z + 300.f});
        CHECK(closest(9.f) == first);
    });
}

TEST(me_sp01_bot_patrol_orders_and_visibility) {
    patrol_case([](World& w, sp01::Session& s, Object* player) {
        auto& k = *w.kismet();
        for (int id : {8169, 8157, 8172, 8171}) CHECK(k.activate_input(pt2(w, id), 0));
        patrol_ticks(s, 7 + kSetup);
        auto controller = [&](int id) {
            auto* p = w.get_object(pt2(w, id), "ObjValue");
            auto* c = w.get_object(p, "Controller");
            if (!c || !w.is_live(c)) throw std::runtime_error("missing patrol controller #" + std::to_string(id));
            return c;
        };
        auto* bot = controller(8521);
        auto* peer = controller(8522);
        auto* mgr = w.get_object(bot, "AIManager");
        auto* team = w.get_object(bot, "Team");
        CHECK(team && mgr && apt::property(team, "Members").array().num == 4);
        for (int i = 8521; i <= 8524; ++i) {
            auto* c = controller(i);
            CHECK(w.get_object(c, "Player") == player);
            CHECK(w.get_object(c, "Team") == team);
            CHECK(w.get_object(c, "CoverController") && w.get_object(c, "HeadFocus"));
            CHECK(w.get_object(c, "RealAimBot") && w.get_object(c, "PerfectAimBot"));
            CHECK(apt::property(w.get_object(c, "Interruptable"), "BoolStack").array().num > 0);
            CHECK(w.get_bool(c, "bHoldFire"));
        }
        CHECK(k.activate_input(pt2(w, 8173), 0));
        CHECK(k.activate_input(pt2(w, 8036), 0));
        CHECK(k.activate_input(pt2(w, 8019), 1));
        patrol_ticks(s, 10);
        CHECK(w.get_bool(bot, "bHoldFire"));
        CHECK(!w.get_bool(bot, "scriptingActivated"));
        CHECK(w.get_object(bot, "AimBot") == w.get_object(bot, "PerfectAimBot"));
        patrol_ticks(s, 15);
        for (int i = 8521; i <= 8524; ++i) CHECK(!w.get_bool(controller(i), "bHoldFire"));
        CHECK(k.activate_input(pt2(w, 8019), 0));
        CHECK(k.activate_input(pt2(w, 8173), 1));
        patrol_ticks(s, 3);
        CHECK(w.get_bool(bot, "bHoldFire"));
        CHECK(w.get_object(bot, "AimBot") == w.get_object(bot, "RealAimBot"));

        auto* limit = pt2(w, 10020);
        const auto v = w.get_vec(limit, "Location");
        auto contains = [&](Vec3 pos) { return bot_query<int32_t>(w, limit, "Contains", pos) != 0; };
        CHECK(contains({v.x, v.y, v.z + 256.f}));
        CHECK(!contains({v.x, v.y, v.z - 257.f}));
        CHECK(contains({v.x + 415.f, v.y, v.z}));
        CHECK(!contains({v.x + 416.f, v.y, v.z}));

        // The visibility list is directional. Reserving the first position
        // changes the selected point without changing the graph or player.
        auto* pawn = w.get_object(bot, "Pawn");
        w.set_vec(pawn, "Location", w.get_vec(pt2(w, 7717), "Location"));
        w.set_object(mgr, "PlayerNavigationPoint", pt2(w, 7801));
        auto best = [&] { return bot_query<Object*>(w, bot, "FindGoodFiringPosition", int32_t(131078)); };
        CHECK(best() == pt2(w, 7845));
        w.set_object(peer, "GoodFiringPosition", pt2(w, 7845));
        CHECK(best() == pt2(w, 7850));
        w.set_object(bot, "PathLimits", limit);
        CHECK(best() == nullptr);
        w.set_object(bot, "PathLimits", nullptr);
        w.set_bool(bot, "bForceFire", false);
        w.set_bool(bot, "EnemyVisible", true);
        w.set_float(bot, "EnemyDot", 1.f);
        w.set_float(bot, "EnemyDistance", 800.f);
        w.set_bool(pawn, "bCanFire", true);
        w.set_object(bot, "BlockingPawn", nullptr);
        w.set_float(bot, "CheckedBlockingPawnTimeStamp", w.get_float(w.world_info(), "TimeSeconds"));
        me_check_bot_fire(w, bot);
        CHECK(w.get_bool(bot, "bIsOkToFire") && w.get_bool(bot, "bHasLineOfFire"));
        CHECK(!w.get_bool(pawn, "bWantsToFire"));
        w.set_object(bot, "BlockingPawn", w.get_object(peer, "Pawn"));
        me_check_bot_fire(w, bot);
        CHECK(!w.get_bool(bot, "bIsOkToFire") && !w.get_bool(bot, "bHasLineOfFire"));
    });
}

TEST(me_patrol_trace_outstretched_hand) {
    patrol_case([](World& w, sp01::Session& s, Object* player) {
        CHECK(w.kismet()->activate_input(pt2(w, 8162), 0));
        patrol_ticks(s, 12 + 2 * kSetup);
        auto* pawn = w.get_object(pt2(w, 8449), "ObjValue");
        auto* mesh = w.get_object(pawn, "Mesh3p");
        auto* tree = mesh ? animtree_runtime(w, mesh) : nullptr;
        auto* slot = w.get_object(pawn, "CustomCannedNode3p");
        if (!tree || !slot || !player) throw std::runtime_error("missing patrol");
        auto* skeleton = w.get_object(mesh, "SkeletalMesh");
        const auto bodies = apt::property(w.get_object(mesh, "PhysicsAsset"), "BodySetup");
        const auto at = w.get_vec(pawn, "Location");
        for (auto clip : {"SnatchFwd3", "SnatchFwd2"}) {
            const float length = tree->play_custom_anim(slot, names().make(clip), 1, 0, -1, false, true, 0);
            CHECK(length > 1.6f);
            auto sample = [&](float t) {
                CHECK(tree->set_position(tree->custom_sequence(slot), t, false));
                tree->tick(0.f);
            };
            // Find the widest reach of either middle fingertip in this take.
            float widest = 0.f, time = 0.f;
            int item = -1;
            Vec3 tip{};
            for (int frame = 0; frame < length * 60.f; ++frame) {
                sample(frame / 60.f);
                for (int i : {6, 9}) {
                    Vec3 p{};
                    CHECK(tree->bone_transform(names().make(i == 6 ? "LeftHandMiddle3" : "RightHandMiddle3"),
                                               0, &p, nullptr));
                    const float x = p.x-at.x, y = p.y-at.y, z = p.z-at.z;
                    const float d = x*x + y*y + z*z;
                    if (d > widest) {
                        widest = d;
                        item = i;
                        time = frame / 60.f;
                        tip = p;
                    }
                }
            }
            if (item < 0) throw std::runtime_error("missing fingertip");
            sample(time);
            auto* setup = bodies.element(item).object();
            const auto hand = w.get_name(setup, "BoneName");
            const auto capsule = apt::property(setup, "AggGeom").field("SphylElems").element(0);
            const auto offset = capsule.field("TM").field("WPlane").as<Vec3>(PropKind::Struct);
            int index;
            if (!tree->find_bone_index(hand, &index)) throw std::runtime_error("missing hand");
            const auto center = mat4_point(tree->bone_matrix(index), offset);
            // Fingers have no separate body. Shoot through the fingertip
            // towards the hand capsule, starting beyond the fingers.
            const Vec3 from{2*tip.x-center.x, 2*tip.y-center.y, 2*tip.z-center.z};
            sample(time);
            CHECK(tree->trace_reach(pawn, skeleton) > 0.f);
            ActorLineTrace ray{player, ActorTraceTargets::Projectile};
            ray.flags = retail_script_trace_flags(true, true, 0, false);
            CollisionHit hit;
            CHECK(actor_trace(w, player, from, center, {}, false, &hit, &ray));
            CHECK(hit.actor == pawn && hit.component == mesh && hit.bone_name == hand);
            CHECK_EQ(hit.item, item);
        }
    });
}

namespace {

// The first patrol cop of the roof with another one beside him, both live and
// free of their orders, as the rules below find them in a fight.
void two_policemen(const std::function<void(World&, Object*, Object*, Object*)>& run) {
    patrol_case([&run](World& w, sp01::Session& s, Object* player) {
        CHECK(w.kismet()->activate_input(pt2(w, 8162), 0));
        patrol_ticks(s, 12 + 2 * kSetup);
        auto* a = w.get_object(pt2(w, 8449), "ObjValue");
        auto* b = w.get_object(pt2(w, 8463), "ObjValue");
        if (!a || !b || !w.get_object(a, "Controller") || !w.get_object(b, "Controller"))
            throw std::runtime_error("missing patrol cop");
        run(w, player, a, b);
    });
}

}  // namespace

// PC 01252040. A burst starts wide of the player and no bullet of it can hurt
// him until the offset has come down to the threshold of the template. It comes
// down only while the policeman sees him, at the rate of his distance.
TEST(me_sp01_bot_aim_closes_in_on_a_player_he_sees) {
    two_policemen([](World& w, Object* player, Object* pawn, Object*) {
        auto* bot = w.get_object(pawn, "Controller");
        auto* aim = w.get_object(bot, "RealAimBot");
        w.set_object(bot, "AimBot", aim);
        w.set_object(bot, "Enemy", player);
        w.set_object(bot, "myEnemy", player);
        w.set_float(bot, "Suppression", 0.f);
        w.set_byte(pawn, "FiringRange", 0);
        w.set_vec(player, "Velocity", {});
        w.set_byte(player, "AIAimOldMovementState", w.get_byte(player, "MovementState"));
        const auto wide = apt::property(w.get_object(bot, "myTemplate"), "HorizontalOffset_Max")
                              .field("Near").as<float>(PropKind::Float);
        w.set_float(aim, "BaseOffset", wide);
        auto misses = [&] {
            int32_t out = 0;
            CHECK(w.event_parms(aim, "ShouldMiss", {}, [&](Function* fn, const uint8_t* args) {
                out = bool_get(fn->return_prop, args + fn->return_prop->offset);
            }));
            return out != 0;
        };
        CHECK(misses());
        w.set_bool(bot, "EnemyVisible", false);
        for (int i = 0; i < 30; ++i) me_tick_bot_aim(w, bot, 1.f / 30.f);
        CHECK_EQ(w.get_float(aim, "BaseOffset"), wide);
        w.set_bool(bot, "EnemyVisible", true);
        int ticks = 0;
        while (misses() && ticks < 300) {
            me_tick_bot_aim(w, bot, 1.f / 30.f);
            ++ticks;
        }
        const float rate = w.get_float(aim, "ImprovementRate");
        std::printf("    from %.1f at %.1f per second: hits after %d ticks at %.2f\n", double(wide), double(rate),
                    ticks, double(w.get_float(aim, "BaseOffset")));
        CHECK(rate > 0.f && ticks > 0 && ticks < 300);
        CHECK_NEAR(w.get_float(aim, "BaseOffset"), wide - rate * float(ticks) / 30.f, .01f);
    });
}

// The spread of the shots and the distances of a fight, from random values in every field that they read. The rule is written
// here with the name of each field, so a field that the code takes for another one shows at once.
TEST(me_sp01_guard_ticks_read_the_named_fields) {
    two_policemen([](World& w, Object* player, Object* pawn, Object*) {
        auto* bot = w.get_object(pawn, "Controller");
        auto* aim = w.get_object(bot, "RealAimBot");
        auto* weapon = w.get_object(pawn, "Weapon");
        auto* move = apt::property(player, "Moves").element(1).object();
        if (!aim || !weapon || !move) throw std::runtime_error("no aim, weapon or move");
        w.set_object(bot, "AimBot", aim);
        w.set_object(bot, "myPawn", pawn);
        w.set_object(bot, "Pawn", pawn);
        w.set_object(bot, "myEnemy", player);
        w.set_object(pawn, "MyWeapon", weapon);
        w.set_object(weapon, "Owner", pawn);
        w.set_byte(player, "MovementState", 1);
        const auto widths = apt::property(w.get_object(bot, "myTemplate"), "HorizontalOffset_Max");
        uint32_t seed = 1;
        const auto pick = [&](uint32_t n) {
            seed = seed * 1664525u + 1013904223u;
            return (seed >> 16) % n;
        };
        const auto amount = [&](float least, float most) { return least + (most - least) * float(pick(4096)) / 4096.f; };
        const auto fill = [&](Object* o, std::initializer_list<const char*> names, float least, float most) {
            for (const char* name : names) w.set_float(o, name, amount(least, most));
        };
        const auto flip = [&](Object* o, const char* name) { const bool on = pick(2); w.set_bool(o, name, on); return on; };
        const auto near_enough = [](float a, float b) { return std::fabs(a - b) <= 1.e-3f * std::max(1.f, std::fabs(b)); };
        int wrong_spread = 0, wrong_range = 0;
        for (int round = 0; round < 3000; ++round) {
            fill(aim, {"BaseDispersion", "BaseOffset", "BaseYOffset"}, 0, 400);
            fill(aim, {"MinDispersion", "MinOffset", "MinYOffset"}, 0, 100);
            fill(aim, {"MaxDispersion", "MaxYOffset"}, 200, 300);
            fill(aim, {"ImprovementRate_Far", "ImprovementRate_Near", "ImprovementRate_Medium", "MoveTowardMultiplier",
                       "MoveSidewaysMultiplier", "MoveAwayMultiplier"}, .5f, 90);
            w.set_float(aim, "OverriddenImprovementRate", pick(4) ? 0.f : amount(1, 90));
            fill(move, {"AiAimPenalty", "AiAimOneShotPenalty"}, .1f, 60);
            w.set_float(bot, "Suppression", amount(-1, 3));
            const bool enemy = pick(8), sees = flip(bot, "EnemyVisible"), began = pick(2);
            w.set_object(bot, "Enemy", enemy ? player : nullptr);
            w.set_byte(player, "AIAimOldMovementState", began ? 2 : 1);
            const uint8_t reach = uint8_t(pick(3));
            w.set_byte(pawn, "FiringRange", reach);
            w.set_vec(player, "Velocity", {amount(-500, 500), amount(-500, 500), 0});

            const float dt = 1.f / 30.f;
            float dispersion = w.get_float(aim, "BaseDispersion"), offset = w.get_float(aim, "BaseOffset"),
                  height = w.get_float(aim, "BaseYOffset"), change = 0;
            if (enemy) {
                if (began) change = w.get_float(move, "AiAimOneShotPenalty");
                if (sees && !(w.get_float(bot, "Suppression") < 0)) {
                    float rate = w.get_float(aim, "OverriddenImprovementRate");
                    if (rate == 0) {
                        const Vec3 v = w.get_vec(player, "Velocity"), from = w.get_vec(player, "Location"), to = w.get_vec(pawn, "Location");
                        const float speed = std::hypot(v.x, v.y), x = to.x - from.x, y = to.y - from.y;
                        const float dot = (x*v.x + y*v.y) / (std::hypot(x, y) * std::max(speed, 1.f));
                        rate = w.get_float(aim, reach == 0 ? "ImprovementRate_Near" : reach == 1 ? "ImprovementRate_Medium" : "ImprovementRate_Far");
                        rate *= w.get_float(aim, speed <= 200 || dot >= .7f ? "MoveTowardMultiplier"
                                                 : dot > -.7f ? "MoveSidewaysMultiplier" : "MoveAwayMultiplier");
                        rate *= w.get_float(move, "AiAimPenalty");
                    }
                    change -= rate * dt;
                }
            }
            const auto within = [](float v, float least, float most) { return std::min(std::max(v, least), most); };
            dispersion = within(dispersion + change, w.get_float(aim, "MinDispersion"), w.get_float(aim, "MaxDispersion"));
            offset = within(offset + change, w.get_float(aim, "MinOffset"),
                            widths.field(reach == 0 ? "Near" : reach == 1 ? "Medium" : "Far").as<float>(PropKind::Float));
            height = within(height + change, w.get_float(aim, "MinYOffset"), w.get_float(aim, "MaxYOffset"));
            me_tick_bot_aim(w, bot, dt);
            wrong_spread += !near_enough(w.get_float(aim, "BaseDispersion"), dispersion) || !near_enough(w.get_float(aim, "BaseOffset"), offset) ||
                            !near_enough(w.get_float(aim, "BaseYOffset"), height);

            fill(weapon, {"CombatRange_Max", "CombatRange_Max_CHASE", "CombatRange_Preferred", "CombatRange_Preferred_CHASE"}, 100, 5000);
            fill(pawn, {"TemporaryCombatRange", "ForcedCombatRange_Max", "ForcedCombatRange_Preferred"}, 100, 5000);
            const bool brief = flip(pawn, "bUseTemporaryCombatRange"), force_most = flip(pawn, "bForceCombatRange_Max"),
                       force_wish = flip(pawn, "bForceCombatRange_Preferred"), walks = flip(pawn, "bIsWalking"), chase = flip(pawn, "bChaseAI");
            const uint8_t action = uint8_t(pick(3)), anger = uint8_t(pick(3));
            w.set_byte(bot, "CurrentAdvanceAction", action);
            w.set_byte(bot, "AggressionLevel", anger);
            float most = 999999, wish = 999999;
            if (anger < 2) {
                most = brief ? w.get_float(pawn, "TemporaryCombatRange") : force_most ? w.get_float(pawn, "ForcedCombatRange_Max")
                                         : w.get_float(weapon, chase ? "CombatRange_Max_CHASE" : "CombatRange_Max");
                wish = brief ? w.get_float(pawn, "TemporaryCombatRange") : force_wish ? w.get_float(pawn, "ForcedCombatRange_Preferred")
                                         : w.get_float(weapon, chase ? "CombatRange_Preferred_CHASE" : "CombatRange_Preferred");
                most += (anger ? 600.f : 0.f) + (walks ? 400.f : 0.f);
                wish += anger || action ? 400.f : 0.f;
            }
            w.event(bot, "UpdateCombatDistances");
            wrong_range += w.get_float(bot, "fMinCombatDistance") != (action == 2 ? 400.f : 250.f) ||
                           !near_enough(w.get_float(bot, "fMaxCombatDistance"), most) || !near_enough(w.get_float(bot, "fPreferredCombatDistance"), wish);
        }
        CHECK_EQ(wrong_spread, 0);
        CHECK_EQ(wrong_range, 0);
    });
}

// One test of a running move, from random values in the fields that it reads, once with the places of the fields and once
// with their names. The answer and all that the test wrote have to be the same. The last line is for a comparison with
// another program: the same rounds have the same sum there.
TEST(me_sp01_move_test_reads_the_named_fields) {
    patrol_case([](World& w, sp01::Session& s, Object* player) {
        CHECK(w.kismet()->activate_input(pt2(w, 8169), 0));
        patrol_ticks(s, 7 + kSetup);
        auto* pawn = w.get_object(pt2(w, 8521), "ObjValue");
        auto* bot = w.get_object(pawn, "Controller");
        if (!pawn || !bot) throw std::runtime_error("missing patrol bot");
        auto *start = pt2(w, 7717), *end = pt2(w, 7850);
        const auto from = w.get_vec(start, "Location");
        w.set_vec(pawn, "Location", from);
        w.set_byte(pawn, "MovementState", 1);
        w.set_byte(pawn, "Physics", 1);
        w.set_object(bot, "PathLimits", nullptr);
        me_set_bot_anchor(w, pawn, start);
        w.set_object(bot, "MoveGoal", end);
        auto* first = bot_query<Object*>(w, bot, "FindPathToward", end);
        const auto cache = apt::property(bot, "RouteCache");
        std::vector<Object*> route;
        for (int i = 0; i < cache.array().num; ++i) route.push_back(cache.element(i).object());
        CHECK(first && route.size() > 2);
        if (!first || route.size() <= 2) return;

        const auto poll_of = [&](const char* order, const char* argument, const void* value, size_t size, int id) {
            CHECK(w.event_parms(bot, order, [&](Function* fn, uint8_t* args) {
                std::memcpy(args + fn->find_prop(names().make(argument))->offset, value, size);
            }, {}, true));
            const auto* frame = w.vm().current_state_frame(bot);
            if (!frame || !frame->latent || frame->latent_id != id) throw std::runtime_error("missing move poll");
            return frame->latent;
        };
        const auto to_place = poll_of("MoveTo", "NewDestination", &from, sizeof from, 501);
        const auto to_node = poll_of("MoveToward", "NewTarget", &first, sizeof first, 503);
        auto* path = w.get_object(bot, "CurrentPath");
        if (!path) throw std::runtime_error("no link of the route");

        struct Number { const char* name; float least, most; };
        const Number his[] = {{"MaxStepHeight", 10, 60}, {"DestinationOffset", 0, 40}, {"AnimationWalkSpeed", 100, 200},
            {"AnimationRunSpeed", 300, 600}, {"StandToWalk", .1f, 1}, {"WalkToRun", .1f, 1}, {"RunToWalk", .1f, 1},
            {"SavedRotationTime", 0, .003f}, {"MaxJumpHeight", 20, 80}, {"MeleeRange", 20, 120}, {"WalkableFloorZ", .5f, .9f},
            {"VelocityMagnitude", 0, 600}, {"VelocityMagnitude2D", 0, 600}, {"AvgPhysicsTime", .01f, .05f}};
        const Number whole[] = {{"DeltaRotation", -9000, 9000}, {"MaxRotationSpeed", 200, 900}, {"DiffForMaxRotationSpeed", 500, 9000},
            {"MinRotationAcceleration", 1, 60}, {"MaxRotationAcceleration", 60, 400}, {"RotationSpeedDiffForMaxAcceleration", 50, 900},
            {"TurnFrictionTweak", 1, 90}, {"CurrentRotationSpeed", -900, 900}, {"MaxLookAhead", 50, 500}, {"AllowedYawError", 10, 9000}};
        // The last number: one round of how many has the flag set.
        struct Flag { const char* name; int one_of; };
        const Flag his_flags[] = {{"bIsWalking", 3}, {"bIsSlowWalking", 3}, {"bRunPastNode", 3}, {"bCanDoTakedownMoves", 40},
            {"bAIIgnoreMoveInput", 40}, {"bHasStoppedAtFinalGoal", 40}};
        const Flag flags[] = {{"bUseMomentum", 2}, {"bFirstDestination", 3}, {"bFirstMoveTowards", 4}, {"bIsWalkingToNode", 6},
            {"IsMovingToCover", 4}, {"HaltAfterMoveToGoal", 2}, {"bWaitForRotation", 12}, {"bMoveJustFinished", 40}, {"bLandingDone", 40},
            {"bClearFirstMoveTowards", 4}, {"bAdjusting", 8}, {"bPreparingMove", 40}, {"bSkipReachableTest", 2},
            {"bForceMoveTowardToReturn", 40}, {"bStopMoveToGoal", 3}};
        const char* const places[] = {"Velocity", "Acceleration", "DirectionOfMovement", "Location", "aimPos"};
        const char* const his_places[] = {"Destination", "StartingLocation", "MovePoint", "AdjustLoc"};
        const char* const node_flags[] = {"bIsSkippable", "bNeedsVelocityToTrigger", "bIsSpecialMove"};
        std::vector<std::vector<bool>> as_built;
        for (auto* n : route) {
            as_built.emplace_back();
            for (const char* name : node_flags) as_built.back().push_back(w.get_bool(n, name));
        }

        std::mt19937 rng;
        const auto pick = [&](int n) { return int(rng() % uint32_t(n)); };
        const auto amount = [&](float least, float most) { return least + (most - least) * float(pick(4096)) / 4096.f; };
        const auto near_to = [&](Vec3 at, float reach) {
            return Vec3{at.x + amount(-reach, reach), at.y + amount(-reach, reach), at.z};
        };
        const auto set_whole = [&](Object* o, const char* name, int32_t v) {
            const auto* p = w.prop_of(o, name);
            if (!p || p->pk != PropKind::Int) throw std::runtime_error(std::string("not a whole number: ") + name);
            std::memcpy(o->props + p->offset, &v, sizeof v);
        };
        // The answer, then what stands in the fields after the test.
        const auto test = [&](int round, bool slow) {
            rng.seed(uint32_t(round));
            const bool node = pick(4) != 0;
            const int count = pick(8) ? 1 + pick(int(route.size())) : 0;
            auto* target = node ? pick(12) ? count ? route[0] : end : player : nullptr;
            const auto goal = target ? w.get_vec(target, "Location") : near_to(from, 300);
            for (size_t i = 0; i < route.size(); ++i)
                for (size_t k = 0; k < std::size(node_flags); ++k)
                    w.set_bool(route[i], node_flags[k], i < 3 && pick(3) == 0 ? pick(2) != 0 : as_built[i][k]);
            auto& list = *reinterpret_cast<ScriptArray*>(bot->props + w.prop_of(bot, "RouteCache")->offset);
            array_resize(list, count, sizeof(Object*));
            std::copy(route.begin(), route.begin() + count, static_cast<Object**>(list.data));
            for (const auto& f : his) w.set_float(pawn, f.name, amount(f.least, f.most));
            for (const auto& f : whole) set_whole(pawn, f.name, int(amount(f.least, f.most)));
            for (const auto& f : his_flags) w.set_bool(pawn, f.name, pick(f.one_of) == 0);
            for (const auto& f : flags) w.set_bool(bot, f.name, pick(f.one_of) == 0);
            const auto now = w.get_float(w.world_info(), "TimeSeconds");
            w.set_float(pawn, "StartedRunningTimeStamp", now - amount(0, 1));
            w.set_float(pawn, "ThisTick", pick(20) ? 1.f / 30.f : 0.f);
            w.set_byte(pawn, "MovementState", uint8_t(pick(8) ? 1 : 16));
            w.set_byte(pawn, "CurrentWalkingState", uint8_t(pick(3) ? 4 : pick(4)));
            w.set_byte(pawn, "Physics", uint8_t(pick(20) ? 1 : 2));
            w.set_vec(pawn, "Location", near_to(goal, pick(2) ? 40.f : pick(2) ? 200.f : 900.f));
            const float speed = pick(4) ? amount(100, 600) : 0.f, way = amount(-3.2f, 3.2f);
            w.set_vec(pawn, "Velocity", {std::cos(way) * speed, std::sin(way) * speed, 0});
            w.set_vec(pawn, "DirectionOfMovement", {std::cos(way), std::sin(way), 0});
            w.set_vec(pawn, "Acceleration", {amount(-900, 900), amount(-900, 900), 0});
            w.set_vec(pawn, "aimPos", {});
            const int yaw = int(way * 10430.378f) + (pick(2) ? 0 : int(amount(-20000, 20000)));
            for (const char* name : {"Rotation", "DesiredRotation"}) w.set_rot(pawn, name, {0, yaw + int(amount(-400, 400)), 0});
            set_whole(pawn, "LegRotation", yaw);
            w.set_object(pawn, "Anchor", pick(5) ? start : nullptr);
            w.set_object(bot, "PawnFocus", pick(3) ? nullptr : player);
            w.set_object(bot, "CurrentPath", pick(4) ? path : nullptr);
            w.set_object(bot, "MoveGoal", pick(4) ? pick(2) ? end : target : nullptr);
            w.set_object(bot, "MoveTarget", target);
            w.set_object(bot, "OldMoveTarget", pick(4) ? nullptr : target);
            w.set_vec(bot, "Destination", goal);
            w.set_vec(bot, "MovePoint", pick(2) ? goal : near_to(goal, 300));
            w.set_vec(bot, "StartingLocation", near_to(goal, 600));
            w.set_vec(bot, "AdjustLoc", near_to(goal, 100));
            w.set_float(bot, "MoveTimer", pick(12) ? amount(0, 3) : -1.f);
            w.set_float(bot, "TimeSincePlayerLookedAtMe", amount(0, 3));
            set_whole(path, "CollisionRadius", int(amount(20, 200)));
            set_whole(path, "reachFlags", pick(3) ? 1 : 9);

            move_test_slow = slow;
            const bool done = (node ? to_node : to_place)(1.f / 30.f);
            std::vector<uint32_t> left{done};
            const auto keep = [&](const auto& v) {
                uint32_t words[(sizeof v + 3) / 4] = {};
                std::memcpy(words, &v, sizeof v);
                left.insert(left.end(), std::begin(words), std::end(words));
            };
            const auto which = [&](Object* o) {
                const auto at = std::find(route.begin(), route.end(), o);
                left.push_back(!o ? 0 : at != route.end() ? 10 + uint32_t(at - route.begin()) : o == start ? 1 : o == player ? 2 : 3);
            };
            for (const auto& f : his) keep(w.get_float(pawn, f.name));
            for (const auto& f : whole) keep(apt::property(pawn, f.name).as<int32_t>(PropKind::Int));
            for (const auto& f : his_flags) left.push_back(w.get_bool(pawn, f.name));
            for (const auto& f : flags) left.push_back(w.get_bool(bot, f.name));
            for (const char* name : places) keep(w.get_vec(pawn, name));
            for (const char* name : his_places) keep(w.get_vec(bot, name));
            for (const char* name : {"Rotation", "DesiredRotation"}) keep(w.get_rot(pawn, name));
            for (const char* name : {"MovementState", "CurrentWalkingState", "Physics"}) left.push_back(w.get_byte(pawn, name));
            keep(w.get_float(bot, "MoveTimer"));
            keep(w.get_float(pawn, "StartedRunningTimeStamp"));
            keep(apt::property(pawn, "LegRotation").as<int32_t>(PropKind::Int));
            which(w.get_object(pawn, "Anchor"));
            which(w.get_object(bot, "MoveTarget"));
            for (int i = 0; i < cache.array().num; ++i) which(cache.element(i).object());
            return left;
        };
        const bool before = move_test_slow;
        int wrong = 0, arrived = 0;
        uint64_t sum = 14695981039346656037ull;
        for (int round = 0; round < 4000; ++round) {
            const bool names_first = round & 1;
            const auto a = test(round, names_first), b = test(round, !names_first);
            if (a != b && ++wrong <= 3) {
                size_t i = 0;
                while (i < std::min(a.size(), b.size()) && a[i] == b[i]) ++i;
                std::printf("    round %d: value %zu differs, %08x and %08x\n", round, i, i < a.size() ? a[i] : 0, i < b.size() ? b[i] : 0);
            }
            arrived += int(a[0]);
            for (uint32_t v : a) sum = (sum ^ v) * 1099511628211ull;
        }
        move_test_slow = before;
        std::printf("    %d of 4000 moves done, sum %016llx\n", arrived, static_cast<unsigned long long>(sum));
        CHECK(arrived > 400 && arrived < 3600);
        CHECK_EQ(wrong, 0);
    });
}

// PC 011EA200. Losing the line of fire makes the next burst start wide again,
// and the direction of a suppression burst is flat: a player far below or above
// is still in front of him.
TEST(me_sp01_bot_fire_check_restarts_the_aim_and_suppresses_flat) {
    two_policemen([](World& w, Object*, Object* pawn, Object*) {
        auto* bot = w.get_object(pawn, "Controller");
        auto* kind = w.get_object(bot, "myTemplate");
        const float now = w.get_float(w.world_info(), "TimeSeconds");
        w.set_bool(bot, "bForceFire", false);
        w.set_bool(bot, "FireWeapon", false);
        w.set_float(bot, "KeepFiringTime", 0.f);
        w.set_float(bot, "EnemyNotVisibleTimeStamp", now - 1.f);
        w.set_float(bot, "CheckedBlockingPawnTimeStamp", now);
        w.set_object(bot, "BlockingPawn", nullptr);
        for (bool sees : {true, false}) {
            w.set_bool(bot, "EnemyVisible", sees);
            w.set_bool(bot, "bFirstShot", false);
            me_check_bot_fire(w, bot);
            CHECK_EQ(w.get_bool(bot, "bHasLineOfFire"), sees);
            CHECK_EQ(w.get_bool(bot, "bFirstShot"), !sees);
        }
        w.set_bool(kind, "CanUseSuppressionFire", true);
        w.set_float(kind, "SuppressionTime", 5.f);
        w.set_bool(bot, "FireWeapon", true);
        w.set_byte(bot, "WantedFocus", 2);
        w.set_float(bot, "EnemyDot", -1.f);
        w.set_rot(pawn, "Rotation", {});
        const auto at = w.get_vec(pawn, "Location");
        w.set_vec(bot, "LastActuallySeenLocation", {at.x + 100.f, at.y, at.z - 1000.f});
        me_check_bot_fire(w, bot);
        CHECK(w.get_bool(bot, "bIsWithinAttackAngle"));
        w.set_vec(bot, "LastActuallySeenLocation", {at.x - 100.f, at.y, at.z});
        me_check_bot_fire(w, bot);
        CHECK(!w.get_bool(bot, "bIsWithinAttackAngle"));
    });
}

// PC 011EA650: the policeman in front of him on the straight way, within twice
// his own radius of it, never the player and never one who runs ahead of him.
// PC 012333A0: he looks from 50 above his centre, 5 below it crouched.
TEST(me_sp01_bot_finds_the_policeman_in_his_way) {
    two_policemen([](World& w, Object* player, Object* pawn, Object* other) {
        auto* bot = w.get_object(pawn, "Controller");
        const auto at = w.get_vec(pawn, "Location");
        const Vec3 goal{at.x + 1000.f, at.y, at.z};
        auto blocked = [&](float seconds) {
            Object* out = nullptr;
            CHECK(w.event_parms(bot, "IsAIBlockingPath", [&](Function* fn, uint8_t* args) {
                std::memcpy(args + fn->own_props.at(0)->offset, &goal, sizeof goal);
                std::memcpy(args + fn->own_props.at(1)->offset, &seconds, sizeof seconds);
                const float usual = -1.f;  // what a script that leaves it out gets
                std::memcpy(args + fn->own_props.at(2)->offset, &usual, sizeof usual);
            }, [&](Function* fn, const uint8_t* args) {
                std::memcpy(&out, args + fn->return_prop->offset, sizeof out);
            }, true));
            return out;
        };
        const float reach = 2.f * w.get_float(w.get_object(pawn, "CylinderComponent"), "CollisionRadius");
        const float speed = w.get_float(pawn, "AnimationRunSpeed");
        w.set_bool(pawn, "bIsWalking", false);
        w.set_vec(pawn, "Velocity", {});  // the gait counts, not what he does now
        w.set_vec(other, "Velocity", {});
        w.set_vec(player, "Location", {at.x + 200.f, at.y, at.z});
        w.set_vec(other, "Location", {at.x + 400.f, at.y + reach - 1.f, at.z});
        std::printf("    within %.0f of the way, at %.0f a second\n", double(reach), double(speed));
        CHECK(blocked(0.f) == other);
        CHECK(blocked(400.f / speed + .1f) == other);
        CHECK(blocked(400.f / speed - .1f) == nullptr);
        w.set_vec(other, "Velocity", {speed / 2.f, 0.f, 0.f});
        CHECK(blocked(400.f / speed + .1f) == nullptr);
        w.set_vec(other, "Velocity", {});
        w.set_vec(other, "Location", {at.x + 400.f, at.y + reach + 1.f, at.z});
        CHECK(blocked(0.f) == nullptr);
        w.set_vec(other, "Location", {at.x - 50.f, at.y, at.z});
        CHECK(blocked(0.f) == nullptr);

        auto eyes = [&](bool crouched) { return bot_query<Vec3>(w, pawn, "GetViewpointLocation", int32_t(crouched)); };
        CHECK_NEAR(eyes(false).z, at.z + 50.f, .01f);
        CHECK_NEAR(eyes(true).z, at.z - 5.f, .01f);
    });
}

// foreach VisibleCollidingActors(class'Pawn', A, 2000, Loc): the loop leaves out who stands behind something and goes
// on to the next. The same loop of CollidingActors keeps them.
static std::vector<Object*> loop_seen;
static const uint8_t* loop_actor;

static std::vector<Object*> pawns_of_loop(World& w, Object* self, const char* name, Vec3 from) {
    auto& vm = const_cast<Vm&>(w.vm());
    auto* fn = vm.find_function(self, names().make(name));
    auto* body = vm.find_function(self, names().make("FlushPersistentDebugLines"));
    if (!fn || !vm.native_of(fn) || !body) throw std::runtime_error("no loop");
    auto* out = fn->find_prop(names().make("Actor"));
    std::vector<uint8_t> code, locals(size_t(fn->props_size) + 16);
    const auto raw = [&](const auto& x) {
        const auto at = code.size();
        code.resize(at + sizeof x);
        std::memcpy(code.data() + at, &x, sizeof x);
    };
    const auto ref = [&](uint8_t token, Object* o) {
        code.push_back(token);
        const auto at = code.size();
        code.resize(at + script_ptr_size(fn));
        std::memcpy(code.data() + at, &o->id, sizeof o->id);
    };
    ref(EX_ObjectConst, w.linker().find_class("Engine.Pawn"));
    ref(EX_LocalVariable, out);
    code.push_back(EX_FloatConst);
    raw(2000.f);
    code.push_back(EX_VectorConst);
    raw(from);
    code.push_back(EX_EndFunctionParms);
    const auto hole = code.size();
    raw(uint16_t(0));
    ref(EX_FinalFunction, body);
    code.push_back(EX_EndFunctionParms);
    code.push_back(EX_IteratorNext);
    const auto end = uint16_t(code.size());
    std::memcpy(code.data() + hole, &end, sizeof end);
    code.push_back(EX_IteratorPop);
    Frame frame{};
    frame.node = fn;
    frame.object = self;
    frame.code = code.data();
    frame.code_size = int32_t(code.size());
    frame.locals = locals.data();
    loop_seen.clear();
    loop_actor = locals.data() + out->offset;
    vm.native_of(fn)(vm, frame, self, nullptr);
    return loop_seen;
}

TEST(me_sp01_visible_actors_loop_leaves_out_who_is_hidden) {
    patrol_case([](World& w, sp01::Session& s, Object* player) {
        CHECK(w.kismet()->activate_input(pt2(w, 8162), 0));
        patrol_ticks(s, 12 + 2 * kSetup);
        auto* guard = w.get_object(pt2(w, 8449), "ObjValue");
        CHECK(guard && player);
        if (!guard || !player) return;
        CHECK(const_cast<Vm&>(w.vm()).register_native("Engine.Actor.FlushPersistentDebugLines", [](Vm& vm, Frame& f, Object*, uint8_t*) {
            vm.finish(f);
            Object* a = nullptr;
            std::memcpy(&a, loop_actor, sizeof a);
            loop_seen.push_back(a);
        }));
        Object* owner = nullptr;
        for (auto* a : w.actors())
            if (a && w.is_live(a) && w.get_bool(a, "bWorldGeometry") && w.get_bool(a, "bCollideActors")) { owner = a; break; }
        if (!owner) throw std::runtime_error("missing world geometry owner");
        // A small plate above the first that the loop gives hides him alone, and the loop goes on.
        const auto around = pawns_of_loop(w, player, "CollidingActors", w.get_vec(guard, "Location"));
        CHECK(around.size() > 1);
        if (around.size() < 2) return;
        guard = around.front();
        const auto place = w.get_vec(guard, "Location");
        const Vec3 from{place.x, place.y, place.z + 300.f};
        const auto has = [&](const std::vector<Object*>& all) { return std::count(all.begin(), all.end(), guard); };
        struct Restore {
            CollisionWorld* prev = collision_world();
            ~Restore() { set_collision_world(prev); }
        } restore;
        GeometryCollisionWorld open, wall;
        open.geometry.finalize();
        wall.geometry.add_box({place.x, place.y, place.z + 150.f}, {10, 10, 5}, owner, nullptr, CollisionSource::StaticMesh);
        wall.geometry.finalize();
        set_collision_world(&open);
        const auto all = pawns_of_loop(w, player, "CollidingActors", from);
        const auto clear = pawns_of_loop(w, player, "VisibleCollidingActors", from);
        std::printf("    pawns around: %zu, seen without a wall: %zu\n", all.size(), clear.size());
        CHECK_EQ(has(all), 1);
        CHECK(all.size() > 1 && all.front() == guard);
        CHECK(clear == all);
        set_collision_world(&wall);
        CHECK(pawns_of_loop(w, player, "CollidingActors", from) == all);
        auto rest = all;
        rest.erase(std::remove_if(rest.begin(), rest.end(), [&](Object* a) {
            return !colliding_actor_in_sight(w, player, a, nullptr, from, false);
        }), rest.end());
        const auto seen = pawns_of_loop(w, player, "VisibleCollidingActors", from);
        std::printf("    behind the wall: %zu\n", all.size() - seen.size());
        CHECK_EQ(has(seen), 0);
        CHECK(!seen.empty());
        CHECK(seen == rest);
    });
}

// Isolate the render/physics handoff from the paired attack and the AI.
// The preceding controller-driven case covers combat selection. Both
// takes must stay down after Custom_Canned has blended completely out.
static void disarmed_body_on_floor(CollisionSource source) {
    patrol_case([source](World& w, sp01::Session& s, Object*) {
        CHECK(w.kismet()->activate_input(pt2(w, 8162), 0));
        patrol_ticks(s, 12 + 2 * kSetup);
        auto* pawn = w.get_object(pt2(w, 8449), "ObjValue");
        auto* mesh = w.get_object(pawn, "Mesh3p");
        auto* tree = mesh ? animtree_runtime(w, mesh) : nullptr;
        auto* slot = w.get_object(pawn, "CustomCannedNode3p");
        auto* health = w.prop_of(pawn, "Health");
        CHECK(tree && slot && health);
        if (!tree || !slot || !health) return;
        auto set_hp = [&](int32_t hp) { std::memcpy(pawn->props + health->offset, &hp, sizeof hp); };
        // Without the level he fell from his spawn and stumbles (77).
        w.set_byte(pawn, "MovementState", 1);
        const auto start = w.get_vec(pawn, "Location");
        const auto floor = start.z - 90.f;
        GeometryCollisionWorld ground;
        // The world filter rejects ownerless static mesh groups.
        Object* owner = nullptr;
        for (auto* a : w.actors()) {
            if (a && w.get_bool(a, "bWorldGeometry") && w.get_bool(a, "bCollideActors") &&
                !w.get_bool(a, "bDeleteMe")) {
                owner = a;
                break;
            }
        }
        if (!owner) throw std::runtime_error("missing world geometry owner");
        if (source == CollisionSource::StaticMesh) {
            const Vec3 a{start.x - 500, start.y - 500, floor};
            const Vec3 b{start.x + 500, start.y - 500, floor};
            const Vec3 c{start.x + 500, start.y + 500, floor};
            const Vec3 d{start.x - 500, start.y + 500, floor};
            ground.geometry.add_triangle(a, b, c, owner, nullptr, source);
            ground.geometry.add_triangle(a, c, d, owner, nullptr, source);
        } else {
            // A synthetic group accepts complex rays. A BodySetup box does not.
            ground.geometry.add_box({start.x, start.y, floor - 5.f}, {500, 500, 5},
                                    owner, nullptr, source);
        }
        ground.geometry.finalize();
        struct Restore {
            CollisionWorld* prev = collision_world();
            ~Restore() { set_collision_world(prev); }
        } restore;
        set_collision_world(&ground);
        w.set_vec(pawn, "Velocity", {});
        auto sample = [&](const char* bone) {
            Vec3 p{};
            CHECK(tree->bone_transform(names().make(bone), 0, &p, nullptr));
            return p.z - floor;
        };
        std::vector<BoneXform> pose;
        auto tick = [&](float dt) {
            tree->tick(dt);
            CHECK(tree->render_bones(&pose));
        };
        for (auto hz : {30, 60}) {
            const float dt = 1.f / hz;
            const auto take = names().make(hz == 30 ? "SnatchFwd3" : "SnatchFwd2");
            const auto length = tree->play_custom_anim(slot, take, 1, 0, -1, false, true, 0);
            CHECK(length > 1.6f);
            if (!(length > 1.6f)) return;
            // A clip that comes back starts again: it plays before it is moved on.
            tick(dt);
            CHECK(tree->set_position(tree->custom_sequence(slot), length - 1.25f * dt, false));
            tick(dt);
            const auto released = pose;
            const float before = sample("Head");
            const auto* skeleton = tree->mesh();
            CHECK(skeleton && skeleton->bones.size() == pose.size());
            if (!skeleton || skeleton->bones.size() != pose.size()) return;
            std::vector<BoneXform> local(pose.size());
            for (size_t i = 0; i < local.size(); ++i) {
                const auto bone = names().make(skeleton->bones[i].name.c_str());
                CHECK(tree->bone_transform(bone, 2, &local[i].pos, &local[i].rot));
            }
            MeRagdoll bodies;
            CHECK(bodies.start(w, mesh, *skeleton, local));
            CHECK_EQ(bodies.body_count(), 16u);
            CHECK_EQ(bodies.joint_count(), 15u);
            CHECK(!bodies.asleep());
            CHECK(before < 80);
            set_hp(0);
            w.set_float(mesh, "PhysicsWeight", 1.f);
            CHECK(tree->stop_custom_anim(slot, .1f));
            tick(dt);
            CHECK(tree->trace_reach(pawn, w.get_object(mesh, "SkeletalMesh")) < 0.f);
            CHECK_EQ(pose.size(), released.size());
            CHECK_NEAR(sample("Head"), before, .01f);
            float min_head = 1000.f, max_head = -1000.f, max_change = 0, prev = before;
            for (int i = 0; i < hz * 3; ++i) {
                tick(dt);
                bodies.advance(w, mesh, *skeleton, dt, local);
                const auto head = sample("Head");
                min_head = std::min(min_head, head);
                max_head = std::max(max_head, head);
                if (i > hz * 2) max_change = std::max(max_change, std::abs(head - prev));
                prev = head;
            }
            std::printf("    disarmed %d Hz head %.2f -> %.2f [%.2f,%.2f] drift=%.3f\n",
                        hz, before, prev, min_head, max_head, max_change);
            CHECK(min_head > 1 && max_head < 85);
            CHECK(bodies.asleep());
            CHECK(max_change < .001f);
            for (size_t i = 0; i < local.size(); ++i) {
                const auto& bone = skeleton->bones[i];
                const int joint = bone.parent;
                if (joint >= 0 && size_t(joint) < i) local[i] = xform_mul(local[joint], local[i]);
                CHECK_NEAR(local[i].pos.x, pose[i].pos.x, .002f);
                CHECK_NEAR(local[i].pos.y, pose[i].pos.y, .002f);
                CHECK_NEAR(local[i].pos.z, pose[i].pos.z, .002f);
            }
            CHECK(prev < 40);
            for (auto* part : {"LeftHand", "RightHand", "LeftFoot", "RightFoot", "Hips"}) {
                const auto z = sample(part);
                CHECK(z > 0 && z < 55);
            }
            // Factories recycle pawns. A reactivated pawn must immediately
            // return to the current graph, without retaining world-space bones.
            set_hp(100);
            w.set_float(mesh, "PhysicsWeight", 0);
            for (int i = 0; i < hz; ++i) tick(dt);
            CHECK(sample("Head") > 100);
        }
    });
}

TEST(me_sp01_bot_disarmed_body_keeps_the_final_pose_and_settles) {
    disarmed_body_on_floor(CollisionSource::Synthetic);
}

TEST(me_sp01_bot_disarmed_body_sleeps_on_simple_box) {
    disarmed_body_on_floor(CollisionSource::Box);
}

TEST(me_sp01_bot_disarmed_body_sleeps_on_mesh_triangles) {
    disarmed_body_on_floor(CollisionSource::StaticMesh);
}

// The body of a policeman who is shot beside something. The parts of the PC meet walls and rails with their shapes; ours
// knew only the floor below each part, and went into the wall or through the rail.
// His pose before the fall comes from the opening of the chapter. The film carries Faith away, he turns to her as soon as he
// is there, the turn puts him on his feet, and without the level there is no floor: he falls and plays HitMeleeOverEdge, with a
// hand 53 units in front of him. So the obstacles stand 65 units away.
struct Obstacle { Vec3 middle, half; };  // from the feet of the policeman, who is pushed along Y

static bool line_meets(const Obstacle& box, Vec3 a, Vec3 b, float inside) {
    float from = 0, to = 1;
    const float p[] = {a.x - box.middle.x, a.y - box.middle.y, a.z - box.middle.z};
    const float d[] = {b.x - a.x, b.y - a.y, b.z - a.z};
    const float h[] = {box.half.x - inside, box.half.y - inside, box.half.z - inside};
    for (int k = 0; k < 3; ++k) {
        if (std::abs(d[k]) < 1e-6f) {
            if (std::abs(p[k]) > h[k]) return false;
            continue;
        }
        const float t0 = (-h[k] - p[k]) / d[k], t1 = (h[k] - p[k]) / d[k];
        from = std::max(from, std::min(t0, t1));
        to = std::min(to, std::max(t0, t1));
    }
    return from <= to;
}

static void body_beside(const char* what, const std::vector<Obstacle>& obstacles, float roof, float inside, bool stays,
                        bool thin = false) {
    patrol_case([&](World& w, sp01::Session& s, Object*) {
        CHECK(w.kismet()->activate_input(pt2(w, 8162), 0));
        patrol_ticks(s, 12 + 2 * kSetup);
        auto* pawn = w.get_object(pt2(w, 8449), "ObjValue");
        auto* mesh = w.get_object(pawn, "Mesh3p");
        auto* tree = mesh ? animtree_runtime(w, mesh) : nullptr;
        if (!tree || !tree->mesh()) throw std::runtime_error("missing patrol cop");
        const auto* skeleton = tree->mesh();
        const Vec3 start = w.get_vec(pawn, "Location"), feet{start.x, start.y, start.z - 90.f};
        GeometryCollisionWorld ground;
        // The roof ends behind the obstacle.
        ground.geometry.add_box({feet.x, feet.y + roof - 500.f, feet.z - 5.f}, {500, 500, 5});
        ground.geometry.add_box({feet.x, feet.y + roof + 1500.f, feet.z - 305.f}, {500, 1500, 5});  // the street below
        for (const auto& o : obstacles)
            ground.geometry.add_box({feet.x + o.middle.x, feet.y + o.middle.y, feet.z + o.middle.z}, o.half);
        ground.geometry.finalize();
        struct Restore {
            CollisionWorld* prev = collision_world();
            ~Restore() { set_collision_world(prev); }
        } restore;
        set_collision_world(&ground);
        tree->tick(1.f / 30.f);
        std::vector<BoneXform> pose(skeleton->bones.size());
        for (size_t i = 0; i < pose.size(); ++i)
            CHECK(tree->bone_transform(names().make(skeleton->bones[i].name.c_str()), 2, &pose[i].pos, &pose[i].rot));
        const auto setups = apt::property(w.get_object(mesh, "PhysicsAsset"), "BodySetup");
        std::vector<size_t> parts;
        for (int i = 0; i < setups.array().num; ++i) {
            const auto bone = names().str(w.get_name(setups.element(i).object(), "BoneName"));
            for (size_t b = 0; b < skeleton->bones.size(); ++b) if (skeleton->bones[b].name == bone) parts.push_back(b);
        }
        CHECK_EQ(parts.size(), 16u);
        for (int speed = 100; speed <= 700; speed += 100) for (int hz : {30, 60}) {
            auto local = pose;
            w.set_vec(pawn, "Velocity", {0, float(speed), 0});
            MeRagdoll bodies;
            CHECK(bodies.start(w, mesh, *skeleton, local));
            const auto places = [&] {
                std::vector<BoneXform> at = local;
                std::vector<Vec3> out;
                for (size_t i = 0; i < at.size(); ++i)
                    if (const int parent = skeleton->bones[i].parent; parent >= 0 && size_t(parent) < i)
                        at[i] = xform_mul(at[size_t(parent)], at[i]);
                Mat4 m;
                const auto* r = skeleton->rot_origin;
                CHECK(animtree_mesh_matrix(w, mesh, skeleton->mesh_origin, {r[0], r[1], r[2]}, m));
                for (size_t b : parts) {
                    const Vec3 p = at[b].pos;
                    out.push_back({m.m[0]*p.x + m.m[4]*p.y + m.m[8]*p.z + m.m[12] - feet.x,
                                   m.m[1]*p.x + m.m[5]*p.y + m.m[9]*p.z + m.m[13] - feet.y,
                                   m.m[2]*p.x + m.m[6]*p.y + m.m[10]*p.z + m.m[14] - feet.z});
                }
                return out;
            };
            auto last = places();
            // A part that starts inside an obstacle counts as a crossing when it comes out, and says nothing about the fall.
            bool clear = true;
            for (size_t i = 0; i < last.size(); ++i)
                for (const auto& o : obstacles)
                    if (line_meets(o, last[i], last[i], 0)) {
                        clear = false;
                        std::printf("    %s: before the fall his %s is inside the obstacle, at %.1f %.1f %.1f from his feet. His pose has "
                                    "changed: find out why, then move the obstacle\n", what, skeleton->bones[parts[i]].name.c_str(),
                                    last[i].x, last[i].y, last[i].z);
                    }
            CHECK(clear);
            if (!clear) return;
            size_t through = 0, over = 0, busiest = 0;
            float gap = 0, degrees = 0, shake = 0;
            std::vector<float> steps;  // of the part that moved most, tick by tick
            int slept = 0;
            const auto cost = me_ragdoll_questions;
            auto asked = cost;
            for (int tick = 1; tick <= 6 * hz; ++tick) {
                const auto before = me_ragdoll_questions;
                bodies.advance(w, mesh, *skeleton, 1.f / hz, local);
                busiest = std::max(busiest, me_ragdoll_questions - before);
                const auto now = places();
                float most = 0;
                for (size_t i = 0; i < now.size(); ++i)
                    most = std::max(most, std::hypot(now[i].x - last[i].x, now[i].y - last[i].y, now[i].z - last[i].z));
                steps.push_back(most);
                float g, d;
                bodies.joint_errors(g, d);
                gap = std::max(gap, g), degrees = std::max(degrees, d);
                for (size_t i = 0; i < now.size(); ++i)
                    for (const auto& o : obstacles) {
                        if (!line_meets(o, last[i], now[i], inside)) continue;
                        ++through;
                        if (!thin) std::printf("      %.2f s: %s from %.1f %.1f %.1f to %.1f %.1f %.1f\n", float(tick) / hz,
                                               skeleton->bones[parts[i]].name.c_str(), last[i].x, last[i].y, last[i].z,
                                               now[i].x, now[i].y, now[i].z);
                    }
                last = now;
                if (bodies.asleep() && !slept) slept = tick, asked = me_ragdoll_questions;
            }
            Vec3 middle{};
            for (const auto& p : last) {
                middle = {middle.x + p.x / 16, middle.y + p.y / 16, middle.z + p.z / 16};
                over += p.y > roof;
            }
            // The third of a second before he sleeps: a body that shakes at a wall would show here.
            for (int i = std::max(0, slept - hz / 3); i < slept; ++i) shake = std::max(shake, steps[size_t(i)] * float(hz));
            std::printf("    %s %d units/s %d Hz: through=%zu beyond=%zu rest=(%.0f %.0f %.0f) asleep after %.2f s, "
                        "last speed %.1f, joints %.2f units %.1f degrees, %zu questions, %zu in a tick\n",
                        what, speed, hz, through, over, middle.x, middle.y, middle.z, float(slept) / hz, shake, gap,
                        degrees, me_ragdoll_questions - cost, busiest);
            // Not solved: a limb, and then the body, can slip past a thin bar. It must hold together all the same.
            if (!thin) CHECK_EQ(through, 0u);
            CHECK(gap < (thin ? 50.f : 16.f));
            CHECK(thin || degrees < 65.f);
            CHECK(busiest <= 16u);
            CHECK(thin || slept > 0);
            if (slept) CHECK_EQ(asked, me_ragdoll_questions);  // asleep: no question any more
            if (stays) CHECK_EQ(over, 0u);
        }
    });
}

TEST(me_sp01_bot_dead_body_on_an_open_roof) {
    body_beside("open roof", {}, 400, 2, false);
}

TEST(me_sp01_bot_dead_body_stops_at_a_wall) {
    body_beside("wall", {{{0, 75, 150}, {300, 10, 150}}}, 500, 2, true);
}

TEST(me_sp01_bot_dead_body_stops_at_a_parapet) {
    body_beside("parapet", {{{0, 80, 50}, {300, 15, 50}}}, 95, 2, false);
}

// S_H112_Rail_L2u: the simple collision of most railings of the game is a plate like this one.
TEST(me_sp01_bot_dead_body_does_not_pass_a_railing) {
    body_beside("railing", {{{0, 70, 48}, {300, 5, 48}}}, 75, 3, false);
}

// S_Catwalksystem_05_Railing256: a rail of 8 by 4 on posts, and a bar of 2 by 8 half way.
TEST(me_sp01_bot_dead_body_holds_together_at_the_bars_of_a_catwalk) {
    std::vector<Obstacle> bars{{{0, 50, 110}, {384, 4, 2}}, {{0, 50, 52}, {384, 1, 4}}};
    for (float x : {-382.f, -126.f, 130.f, 382.f}) bars.push_back({{x, 50, 61.5f}, {2, 4, 46.5f}});
    body_beside("bars", bars, 54, 1, false, true);
}

// The PC releases a body from the pose of the previous tick. Its component
// tick runs the nodes and their scripts first, then updates the bones, and a
// released body no longer follows them. A bot that nothing drew or traced
// must start from that same pose.
TEST(me_sp01_bot_release_starts_from_the_pose_of_the_last_tick) {
    patrol_case([](World& w, sp01::Session& s, Object*) {
        CHECK(w.kismet()->activate_input(pt2(w, 8162), 0));
        patrol_ticks(s, 12 + 2 * kSetup);
        constexpr float dt = 1.f / 30.f;
        const auto clip = names().make("SnatchFwd3");
        struct Bot {
            Object *pawn, *mesh, *slot;
            AnimTreeRuntime* tree;
        };
        auto bot = [&](int factory) {
            Bot b{};
            b.pawn = w.get_object(pt2(w, factory), "ObjValue");
            if (!b.pawn) throw std::runtime_error("patrol cop was not spawned");
            b.mesh = w.get_object(b.pawn, "Mesh3p");
            b.slot = w.get_object(b.pawn, "CustomCannedNode3p");
            b.tree = b.mesh ? animtree_runtime(w, b.mesh) : nullptr;
            if (!b.tree || !b.slot) throw std::runtime_error("missing patrol cop");
            // Fighting and disarmed cops ignore root motion. Only then is the
            // pose left pending.
            w.set_byte(b.mesh, "RootMotionMode", 2);
            return b;
        };
        auto set_hp = [&](const Bot& b, int32_t hp) {
            const auto* health = w.prop_of(b.pawn, "Health");
            if (!health || health->pk != PropKind::Int) throw std::runtime_error("missing bot Health");
            std::memcpy(b.pawn->props + health->offset, &hp, sizeof hp);
        };
        auto furthest = [&](const std::vector<BoneXform>& a, const std::vector<BoneXform>& b) {
            CHECK(!a.empty() && a.size() == b.size());
            float d = 0.f;
            for (size_t i = 0; i < std::min(a.size(), b.size()); ++i)
                d = std::max(d, std::hypot(a[i].pos.x - b[i].pos.x, a[i].pos.y - b[i].pos.y, a[i].pos.z - b[i].pos.z));
            return d;
        };
        // Leave the bot one tick after `time`, with its pose still pending.
        auto stand_at = [&](const Bot& b, float time) {
            CHECK(b.tree->set_position(b.tree->custom_sequence(b.slot), time - dt, false));
            b.tree->tick(dt);
        };

        // Health is gone before the tick that releases the body, as after a
        // shot, a fall or a level script. Reading a bone first stands for a
        // trace or a draw and must not change the start.
        const auto shot = bot(8449);
        for (bool seen : {true, false}) {
            const float length = shot.tree->play_custom_anim(shot.slot, clip, 1, 0, -1, false, true, 0);
            CHECK(length > 1.6f);
            const float time = length * .4f;
            std::vector<BoneXform> last, start;
            // No PC value: this case checks that the body falls from its last pose, not that the pose is the PC's.
            for (int i = 0; i < 60; ++i) stand_at(shot, time);  // the spring of his chest comes to rest
            CHECK(shot.tree->render_bones(&last));
            stand_at(shot, time);
            if (seen) CHECK(shot.tree->bone_transform(names().make("Head"), 0, nullptr, nullptr));
            set_hp(shot, 0);
            w.set_float(shot.mesh, "PhysicsWeight", 1.f);
            shot.tree->tick(dt);
            CHECK(shot.tree->render_bones(&start));
            const float moved = furthest(last, start);
            std::printf("    released %s: %.3f from the last pose\n", seen ? "after a bone read" : "unseen", moved);
            CHECK(moved < .01f);
            set_hp(shot, 100);
            w.set_float(shot.mesh, "PhysicsWeight", 0.f);
            shot.tree->tick(dt);
        }

        // A disarmed cop dies in TdMove_Disarmed.OnCustomAnimEnd, which the
        // nodes call. Health drops and the body is released in one tick.
        const auto disarmed = bot(8463);
        const auto moves = apt::property(disarmed.pawn, "Moves");
        int state = -1;
        for (int i = 0; i < moves.array().num; ++i)
            if (apt::is_a(moves.element(i).object(), "TdMove_Disarmed")) state = i;
        if (state < 0) throw std::runtime_error("missing disarmed move");
        w.event_parms(disarmed.pawn, "SetMove", [&](Function* fn, uint8_t* parms) {
            for (Property* p : fn->own_props)
                if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Byte) {
                    parms[p->offset] = uint8_t(state);
                    break;
                }
        });
        w.event_parms(moves.element(state).object(), "PlayDisarmStart", [&](Function* fn, uint8_t* parms) {
            for (Property* p : fn->own_props)
                if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Name) std::memcpy(parms + p->offset, &clip, sizeof clip);
        });
        CHECK_EQ(int(w.get_byte(disarmed.pawn, "MovementState")), state);
        for (int i = 0; i < 15; ++i) disarmed.tree->tick(dt);  // blend in
        auto* sequence = disarmed.tree->custom_sequence(disarmed.slot);
        const float left = disarmed.tree->time_left(sequence);
        const float end = w.get_float(sequence, "CurrentTime") + left;
        CHECK(left > .5f);
        std::vector<BoneXform> last, start;
        stand_at(disarmed, end - .5f * dt);
        CHECK(disarmed.tree->render_bones(&last));
        stand_at(disarmed, end - .5f * dt);
        CHECK(read_int_prop(w, disarmed.pawn, "Health") > 0);
        disarmed.tree->tick(dt);
        CHECK(read_int_prop(w, disarmed.pawn, "Health") <= 0);
        CHECK(w.get_float(disarmed.mesh, "PhysicsWeight") >= 1.f);
        CHECK(disarmed.tree->render_bones(&start));
        const float moved = furthest(last, start);
        std::printf("    released by the end of a disarm: %.3f from the last pose\n", moved);
        CHECK(moved < .01f);
    });
}

TEST(me_sp01_bot_animation_actions_wait_for_the_cast) {
    for (int hz : {30, 60}) patrol_case([hz](World& w, sp01::Session& s, Object*) {
        auto& k = *w.kismet();
        PadSample pad;
        pad.dt = 1.f / hz;
        auto ticks = [&](int count) {
            for (int i = 0; i < count; ++i) CHECK(s.tick(pad));
        };
        stream_factory_floor(s);
        // Use the factories and linked variables in Edge_Pt2_Spt. Both outputs
        // feed the patrol switch. Only Finished feeds the roof switch.
        // The four men of the roof first. Their clips are asked by hand below.
        CHECK(k.activate_input(pt2(w, 8164), 0));
        ticks(hz + 2 + 4 * kSetup);
        auto* stairs = pt2(w, 8145);
        auto* roof = pt2(w, 8132);
        int patrol_ends = 0, swat_ends = 0;
        s.set_action_observer([&](Object* node, int) {
            if (node == stairs) ++patrol_ends;
            if (node == roof) ++swat_ends;
        });
        struct Take { int action, variable; };
        const Take takes[]{{8182,8521}, {8175,8522}, {8176,8523}, {8181,8524},
                           {8178,8421}, {8179,8483}, {8180,8484}, {8177,8485}};
        auto actor = [&](int variable) {
            auto* p = w.get_object(pt2(w, variable), "ObjValue");
            if (!w.is_live(p)) throw std::runtime_error("missing SP01 animation target " + std::to_string(variable));
            return p;
        };
        // The script gives each man of the patrol his clip in the tick he appears in. On the PC the checkpoint "Cops" finds
        // all four at the places of their clips, away from the places they appear at.
        for (int id : {8169, 8157, 8172, 8171}) CHECK(k.activate_input(pt2(w, id), 0));
        auto cast_plays = [&] {
            for (int i = 0; i < 4; ++i) {
                auto* pawn = w.get_object(pt2(w, takes[i].variable), "ObjValue");
                if (!w.is_live(pawn) || w.get_byte(pawn, "MovementState") != 74) return false;
            }
            return true;
        };
        for (int i = 0; i < hz && !cast_plays(); ++i) ticks(1);
        CHECK(cast_plays());
        for (const auto& take : takes) {
            auto* op = pt2(w, take.action);
            auto* pawn = actor(take.variable);
            const bool patrol = &take < takes + 4;
            if (!patrol) CHECK(k.activate_input(op, 0));
            const auto start = w.get_vec(op, "PawnLocation");
            const auto pos = w.get_vec(pawn, "Location");
            // The clips of the patrol have played for one tick.
            CHECK_NEAR(pos.x, start.x, patrol ? 1.f : .01f);
            CHECK_NEAR(pos.y, start.y, patrol ? 1.f : .01f);
            CHECK_NEAR(pos.z, start.z, .01f);
            if (!patrol) CHECK_EQ(w.get_rot(pawn, "Rotation").yaw, w.get_rot(op, "PawnRotation").yaw);
        }
        ticks(hz);
        for (const auto& take : takes) {
            auto* pawn = actor(take.variable);
            auto* slot = w.get_object(pawn, "CustomCannedNode3p");
            auto* tree = slot ? animtree_runtime_for_object(w, slot) : nullptr;
            auto* seq = tree ? tree->custom_sequence(slot) : nullptr;
            CHECK(seq && w.get_bool(seq, "bPlaying"));
            // SetupTemplate replaces the factory's default body. Even a bot
            // that has never been drawn must animate on the assigned skeleton.
            auto* mesh = w.get_object(w.get_object(pawn, "Mesh3p"), "SkeletalMesh");
            CHECK(mesh && tree && tree->mesh() && tree->mesh() == animtree_cached_mesh(w.linker(), mesh));
            CHECK(tree && tree->played_animation(slot) == w.get_name(pt2(w, take.action), "AnimationName"));
            CHECK_EQ(w.get_byte(pawn, "MovementState"), 74);
            auto* move = apt::property(pawn, "Moves").element(74).object();
            CHECK_NEAR(w.get_float(move, "MoveActiveTime"), 1.f, 2.f / hz);
            CHECK(w.get_bool(pawn, "bIsUsingRootMotion"));
            CHECK(!w.get_bool(pawn, "bCollideWorld"));
            CHECK(!w.get_bool(pawn, "bBlockActors"));
        }
        // Change just the mesh while a clip is already in flight. Resolving
        // both sets of bones must leave that clip and its end callback intact.
        auto* patrol = actor(8524);
        auto* body = w.get_object(patrol, "Mesh3p");
        auto* assigned = w.get_object(body, "SkeletalMesh");
        auto* other = w.get_object(w.get_object(actor(8421), "Mesh3p"), "SkeletalMesh");
        auto* slot = w.get_object(patrol, "CustomCannedNode3p");
        auto* tree = animtree_runtime(w, body);
        auto* playing = tree ? tree->custom_sequence(slot) : nullptr;
        CHECK(playing && assigned && other && assigned != other);
        if (playing && assigned && other) {
            const float cursor = w.get_float(playing, "CurrentTime");
            CHECK(cursor > 0.f);
            for (auto* mesh : {other, assigned}) {
                w.set_object(body, "SkeletalMesh", mesh);
                CHECK(tree->mesh() == animtree_cached_mesh(w.linker(), mesh));
                std::vector<BoneXform> pose;
                CHECK(tree->component_bones(&pose));
                CHECK(!pose.empty() && tree->mesh() && pose.size() == tree->mesh()->bones.size());
                CHECK(tree->custom_sequence(slot) == playing);
                CHECK_NEAR(w.get_float(playing, "CurrentTime"), cursor, .000001f);
                CHECK(w.get_bool(playing, "bCauseActorAnimEnd"));
            }
        }
        ticks(2 * hz);
        CHECK_EQ(patrol_ends, 0);
        CHECK_EQ(swat_ends, 0);
        // pc3 has advanced along +X. The mesh-space forward axis is +Z.
        const auto pos = w.get_vec(actor(8524), "Location");
        CHECK_NEAR(pos.x, -9083.f, 12.f);
        CHECK_NEAR(pos.z, 6239.f, 2.f);
        ticks(4 * hz);
        CHECK_EQ(patrol_ends, 4);
        CHECK_EQ(swat_ends, 4);
        for (const auto& take : takes) {
            auto* pawn = actor(take.variable);
            CHECK(!w.get_bool(pt2(w, take.action), "bStartedAnimation"));
            CHECK(w.get_bool(pawn, "bCollideWorld"));
            CHECK(w.get_bool(pawn, "bBlockActors"));
        }
        // A Stop during playback fires Aborted from the update (012596d0), then Finished from the end of the action
        // (00e08420). The patrol switch gets both on one input, which count once; the roof switch gets Finished.
        for (int id : {8182, 8178}) CHECK(k.activate_input(pt2(w, id), 0));
        ticks(hz / 2);
        for (int id : {8182, 8178}) {
            CHECK(w.get_bool(pt2(w, id), "bStartedAnimation"));
            CHECK(k.activate_input(pt2(w, id), 1));
        }
        ticks(hz / 2);
        CHECK_EQ(patrol_ends, 5);
        CHECK_EQ(swat_ends, 5);
        for (int id : {8182, 8178}) CHECK(!w.get_bool(pt2(w, id), "bStartedAnimation"));
        s.set_action_observer({});
    });
}

TEST(me_sp01_bot_path_aim_tracks_the_current_leg) {
    // Edge_Pt2 PathNode_239 to 261. From the right-hand rail, directly
    // targeting the far node makes the turn too late to enter the staircase.
    constexpr Vec3 at{-18549.15625f, -3241.85986f, 5874.24316f};
    constexpr Vec3 start{-18608, -3168, 5826};
    constexpr Vec3 end{-18608, -3552, 5962};
    const auto idle = me_bot_path_aim(at, start, end, 72, 180, 0, 500);
    CHECK_NEAR(idle.x, -18608.f, .001f);
    CHECK_NEAR(idle.y, at.y - 100.f, .001f);
    CHECK_NEAR(me_bot_path_aim(at, start, end, 100, 180, 500, 500).y, at.y - 180.f, .001f);
    CHECK_NEAR(me_bot_path_aim(at, start, end, 101, 180, 500, 500).y, at.y - 281.f, .001f);
    CHECK_NEAR(me_bot_path_aim(at, start, end, 200, 180, 500, 500).y, end.y, .001f);
    CHECK_NEAR(me_bot_path_aim(at, end, end, 72, 180, 0, 500).y, end.y, .001f);
    CHECK_NEAR(me_bot_path_aim(at, start, end, 72, 180, 500, 0).y, end.y, .001f);
}

TEST(me_sp01_bot_turn_substeps_and_stride) {
    MeBotTurn turn{25000, 25, 5000, 120000, 15000, 6, 0, 0, 0};
    CHECK_EQ(turn.advance(0, 16384, 1.f / 300.f), 0);
    CHECK_EQ(turn.speed, 400);
    CHECK_EQ(turn.delta, 6);
    CHECK_EQ(turn.advance(0, 16384, 1.f / 300.f), 0);
    CHECK_EQ(turn.speed, 800);
    CHECK_EQ(turn.delta, 18);
    CHECK_EQ(turn.advance(0, 16384, 1.f / 300.f), 4);
    CHECK_EQ(turn.speed, 1200);
    CHECK_EQ(turn.delta, 24);
    // A turn in the other direction brakes the existing rotation first.
    turn.advance(4, -16384, 1.f / 300.f);
    CHECK_EQ(turn.speed, 776);
    CHECK_EQ(MeBotTurn::wrap(-32767 - 32767), 2);
    CHECK_EQ(MeBotTurn::wrap(32767 + 32767), -2);

    MeBotStride stride{200.f, 500.f, .35f, .2f, .5f, false, false, false};
    constexpr Vec3 forward{1.f, 0.f, 0.f};
    for (float dt : {1.f/30.f, 1.f/60.f}) {
        auto a = stride.acceleration(forward, {100, 8, 0}, 0, dt);
        CHECK_NEAR(a.x, 1580.f, .01);
        CHECK_NEAR(a.y * dt, -8.f, .001);
        CHECK_NEAR(stride.acceleration(forward, {500, 0, 0}, 1400, dt).x, -200.f, .01);
    }
    stride.walking = true;
    CHECK_NEAR(stride.acceleration(forward, {0, 10, 0}, 0, .1f).x, 200.f/.35f, .01);
    CHECK_NEAR(stride.acceleration(forward, {0, 10, 0}, 0, .1f).y, -7.f, .001);
    stride.momentum = true;
    CHECK_NEAR(stride.acceleration(forward, {0, 10, 0}, 0, .1f).y, -3.5f, .001);
    stride.slow = true;
    CHECK_NEAR(stride.acceleration(forward, {140, 0, 0}, 0, .1f).x, 112.f, .001);
}

TEST(me_sp01_bot_idle_turn_tracks_pawn_focus) {
    patrol_case([](World& w, sp01::Session& s, Object* player) {
        CHECK(w.kismet()->activate_input(pt2(w, 8169), 0));
        patrol_ticks(s, 7 + kSetup);
        auto* pawn = w.get_object(pt2(w, 8521), "ObjValue");
        auto* bot = w.get_object(pawn, "Controller");
        auto* focus = w.get_object(bot, "PawnFocus");
        auto* turn = apt::property(pawn, "Moves").element(45).object();
        if (!pawn || !bot || !turn || !focus) throw std::runtime_error("missing SP01 turn objects");
        auto angle = [&]() {
            float result = 0.f;
            CHECK(w.event_parms(turn, "CalculateLegTurnAngle", {}, [&](Function* fn, const uint8_t* args) {
                std::memcpy(&result, args + fn->return_prop->offset, sizeof result);
            }, true));
            return result;
        };
        const auto pos = w.get_vec(pawn, "Location");
        int32_t yaw = -8192;
        w.set_rot(pawn, "Rotation", {0, yaw, 0});
        std::memcpy(pawn->props + w.prop_of(pawn, "LegRotation")->offset, &yaw, sizeof yaw);
        w.set_object(bot, "myEnemy", nullptr);
        w.set_vec(turn, "FocusPoint", {});
        w.set_bool(turn, "bIsFocusPointSet", false);
        // No focus does not mean "look towards the world origin".
        CHECK_NEAR(angle(), 0.f, .01f);
        w.set_vec(turn, "FocusPoint", {pos.x, pos.y + 500.f, pos.z});
        w.set_bool(turn, "bIsFocusPointSet", true);
        CHECK_NEAR(angle(), 135.f, .01f);
        CHECK(w.get_bool(turn, "bRotatePawn"));
        w.set_float(turn, "RotationTime", .5f);
        sp01::tick_bot_turn(w, pawn, turn, .25f);
        CHECK_EQ(w.get_rot(pawn, "Rotation").yaw, 4096);
        CHECK_EQ(read_int_prop(w, pawn, "LegRotation"), 4096);
        sp01::tick_bot_turn(w, pawn, turn, .25f);
        CHECK_EQ(w.get_rot(pawn, "Rotation").yaw, 16384);
        CHECK_EQ(read_int_prop(w, pawn, "LegRotation"), 16384);

        w.set_bool(turn, "bIsFocusPointSet", false);
        w.set_object(bot, "myEnemy", player);
        w.set_byte(focus, "CurrentFocus", 1);
        w.set_vec(focus, "FocusPoint", {pos.x + 500.f, pos.y, pos.z});
        CHECK_NEAR(angle(), -90.f, .01f);
        CHECK_NEAR(w.get_float(turn, "TimeIntoRotation"), 0.f, .0001f);
        w.set_byte(focus, "CurrentFocus", 3);
        CHECK_NEAR(angle(), -19.f, .01f);
        CHECK(!w.get_bool(turn, "bRotatePawn"));
        w.set_object(focus, "FocusedActor", player);
        w.set_byte(focus, "CurrentFocus", 4);
        angle();
        CHECK_NEAR(w.get_vec(turn, "FocusPoint").x, w.get_vec(player, "Location").x, .001f);
    });
}

// 01236450. A recording of the PC: at 120 units a second a policeman starts to stop, and he stops with the clip of a run.
TEST(me_sp01_bot_walks_or_runs_by_his_order) {
    patrol_case([](World& w, sp01::Session& s, Object*) {
        CHECK(w.kismet()->activate_input(pt2(w, 8169), 0));
        patrol_ticks(s, 7 + kSetup);
        auto* pawn = w.get_object(pt2(w, 8521), "ObjValue");
        if (!pawn) throw std::runtime_error("missing SP01 policeman");
        const auto state = [&](uint8_t order, bool walking, bool accelerating, float speed) {
            w.set_byte(pawn, "OverrideWalkingState", order);
            w.set_bool(pawn, "bIsWalking", walking);
            w.set_bool(pawn, "bIsAccelerating", accelerating);
            w.set_float(pawn, "VelocityMagnitude", speed);
            w.set_vec(pawn, "Velocity", {speed, 0.f, 0.f});
            CHECK(w.event_parms(pawn, "UpdateWalkingState", {}, {}, true));
            return int(w.get_byte(pawn, "CurrentWalkingState"));
        };
        w.set_float(pawn, "AnimationWalkSpeed", 140.f);
        for (float speed : {1.f, 120.f, 500.f}) {
            CHECK_EQ(state(6, false, false, speed), 4);
            CHECK_EQ(state(6, true, false, speed), 2);
        }
        CHECK_EQ(state(6, false, false, .1f), 0);
        CHECK_EQ(state(6, false, true, 240.f), 2);
        CHECK_EQ(state(6, true, true, 241.f), 4);
        CHECK_EQ(state(3, true, false, 0.f), 3);
    });
}

TEST(me_sp01_bot_stride_uses_controller_tick) {
    patrol_case([](World& w, sp01::Session& s, Object*) {
        CHECK(w.kismet()->activate_input(pt2(w, 8169), 0));
        patrol_ticks(s, 7 + kSetup);
        auto* pawn = w.get_object(pt2(w, 8521), "ObjValue");
        if (!pawn || !w.get_object(pawn, "Controller")) throw std::runtime_error("missing patrol bot");
        const auto start = w.get_vec(pt2(w, 7717), "Location");
        const MeBotStride stride{200.f, 500.f, .35f, .5f, .2f, false, false, false};
        for (float dt : {1.f/30.f, 1.f/60.f}) {
            for (float speed : {100.f, 500.f}) {
                const Vec3 v{speed, 0, 0};
                w.set_byte(pawn, "MovementState", 1);
                w.set_byte(pawn, "Physics", PHYS_Walking);
                w.set_float(pawn, "ThisTick", dt);
                w.set_vec(pawn, "Location", start);
                w.set_vec(pawn, "Velocity", v);
                w.set_vec(pawn, "Acceleration", stride.acceleration({1, 0, 0}, v, 0, dt));
                tick_pawn(w, pawn, dt);
                // The +0.8*v from steering cancels walking drag. Integrate
                // the new speed once, then recover velocity from displacement.
                const float expected = std::min(speed + 600.f * dt, 500.f);
                const auto end = w.get_vec(pawn, "Location");
                CHECK_NEAR(end.x, start.x + dt * expected, .003f);
                CHECK_NEAR(end.y, start.y, .003f);
                CHECK_NEAR(w.get_vec(pawn, "Velocity").x, expected, .12f);
                CHECK(w.get_byte(pawn, "Physics") == PHYS_Walking);
            }
        }
    });
}

// A policeman who is shot and lives: his body goes to the side of the hit, then comes back (01236510). A shove with
// the hand does not do it.
TEST(me_sp01_bot_flinches_from_a_shot) {
    patrol_case([](World& w, sp01::Session& s, Object*) {
        CHECK(w.kismet()->activate_input(pt2(w, 8169), 0));
        patrol_ticks(s, 7 + kSetup);
        auto* pawn = w.get_object(pt2(w, 8521), "ObjValue");
        if (!pawn) throw std::runtime_error("missing patrol bot");
        const auto aim = [&] {
            const auto at = apt::property(w.get_object(pawn, "HitReactionNode"), "Aim");
            return std::hypot(at.field("X").as<float>(PropKind::Float), at.field("Y").as<float>(PropKind::Float));
        };
        const auto hit = [&](const char* type) {
            const Vec3 from{1, 0, 0}, at = w.get_vec(pawn, "Location");
            const int32_t damage = 1;
            Object* kind = w.linker().find_class(type);
            const Name bone = names().make("Spine1");
            CHECK(kind != nullptr);
            CHECK(w.event_parms(pawn, "TakeDamage", [&](Function* fn, uint8_t* args) {
                const auto put = [&](const char* name, const void* value, size_t size) {
                    const auto* p = fn->find_prop(names().make(name));
                    if (!p) throw std::runtime_error(name);
                    std::memcpy(args + p->offset, value, size);
                };
                put("HitLocation", &at, sizeof at);
                put("Momentum", &from, sizeof from);
                put("DamageType", &kind, sizeof kind);
                const auto* info = fn->find_prop(names().make("HitInfo"));
                if (!info) throw std::runtime_error("HitInfo");
                std::memcpy(args + info->offset + apt::find_property(prop_struct_type(info), "BoneName")->offset, &bone, sizeof bone);
                for (const auto* p : fn->own_props)
                    if (p->pk == PropKind::Int && names().str(p->name).find("Damage") == 0) std::memcpy(args + p->offset, &damage, sizeof damage);
            }, {}, true));
        };
        CHECK_EQ(aim(), 0.f);
        hit("TdGame.TdDmgType_MeleeLeft");
        patrol_ticks(s, 1);
        CHECK_EQ(aim(), 0.f);
        hit("TdGame.TdDmgType_Bullet");
        float most = 0.f;
        for (int i = 0; i < 6; ++i) { patrol_ticks(s, 1); most = std::max(most, aim()); }
        std::printf("    flinch: the aim goes to %.3f\n", most);
        CHECK(most > .05f && most < 1.f);
        patrol_ticks(s, 60);
        CHECK(aim() < .001f);
        CHECK(w.get_float(pawn, "PhysicsHitReactionBlendTimer") <= 0.f);
    });
}

// The death clip of a policeman pushes the bone that was hit (TdBotPawn.GiveBoneImpulse). The PC pushes only a body that the
// scripts have let go: a clip that asks for it too early (DeathFrontHard) or a bone of the hips gets nothing.
TEST(me_sp01_bot_dead_body_is_pushed_at_the_bone_that_was_hit) {
    patrol_case([](World& w, sp01::Session& s, Object*) {
        CHECK(w.kismet()->activate_input(pt2(w, 8169), 0));
        patrol_ticks(s, 7 + kSetup);
        auto* pawn = w.get_object(pt2(w, 8521), "ObjValue");
        if (!pawn) throw std::runtime_error("missing patrol bot");
        auto* mesh = w.get_object(pawn, "Mesh3p");
        auto* tree = animtree_runtime(w, mesh);
        CHECK(tree && tree->mesh());
        auto call = [&](const char* name) { CHECK(w.event_parms(pawn, name, [](Function*, uint8_t*) {}, {}, true)); };
        // What the push adds to the fastest body, over the speed that all of them start with.
        const auto pushed = [&](const char* bone, bool let_go, bool whole) {
            w.set_float(mesh, "PhysicsWeight", 0.f);
            patrol_ticks(s, 1);
            CHECK(!tree->ragdoll());
            const Vec3 at = w.get_vec(pawn, "Location"), way{0, 3, 0};
            const Name hit = names().make(bone);
            const auto put = [&](const char* data, const char* field, const void* value, size_t size) {
                const auto* p = w.prop_of(pawn, data);
                const auto* q = p ? apt::find_property(prop_struct_type(p), field) : nullptr;
                if (!q) throw std::runtime_error(field);
                std::memcpy(pawn->props + p->offset + q->offset, value, size);
            };
            const float amount = 400.f;
            put("LastPhysHitInfo", "HitLocation", &at, sizeof at);
            put("LastPhysHitInfo", "Momentum", &way, sizeof way);
            put("LastPhysHitInfo", "HitBone", &hit, sizeof hit);
            put("DeathAnim", "BoneImpulse", &amount, sizeof amount);
            tree->hold_bodies(true);
            if (let_go) call("EnableRagdoll");
            call("GiveBoneImpulse");
            if (whole) tree->hold_bodies(false);
            w.set_float(mesh, "PhysicsWeight", 1.f);
            patrol_ticks(s, 1);
            const auto* bodies = tree->ragdoll();
            CHECK(bodies && bodies->body_count() == 16);
            if (!bodies || bodies->body_count() != 16) return 0.f;
            float most = 0.f;
            size_t moved = 0;
            const auto y = [&](size_t body) { return bodies->body_velocity(body).y; };
            const float rest = y(1) == y(2) ? y(1) : y(0);
            for (size_t i = 0; i < bodies->body_count(); ++i) {
                const float push = y(i) - rest;
                if (std::abs(push) < 1e-3f && std::abs(bodies->body_spin(i).x) < 1e-6f) continue;
                ++moved;
                most = push;
                std::printf("    %s: %.1f units/s, body of %.2f kg, spin %.2f %.2f\n", bone, push,
                            bodies->body_mass(i), bodies->body_spin(i).x, bodies->body_spin(i).z);
                const auto setups = apt::property(w.get_object(mesh, "PhysicsAsset"), "BodySetup");
                CHECK(w.get_name(setups.element(int(i)).object(), "BoneName") == hit);
                CHECK_NEAR(push * bodies->body_mass(i), amount, .1f);
                CHECK(bodies->body_mass(i) > .5f && bodies->body_mass(i) < 60.f);
            }
            CHECK(moved < 2);
            return most;
        };
        const int health = read_int_prop(w, pawn, "Health");
        CHECK(health > 0);
        const int32_t none = 0;
        std::memcpy(pawn->props + w.prop_of(pawn, "Health")->offset, &none, sizeof none);
        CHECK(pushed("Spine2", true, false) > 1.f);
        CHECK(pushed("RightLeg", true, false) > 1.f);
        CHECK_EQ(pushed("Hips", true, false), 0.f);    // held until the whole body falls
        CHECK_EQ(pushed("Spine2", false, false), 0.f);  // the push comes before the scripts let go
        CHECK_EQ(pushed("Spine2", false, true), 0.f);   // and does not wait for it
    });
}

static int pickup_sounds;
static Object* pickup_cue;
static void hear_pickup(Vm& vm, Frame& f, Object* who, uint8_t*) {
    auto* cue = vm.get_object(f);
    for (int i = 0; i < 3; ++i) (void)vm.get_bool(f);
    Vec3 at{};
    vm.get_struct(f, &at, sizeof at);
    for (int i = 0; i < 2; ++i) (void)vm.get_bool(f);
    vm.finish(f);
    if (cue && cue == pickup_cue && apt::is_a(who, "TdPickup")) ++pickup_sounds;
}

enum class FallOn { Channel, WeaponOnPawn, Box, SleepingBox };
static void fallen_pickup(FallOn trial) {
    patrol_case([trial](World& w, sp01::Session& s, Object*) {
        LooseNewWay way;
        CHECK(w.kismet()->activate_input(pt2(w, 8169), 0));
        patrol_ticks(s, 7 + kSetup);
        auto* pawn = w.get_object(pt2(w, 8521), "ObjValue");
        if (!pawn) throw std::runtime_error("missing patrol bot");
        auto* mesh = w.get_object(pawn, "Mesh3p");
        auto* tree = animtree_runtime(w, mesh);
        const int32_t dead = 0;
        std::memcpy(pawn->props + w.prop_of(pawn, "Health")->offset, &dead, sizeof dead);
        CHECK(w.event_parms(pawn, "FullBodyRagdoll", {}, {}, true));
        w.set_float(mesh, "PhysicsWeight", 1.f);
        patrol_ticks(s, 1);
        auto* parts = tree->ragdoll();
        if (!parts) throw std::runtime_error("no fallen body");
        CHECK(apt::property(mesh, "RBCollideWithChannels").as<uint32_t>(PropKind::Struct) & (1u << 5));
        const auto at = w.get_vec(pawn, "Location");
        std::string why;
        auto* box = w.spawn(w.linker().find_class("TdGame.TdPickup"), nullptr, {}, at, {}, nullptr, &why);
        if (!box) throw std::runtime_error(why);
        auto* part = w.new_subobject(mesh->cls, box);
        w.set_byte(box, "Physics", 10);
        w.set_object(part, "PhysicsAsset", w.get_object(mesh, "PhysicsAsset"));
        w.set_bool(part, "BlockRigidBody", true);
        w.set_byte(part, "RBChannel", 5);
        std::memset(part->props + w.prop_of(part, "RBCollideWithChannels")->offset, 0, 4);
        MeRigidBodies scene;
        auto* body = scene.of(w, part, box);
        if (!body) throw std::runtime_error("no loose box");
        *body = {};
        if (trial != FallOn::Channel) {
            const bool on_box = trial != FallOn::WeaponOnPawn;
            GeometryCollisionWorld ground;
            const float floor = at.z - (on_box ? 230.f : 92.f);
            ground.geometry.add_box({at.x, at.y, floor - 50}, {1000, 1000, 50});
            ground.geometry.finalize();
            struct Restore {
                CollisionWorld* prev = collision_world();
                ~Restore() { set_collision_world(prev); }
            } restore;
            set_collision_world(&ground);
            constexpr float dt = 1.f / 30;
            parts->set_velocity({}, false);
            Vec3 hips{};
            auto& vm = const_cast<Vm&>(w.vm());
            CHECK(vm.register_native("Engine.Actor.PlaySound", hear_pickup));
            pickup_sounds = 0;
            w.set_bool(part, "bNotifyRigidBodyCollision", true);
            w.set_float(part, "ScriptRigidBodyCollisionThreshold", 100.f);
            w.set_object(box, "PickMesh", part);
            auto* weapon = w.get_object(pawn, "Weapon");
            if (!weapon) throw std::runtime_error("missing patrol weapon");
            pickup_cue = w.get_object(weapon, "WeaponCollisionSnd");
            CHECK(pickup_cue != nullptr);
            w.set_object(box, "CollisionSnd", pickup_cue);
            if (on_box) {
                // All the parts land on the loose box, 70 units above the only static floor.
                CHECK(body->read(nullptr, 1, {}, {180, 180, 35}));
                body->position = {at.x/50, at.y/50, (floor + 36.25f)/50};
                if (trial == FallOn::SleepingBox) scene.sleep(w, part);
                else scene.wake(part);
                CHECK_EQ(body->asleep, trial == FallOn::SleepingBox);
            } else {
                // A flat pickup across the hips. It must still be held above the floor when asleep.
                for (int i = 0; i < 240 && !parts->asleep(); ++i) tree->tick(dt);
                CHECK(parts->asleep());
                CHECK(tree->bone_transform(names().make("Hips"), 0, &hips, nullptr));
                CHECK(body->read(nullptr, 1, {}, {28, 12, 4}));
                body->position = {hips.x/50, hips.y/50, (hips.z + 45)/50};
                scene.wake(part);
            }
            bool hit = false, stayed = true;
            int heard = 0;
            for (int i = 0; i < 240; ++i) {
                scene.step(w, dt);
                hit |= scene.pair_tests() > 0 && !parts->asleep() && !body->asleep;
                tree->tick(dt);
                if (i == 149) heard = pickup_sounds;
                if (i >= 149) stayed &= body->asleep && parts->asleep() && pickup_sounds == heard;
            }
            std::printf("    hit=%d sounds=%d ragdoll asleep=%d pickup asleep=%d above floor=%.2f\n",
                        hit, heard, parts->asleep(), body->asleep, body->position.z * 50 - floor);
            pickup_cue = nullptr;
            CHECK(hit);
            CHECK(stayed);
            if (on_box) {
                CHECK(tree->bone_transform(names().make("Hips"), 0, &hips, nullptr));
                const float top = body->position.z * 50 + 35;
                std::printf("    top above floor=%.2f hips above top=%.2f\n", top - floor, hips.z - top);
                CHECK(top - floor > 65);
                CHECK(hips.z > top && hips.z < top + 40);
            } else {
                CHECK(heard > 0);
                CHECK(body->position.z * 50 - floor > 12);
            }
            CHECK_EQ(scene.awake(), 0u);
            CHECK_EQ(scene.pair_tests(), 0u);
            return;
        }
        CHECK(body->read(nullptr, 1, {}, {32, 32, 40}));
        for (bool on : {false, true}) {
            CHECK(w.event_parms(mesh, "SetRBCollidesWithChannel", [&](Function* fn, uint8_t* args) {
                for (auto* p : fn->own_props) {
                    if (p->pk == PropKind::Byte) args[p->offset] = 5;
                    if (p->pk == PropKind::Bool) bool_set(p, args + p->offset, on);
                }
            }));
            parts->sleep();
            body->position = {at.x/50, at.y/50, at.z/50};
            body->velocity = {3, 0, 0};
            scene.wake(part);
            scene.step(w, .01f);
            CHECK_EQ(!parts->asleep(), on);
            CHECK_EQ(scene.pair_tests() > 0, on);
            float fastest = 0;
            for (size_t i = 0; i < parts->body_count(); ++i)
                fastest = std::max(fastest, std::abs(parts->body_velocity(i).x));
            CHECK_EQ(fastest > 0, on);
        }
    });
}

TEST(me_sp01_bot_full_ragdoll_takes_loose_channel) { fallen_pickup(FallOn::Channel); }
TEST(me_sp01_bot_full_ragdoll_sleeps_with_a_dropped_weapon) { fallen_pickup(FallOn::WeaponOnPawn); }
TEST(me_sp01_bot_full_ragdoll_sleeps_on_a_loose_box) { fallen_pickup(FallOn::Box); }
TEST(me_sp01_bot_full_ragdoll_sleeps_on_a_loose_box_already_asleep) { fallen_pickup(FallOn::SleepingBox); }

// A blast and a field take a figure that fell part by part (0x00d48ab0, 0x00d4b930), and one that stands not at all.
TEST(me_sp01_bot_dead_body_is_blown_part_by_part) {
    patrol_case([](World& w, sp01::Session& s, Object*) {
        LooseNewWay way;
        CHECK(w.kismet()->activate_input(pt2(w, 8169), 0));
        patrol_ticks(s, 7 + kSetup);
        auto* pawn = w.get_object(pt2(w, 8521), "ObjValue");
        if (!pawn) throw std::runtime_error("missing patrol bot");
        auto* mesh = w.get_object(pawn, "Mesh3p");
        auto* tree = animtree_runtime(w, mesh);
        const auto blast = [&](Vec3 origin, float radius, float strength, bool speed) {
            CHECK(w.event_parms(mesh, "AddRadialImpulse", [&](Function* fn, uint8_t* args) {
                float numbers[] = {radius, strength};
                size_t next = 0;
                for (auto* p : fn->own_props) {
                    if (!(p->prop_flags & CPF_Parm)) continue;
                    if (p->pk == PropKind::Struct) std::memcpy(args + p->offset, &origin, sizeof origin);
                    if (p->pk == PropKind::Float && next < 2) std::memcpy(args + p->offset, &numbers[next++], sizeof(float));
                    if (p->pk == PropKind::Bool) bool_set(p, args + p->offset, speed);
                }
            }));
        };
        const Vec3 at = w.get_vec(pawn, "Location");
        blast(at, 500, 300, true);
        CHECK(!tree->ragdoll());
        const int32_t none = 0;
        std::memcpy(pawn->props + w.prop_of(pawn, "Health")->offset, &none, sizeof none);
        w.set_float(mesh, "PhysicsWeight", 1.f);
        patrol_ticks(s, 1);
        auto* parts = tree->ragdoll();
        CHECK(parts && parts->body_count() == 16);
        if (!parts) return;
        std::vector<Vec3> was;
        const auto keep = [&] { was.clear(); for (size_t i = 0; i < parts->body_count(); ++i) was.push_back(parts->body_velocity(i)); };
        const auto gain = [&](size_t i) { const Vec3 v = parts->body_velocity(i); return std::sqrt((v.x-was[i].x)*(v.x-was[i].x) + (v.y-was[i].y)*(v.y-was[i].y) + (v.z-was[i].z)*(v.z-was[i].z)); };
        keep();
        blast({at.x - 100, at.y, at.z}, 1000, 300, true);
        for (size_t i = 0; i < parts->body_count(); ++i) CHECK_NEAR(gain(i), 300.f, .01f);  // a change of speed, the same for each
        CHECK(parts->body_velocity(0).x > was[0].x);
        keep();
        blast({at.x - 100, at.y, at.z}, 1000, 300, false);
        for (size_t i = 0; i < parts->body_count(); ++i) CHECK_NEAR(gain(i) * parts->body_mass(i), 300.f, .05f);
        keep();
        blast({at.x - 5000, at.y, at.z}, 1000, 300, true);
        for (size_t i = 0; i < parts->body_count(); ++i) CHECK_EQ(gain(i), 0.f);
        // A lift of 50 newtons on every part, for its own channel.
        MeForceField field;
        field.bodies = true;
        field.channels = 1u << 2;
        field.cylinder.base = {at.x, at.y, at.z - 1000};
        field.cylinder.axis = {0, 0, 2000};
        field.cylinder.radius = field.cylinder.top_radius = 2000;
        field.cylinder.lift = 50;
        CHECK(!parts->drive({field}, 3, false));
        CHECK(parts->drive({field}, 2, false));
        CHECK(!parts->drive({}, 2, false));
        parts->set_velocity({10, 20, 30}, false);
        for (size_t i = 0; i < parts->body_count(); ++i) CHECK_EQ(parts->body_velocity(i).y, 20.f);
        parts->sleep();
        CHECK(parts->asleep());
        parts->wake();
        CHECK(!parts->asleep());
    });
}

// A policeman who falls dead makes no sound. Dying.RigidBodyCollision has three, for a speed over 200, 300 and 500 units a second, but it
// reads the second side of the contact. MEASURED on the PC (reports/ragdoll-pc/parapet-landing.tsv): he is the first side in all 8
// contacts with the ground, the ground has a speed of 0, and none of the three sounds is played.
std::vector<std::string> fall_sounds;
std::string fall_cues[3];  // soft, medium, hard: a step that he still plays is no fall
void hear_fall(Vm& vm, Frame& f, Object*, uint8_t*) {
    auto* cue = vm.get_object(f);
    for (int i = 0; i < 3; ++i) (void)vm.get_bool(f);
    Vec3 at{};
    vm.get_struct(f, &at, sizeof at);
    for (int i = 0; i < 2; ++i) (void)vm.get_bool(f);
    vm.finish(f);
    const std::string name = cue ? names().str(cue->name) : "none";
    if (std::find(std::begin(fall_cues), std::end(fall_cues), name) != std::end(fall_cues)) fall_sounds.push_back(name);
}

TEST(me_sp01_bot_dead_body_lands_without_a_sound_as_on_the_pc) {
    patrol_case([](World& w, sp01::Session& s, Object*) {
        stream_factory_floor(s);
        CHECK(w.kismet()->activate_input(pt2(w, 8169), 0));
        patrol_ticks(s, 7 + kSetup);
        auto* pawn = w.get_object(pt2(w, 8521), "ObjValue");
        if (!pawn) throw std::runtime_error("missing patrol bot");
        auto* mesh = w.get_object(pawn, "Mesh3p");
        CHECK(mesh == w.get_object(pawn, "Mesh"));
        auto* tree = animtree_runtime(w, mesh);
        auto& vm = const_cast<Vm&>(w.vm());
        CHECK(vm.register_native("Engine.Actor.PlaySound", hear_fall));
        const int32_t none = 0;
        std::memcpy(pawn->props + w.prop_of(pawn, "Health")->offset, &none, sizeof none);
        CHECK(!w.get_bool(mesh, "bNotifyRigidBodyCollision"));
        vm.goto_state(pawn, names().make("Dying"), Name{}, false, false);
        CHECK(w.get_bool(mesh, "bNotifyRigidBodyCollision"));
        CHECK_EQ(w.get_float(mesh, "ScriptRigidBodyCollisionThreshold"), 150.f);
        const std::string hard = names().str(w.get_object(pawn, "BodyFallHard")->name), medium = names().str(w.get_object(pawn, "BodyFallMedium")->name),
                          soft = names().str(w.get_object(pawn, "BodyFallSoft")->name);
        fall_cues[0] = soft, fall_cues[1] = medium, fall_cues[2] = hard;
        // The 8 contacts of the PC, through the script: silent as they are, and heard with the two sides changed, so the script listens.
        struct Contact { float normal, speed; };
        const Contact pc[] = {{1.00000012f, -181.744736f}, {1.00000119f, -232.214706f}, {.652069628f, -228.598831f}, {.325065881f, -227.896851f},
                              {0, -290.782471f}, {0, -308.928284f}, {.999999285f, -222.654205f}, {.980313897f, -346.321136f}};
        for (const bool changed : {false, true}) {
            fall_sounds.clear();
            for (const auto& c : pc) {
                MeContactInfo info{w.get_vec(pawn, "Location"), {0, 0, c.normal}, {}};
                info.speeds[changed] = {0, 0, c.speed};
                CHECK(w.event_parms(pawn, "RigidBodyCollision", [&](Function* fn, uint8_t* parms) { me_tell_components(fn, parms, mesh, nullptr, &info); }));
            }
            CHECK_EQ(fall_sounds.size(), size_t(changed ? 4 : 0));
        }
        const auto falls = [&](float speed, bool whole) {
            w.set_float(mesh, "PhysicsWeight", 0.f);
            patrol_ticks(s, 1);
            CHECK(!tree->ragdoll());
            w.set_float(mesh, "PhysicsWeight", 1.f);
            patrol_ticks(s, 1);
            fall_sounds.clear();
            auto* parts = tree->ragdoll();
            CHECK(parts && parts->body_count() == 16);
            if (!parts) return;
            if (whole) parts->set_velocity({0, 0, speed}, false);
            size_t landings = 0;  // contacts that the script would play a sound for, had it read the other side
            for (int i = 0; i < 240; ++i) {
                patrol_ticks(s, 1);
                for (const auto& touch : parts->touches()) landings += std::fabs(touch.normal.z) > .5f && touch.speed.z < -200.f;
            }
            std::printf("    %s %.0f: %zu landings, %zu sounds\n", whole ? "thrown down at" : "falls from", speed, landings, fall_sounds.size());
            CHECK(landings > 0);
            CHECK(fall_sounds.empty());
        };
        falls(0, false);
        falls(-700, true);
    });
}

// ATdBotPawn::TdSetRotation (01232EE0) sets the way he walks and stops his
// turn before the body turns: the end of a turn on the spot relies on both.
TEST(me_sp01_bot_heading_follows_a_set_rotation) {
    patrol_case([](World& w, sp01::Session& s, Object*) {
        CHECK(w.kismet()->activate_input(pt2(w, 8169), 0));
        patrol_ticks(s, 7 + kSetup);
        auto* pawn = w.get_object(pt2(w, 8521), "ObjValue");
        if (!pawn) throw std::runtime_error("missing patrol bot");
        const auto* turn = pawn->cls->find_prop(names().make("CurrentRotationSpeed"));
        if (!turn) throw std::runtime_error("CurrentRotationSpeed");
        for (int yaw : {0, 8192, 16384, 40000}) {
            const int32_t turning = 900;
            std::memcpy(pawn->props + turn->offset, &turning, sizeof turning);
            w.set_vec(pawn, "DirectionOfMovement", {0, -1, 0});
            const Rot3 heading{0, yaw, 0};
            CHECK(w.event_parms(pawn, "TdSetRotation", [&](Function* fn, uint8_t* args) {
                auto* p = fn->find_prop(names().make("NewRotation"));
                if (!p || p->size() != sizeof heading) throw std::runtime_error("NewRotation");
                std::memcpy(args + p->offset, &heading, sizeof heading);
            }, {}, true));
            const auto way = w.get_vec(pawn, "DirectionOfMovement");
            const float angle = yaw * 6.2831853f / 65536.f;
            CHECK_NEAR(way.x, std::cos(angle), .001f);
            CHECK_NEAR(way.y, std::sin(angle), .001f);
            CHECK_NEAR(way.z, 0.f, .001f);
            CHECK_EQ(w.get_rot(pawn, "Rotation").yaw, yaw);
            int32_t speed = -1;
            std::memcpy(&speed, pawn->props + turn->offset, sizeof speed);
            CHECK_EQ(speed, 0);
        }
    });
}

// 00EFE520. A policeman who walks backwards into a wall gives up that walk (TdAIController.NotifyHitWall). He does not when he
// walks forward, nor when the wall is beside his way: AIController.MinHitWall is -0.5.
TEST(me_a_policeman_who_backs_into_a_wall_gives_up_the_walk) {
    struct Case { int action; float side; bool given_up; };
    for (const Case c : {Case{2, 0, true}, Case{0, 0, false}, Case{2, 900, false}}) patrol_case([&](World& w, sp01::Session& s, Object*) {
        CHECK(w.kismet()->activate_input(pt2(w, 8169), 0));
        patrol_ticks(s, 7 + kSetup);
        auto* pawn = w.get_object(pt2(w, 8521), "ObjValue");
        auto* bot = w.get_object(pawn, "Controller");
        Object* owner = nullptr;
        for (auto* a : w.actors())
            if (!owner && a && w.get_bool(a, "bWorldGeometry") && w.get_bool(a, "bCollideActors") && !w.get_bool(a, "bDeleteMe")) owner = a;
        if (!pawn || !bot || !owner) throw std::runtime_error("missing patrol bot");
        const auto from = w.get_vec(pt2(w, 7717), "Location");
        const auto half = actor_shape(w, pawn).half_extent;
        GeometryCollisionWorld scene;
        scene.geometry.add_box({from.x, from.y, from.z - half.z - 7.f}, {3000, 3000, 5}, owner, nullptr, CollisionSource::Box);
        scene.geometry.add_box({from.x + half.x + 45.f, from.y, from.z}, {5, 3000, 500}, owner, nullptr, CollisionSource::Box);
        scene.geometry.finalize();
        struct Restore {
            CollisionWorld* prev = collision_world();
            ~Restore() { set_collision_world(prev); }
        } restore;
        set_collision_world(&scene);
        const float length = std::sqrt(300.f * 300.f + c.side * c.side);
        const Vec3 way{300.f / length, c.side / length, 0};
        w.set_vec(pawn, "Location", from);
        w.set_vec(pawn, "Velocity", {way.x * 300.f, way.y * 300.f, 0});
        w.set_byte(pawn, "CurrentWalkingState", 2);
        w.set_vec(pawn, "DirectionOfMovement", way);
        w.set_byte(pawn, "MovementState", 1);
        w.set_byte(pawn, "Physics", 1);
        w.set_bool(pawn, "bAIIgnoreMoveInput", false);
        w.set_object(bot, "PathLimits", nullptr);
        w.set_byte(bot, "CurrentAdvanceAction", uint8_t(c.action));
        const Vec3 point{from.x + 300.f, from.y + c.side, from.z};
        CHECK(w.event_parms(bot, "MoveTo", [&](Function* fn, uint8_t* args) {
            std::memcpy(args + fn->find_prop(names().make("NewDestination"))->offset, &point, sizeof point);
        }, {}, true));
        CHECK(bot_query<int32_t>(w, bot, "InLatentExecution", 501));
        bool walks = true;
        for (int i = 0; i < 12 && walks; ++i) {
            tick_pawn(w, pawn, 1.f / 30.f);
            walks = bot_query<int32_t>(w, bot, "InLatentExecution", 501) != 0;
        }
        const auto at = w.get_vec(pawn, "Location");
        std::printf("    action %d side %.0f: went %.1f %.1f %.1f, walks %d\n", c.action, double(c.side), double(at.x - from.x),
                    double(at.y - from.y), double(at.z - from.z), int(walks));
        CHECK(at.x - from.x > 30.f);  // he met the wall
        CHECK_EQ(walks, !c.given_up);
        // 00EFEF3E: the step that met the wall comes down to the ground, unless the controller took it.
        CHECK_EQ(at.z < from.z, c.action == 0);
    });
}

TEST(me_sp01_bot_latent_motion) {
    patrol_case([](World& w, sp01::Session& s, Object* player) {
        CHECK(w.kismet()->activate_input(pt2(w, 8169), 0));
        patrol_ticks(s, 7 + kSetup);
        auto* pawn = w.get_object(pt2(w, 8521), "ObjValue");
        auto* bot = w.get_object(pawn, "Controller");
        if (!pawn || !bot) throw std::runtime_error("missing patrol bot");
        auto* start = pt2(w, 7717);
        auto* end = pt2(w, 7850);
        const auto from = w.get_vec(start, "Location");
        w.set_vec(pawn, "Location", from);
        // Already running: from rest a clip would start him first (43).
        w.set_vec(pawn, "Velocity", {500, 0, 0});
        w.set_byte(pawn, "CurrentWalkingState", 2);
        w.set_vec(pawn, "DirectionOfMovement", {1, 0, 0});
        w.set_byte(pawn, "MovementState", 1);
        w.set_byte(pawn, "Physics", 1);
        w.set_bool(pawn, "bAIIgnoreMoveInput", false);
        w.set_float(pawn, "ThisTick", 1.f / 30.f);
        w.set_object(bot, "PathLimits", nullptr);
        auto poll = [&](int id) {
            const auto* frame = w.vm().current_state_frame(bot);
            if (!frame || !frame->latent || frame->latent_id != id) throw std::runtime_error("missing move poll");
            return frame->latent(1.f / 30.f);
        };
        auto move = [&](const char* command, const char* field, const auto& value) {
            CHECK(w.event_parms(bot, command, [&](Function* fn, uint8_t* args) {
                auto* p = fn->find_prop(names().make(field));
                if (!p || p->size() != sizeof value) throw std::runtime_error(field);
                std::memcpy(args + p->offset, &value, sizeof value);
            }, {}, true));
        };
        w.set_bool(bot, "bIgnoreMovementFocus", false);
        const Vec3 point{from.x + 432.f, from.y, from.z};
        move("MoveTo", "NewDestination", point);
        CHECK(!w.get_object(bot, "MoveTarget"));
        // 432 units at the 500 of the template, not at the 720 of the class.
        const float timeout = .5f + 432.f * 2.f / (.6f * 500.f);
        CHECK_NEAR(w.get_float(bot, "MoveTimer"), timeout, .0001f);
        CHECK_NEAR(w.get_vec(bot, "Destination").x, point.x, .01f);
        CHECK_NEAR(w.get_vec(bot, "FocalPoint").x, point.x, .01f);
        CHECK(bot_query<int32_t>(w, bot, "InLatentExecution", 501));
        CHECK(!bot_query<int32_t>(w, bot, "InLatentExecution", 503));
        CHECK(w.get_vec(pawn, "Acceleration").x > 0.f);
        w.set_vec(bot, "AdjustLoc", from);
        w.set_bool(bot, "bAdjusting", true);
        CHECK(!poll(501));
        CHECK(!w.get_bool(bot, "bAdjusting"));
        // PollMoveTo (00FA36C4) reads +1DC. The possessed pawn spends
        // the frame at 00EFAEA9..B5, even while falling. Only PHYS_None
        // instead uses TickSpecial (00B52DC1..DF).
        CHECK_NEAR(w.get_float(bot, "MoveTimer"), timeout, .0001f);
        tick_pawn(w, pawn, 1.f / 30.f);
        CHECK_NEAR(w.get_float(bot, "MoveTimer"), timeout - 1.f/30.f, .0001f);
        w.set_float(bot, "MoveTimer", .001f);
        w.set_byte(pawn, "Physics", 2);
        tick_pawn(w, pawn, 1.f / 30.f);
        CHECK_NEAR(w.get_float(bot, "MoveTimer"), .001f - 1.f/30.f, .0001f);
        w.set_byte(pawn, "Physics", 2);
        CHECK(!poll(501));
        w.set_byte(pawn, "Physics", 1);
        CHECK(poll(501));

        move("MoveToward", "NewTarget", player);
        CHECK_NEAR(w.get_float(bot, "MoveTimer"), 1.2f, .0001f);
        CHECK(w.get_object(bot, "Focus") == player);
        CHECK(bot_query<int32_t>(w, bot, "InLatentExecution", 503));
        w.set_object(bot, "MoveTarget", nullptr);
        CHECK(poll(503));

        me_set_bot_anchor(w, pawn, start);
        w.set_object(bot, "MoveGoal", end);
        auto* first = bot_query<Object*>(w, bot, "FindPathToward", end);
        CHECK(first == pt2(w, 7706));
        auto cache = apt::property(bot, "RouteCache");
        CHECK_EQ(cache.array().num, 5);
        auto* second = cache.element(1).object();
        CHECK(w.event(bot, "OccupyPath"));
        const int usage = read_int_prop(w, first, "UsageCount");
        const int next_usage = read_int_prop(w, second, "UsageCount");
        // A link counts only while he is on it (00FA0C30): not from where he stands now, but from its middle.
        move("MoveToward", "NewTarget", first);
        CHECK(!w.get_object(bot, "CurrentPath"));
        CHECK(!w.get_object(bot, "NextRoutePath"));
        const Vec3 one = w.get_vec(start, "Location"), two = w.get_vec(first, "Location"), stood = w.get_vec(pawn, "Location");
        w.set_vec(pawn, "Location", {(one.x + two.x) / 2.f, (one.y + two.y) / 2.f, (one.z + two.z) / 2.f});
        move("MoveToward", "NewTarget", first);
        w.set_vec(pawn, "Location", stood);
        CHECK(w.get_object(bot, "CurrentPath") != nullptr);
        CHECK(w.get_object(bot, "NextRoutePath") != nullptr);
        CHECK(!poll(503));
        // Not on the very point: the PC ends the move there and keeps the route.
        auto near_first = w.get_vec(first, "Location");
        near_first.x -= 3.f;
        w.set_vec(pawn, "Location", near_first);
        CHECK(poll(503));
        CHECK_EQ(cache.array().num, 4);
        CHECK_EQ(read_int_prop(w, first, "UsageCount"), usage - 1);
        CHECK_EQ(read_int_prop(w, second, "UsageCount"), next_usage);
        CHECK(w.get_bool(bot, "bSkipPathFind"));
        CHECK(w.get_bool(pawn, "bForceKeepAnchor"));
        CHECK(w.get_object(pawn, "Anchor") == first);
        CHECK(w.get_object(bot, "OldMoveTarget") == first);
        CHECK(w.get_object(bot, "MoveTarget") == second);
        CHECK(cache.element(0).object() == second);
        CHECK(w.event(bot, "UnoccupyPath"));
        const auto origin = w.get_vec(pawn, "Location");
        w.set_bool(bot, "bFirstDestination", false);
        move("TdMoveTo", "NewDestination", point);
        CHECK_EQ(cache.array().num, 0);
        CHECK(w.get_bool(bot, "bFirstDestination"));
        CHECK_NEAR(w.get_vec(bot, "StartingLocation").x, origin.x, .01f);
        CHECK_NEAR(w.get_vec(bot, "StartingLocation").y, origin.y, .01f);
        CHECK_NEAR(w.get_vec(bot, "Destination").x, point.x, .01f);
        CHECK(bot_query<int32_t>(w, bot, "InLatentExecution", 501));
    });
}

// 011E7EC0 and 011EAC10. No node within 1200: he goes back to the nearest one if the player does not look, and only from the ground.
TEST(me_sp01_bot_lost_far_from_the_nodes_comes_back) {
    patrol_case([](World& w, sp01::Session& s, Object* player) {
        without_intro(w);
        CHECK(w.kismet()->activate_input(pt2(w, 8169), 0));
        patrol_ticks(s, 7 + kSetup);
        auto* pawn = w.get_object(pt2(w, 8521), "ObjValue");
        auto* bot = w.get_object(pawn, "Controller");
        auto* pc = player ? w.get_object(player, "Controller") : nullptr;
        if (!pawn || !bot || !pc) throw std::runtime_error("missing patrol bot");
        w.set_object(bot, "Player", player);
        w.set_object(bot, "PlayerController", pc);
        w.set_bool(bot, "scriptingActivated", false);
        auto lost = w.get_vec(pt2(w, 7717), "Location");
        lost.z += 9000.f;
        const auto search = [&](int state) {
            w.set_vec(pawn, "Location", lost);
            me_set_bot_anchor(w, pawn, nullptr);
            w.set_byte(pawn, "MovementState", uint8_t(state));
            CHECK(w.event(bot, "UpdateAnchor"));
            return w.get_object(pawn, "Anchor");
        };
        CHECK(!search(2));
        CHECK_EQ(w.get_vec(pawn, "Location").z, lost.z);
        auto* camera = w.get_object(pc, "PlayerCamera");  // its last picture faces him
        w.set_object(pc, "PlayerCamera", nullptr);
        for (auto* o : {pc, player}) w.set_rot(o, "Rotation", {});
        auto* node = search(1);
        CHECK(node && node == me_nearest_anchor(w, bot));
        CHECK(w.get_vec(pawn, "Location").z < lost.z - 1200.f);
        w.set_object(pc, "PlayerCamera", camera);
        CHECK(!search(1));
        CHECK_EQ(w.get_vec(pawn, "Location").z, lost.z);
    });
}

// 011E86C0. A noise reaches a policeman only while he has no enemy, and only from as far as his own threshold (5000) times the
// root of its loudness. The alertness, 100 for every policeman, plays no part.
TEST(me_a_policeman_with_an_enemy_hears_nothing) {
    patrol_case([](World& w, sp01::Session& s, Object* player) {
        CHECK(w.kismet()->activate_input(pt2(w, 8169), 0));
        patrol_ticks(s, 7 + kSetup);
        auto* pawn = w.get_object(pt2(w, 8521), "ObjValue");
        auto* bot = w.get_object(pawn, "Controller");
        auto* team = bot ? w.get_object(bot, "Team") : nullptr;
        if (!pawn || !bot || !team || !player) throw std::runtime_error("missing patrol bot");
        CHECK_EQ(w.get_float(pawn, "HearingThreshold"), 5000.f);
        w.set_bool(bot, "scriptingActivated", false);
        w.set_bool(bot, "EnemyVisible", false);
        const auto at = w.get_vec(pawn, "Location");
        const auto hears = [&](Object* enemy, float away, float loudness) {
            w.set_vec(player, "Location", {at.x + away, at.y, at.z});
            w.set_float(player, "noise1time", -1.f);
            w.set_float(player, "noise2time", -1.f);
            w.set_object(bot, "Enemy", enemy);
            w.set_object(team, "Enemy", enemy);
            w.set_float(team, "EnemyNotSeenTime", 9.f);
            CHECK(w.event_parms(player, "MakeNoise", [&](Function* fn, uint8_t* args) {
                std::memcpy(args + fn->find_prop(names().make("Loudness"))->offset, &loudness, sizeof loudness);
            }, {}, true));
            const bool heard = w.get_float(team, "EnemyNotSeenTime") != 9.f;
            std::printf("    enemy %d, %.0f units, loudness %.2f: %s\n", enemy != nullptr, double(away), double(loudness),
                        heard ? "heard" : "not heard");
            return heard;
        };
        CHECK(hears(nullptr, 1000.f, 1.f));
        CHECK(!hears(player, 1000.f, 1.f));
        CHECK(hears(nullptr, 2400.f, .25f));
        CHECK(!hears(nullptr, 2600.f, .25f));
        w.set_bool(bot, "bUsePlayerHearing", true);
        CHECK(!hears(nullptr, 1000.f, 1.f));
        w.set_bool(bot, "bUsePlayerHearing", false);
        CHECK(hears(nullptr, 1000.f, 1.f));
    });
}

// 01238760 and 011EFCA0. The script marks a landing. In the next tick of the walk the mark goes, and with it the nodes that he
// passed in the air. A node far in front of him stays.
TEST(me_a_policeman_who_landed_drops_the_nodes_he_passed) {
    patrol_case([](World& w, sp01::Session& s, Object*) {
        CHECK(w.kismet()->activate_input(pt2(w, 8169), 0));
        patrol_ticks(s, 7 + kSetup);
        auto* pawn = w.get_object(pt2(w, 8521), "ObjValue");
        auto* bot = w.get_object(pawn, "Controller");
        if (!pawn || !bot) throw std::runtime_error("missing patrol bot");
        auto* start = pt2(w, 7717);
        auto* end = pt2(w, 7850);
        w.set_vec(pawn, "Location", w.get_vec(start, "Location"));
        w.set_vec(pawn, "Velocity", {});
        w.set_byte(pawn, "MovementState", 1);
        w.set_byte(pawn, "Physics", 1);
        w.set_bool(pawn, "bAIIgnoreMoveInput", false);
        w.set_float(pawn, "ThisTick", 1.f / 30.f);
        w.set_object(bot, "PathLimits", nullptr);
        me_set_bot_anchor(w, pawn, start);
        w.set_object(bot, "MoveGoal", end);
        auto* first = bot_query<Object*>(w, bot, "FindPathToward", end);
        const auto cache = apt::property(bot, "RouteCache");
        const int nodes = cache.array().num;
        CHECK(first && nodes > 2);
        if (!first || nodes <= 2) return;
        // The third one may not be passed, so he keeps the second.
        for (int i = 0; i < nodes; ++i) w.set_bool(cache.element(i).object(), "bIsSkippable", i != 2);
        auto* second = cache.element(1).object();
        CHECK(w.event_parms(bot, "MoveToward", [&](Function* fn, uint8_t* args) {
            std::memcpy(args + fn->find_prop(names().make("NewTarget"))->offset, &first, sizeof first);
        }, {}, true));
        const auto lands = [&](float before, Object* faces) {  // so far before the first node, on the way to the second one
            const auto a = w.get_vec(first, "Location"), b = w.get_vec(second, "Location");
            const float x = b.x - a.x, y = b.y - a.y, n = std::sqrt(x * x + y * y);
            const Vec3 at{a.x - x / n * before, a.y - y / n * before, a.z}, to = w.get_vec(faces, "Location");
            w.set_vec(pawn, "Location", at);
            w.set_rot(pawn, "Rotation", {0, int(std::atan2(to.y - at.y, to.x - at.x) * 10430.378f), 0});
            w.set_bool(bot, "bLandingDone", true);
            const auto* frame = w.vm().current_state_frame(bot);
            if (!frame || !frame->latent || frame->latent_id != 503) throw std::runtime_error("missing move poll");
            const bool done = frame->latent(1.f / 30.f);
            CHECK(!w.get_bool(bot, "bLandingDone"));
            std::printf("    %.0f before the node: done %d, %d nodes of %d\n", double(before), done, cache.array().num, nodes);
            return done;
        };
        CHECK(!lands(300.f, first));
        CHECK_EQ(cache.array().num, nodes);
        CHECK(lands(-60.f, second));
        CHECK_EQ(cache.array().num, nodes - 1);
        CHECK(w.get_object(pawn, "Anchor") == first);
        CHECK(w.get_object(bot, "MoveTarget") == second);
    });
}

TEST(me_sp01_bot_directed_routes_and_usage) {
    patrol_case([](World& w, sp01::Session& s, Object*) {
        CHECK(w.kismet()->activate_input(pt2(w, 8169), 0));
        patrol_ticks(s, 7 + kSetup);
        auto* pawn = w.get_object(pt2(w, 8521), "ObjValue");
        auto* bot = w.get_object(pawn, "Controller");
        if (!pawn || !bot) throw std::runtime_error("missing patrol bot");
        struct Route { int start, end, first, hops, cost, radius; };
        // Isolated searches with the pawn already at its starting point.
        // Path #7953 is proscribed even though #7652 is spatially close.
        const Route routes[] = {
            {7717, 7845, 7845, 1, 908, 0},
            {7717, 7850, 7706, 5, 2691, 250},
            {7696, 7714, 7624, 3, 1415, 250},
            {7800, 7631, 7779, 11, 7201, 72},
            {7800, 7630, 7779, 12, 8289, 72},
            {7800, 7666, 7779, 8, 3845, 72},
            {7800, 7800, 0, 0, 0, 0},
            {7800, 7652, 0, 0, 0, 0},
            {7800, 7845, 0, 0, 0, 0},
        };
        w.set_vec(pawn, "Velocity", {});
        w.set_object(bot, "PathLimits", nullptr);
        // Compare every write for successful, failed and trivial searches.
        float last_cost = w.get_float(bot, "RouteDist");
        auto* last_goal = w.get_object(bot, "RouteGoal");
        for (auto r : routes) {
            auto* start = pt2(w, r.start);
            auto* goal = pt2(w, r.end);
            const auto from = w.get_vec(start, "Location");
            w.set_vec(pawn, "Location", from);
            me_set_bot_anchor(w, pawn, start);
            w.set_object(bot, "MoveGoal", goal);
            auto* transient = w.prop_of(start, "TransientCost");
            CHECK(transient && transient->pk == PropKind::Int);
            int32_t extra = 27;
            if (r.start == 7717 && r.end == 7845)
                std::memcpy(start->props + transient->offset, &extra, sizeof extra);
            auto* first = start == goal ? bot_query<Object*>(w, bot, "FindPathTo", from) :
                                          bot_query<Object*>(w, bot, "FindPathToward", goal);
            if (r.start == 7717 && r.end == 7845) {
                CHECK_EQ(read_int_prop(w, start, "TransientCost"), 0);
                CHECK_EQ(read_int_prop(w, start, "Cost"), read_int_prop(w, start, "ExtraCost") +
                         read_int_prop(w, start, "FearCost") + extra);
            }
            auto cache = apt::property(bot, "RouteCache");
            std::printf("    route %d->%d first=%d hops=%d weight=%.0f radius=%.0f\n",
                        r.start, r.end, first ? first->export_index + 1 : 0, cache.array().num,
                        w.get_float(bot, "RouteDist"), w.get_float(pawn, "NextPathRadius"));
            CHECK(first == (r.first ? pt2(w, r.first) : nullptr));
            CHECK_EQ(cache.array().num, r.hops);
            // A search that fails leaves both as they were: only 0x011ef6a0, for a route found, writes them.
            if (r.hops) last_cost = r.cost, last_goal = goal;
            CHECK_NEAR(w.get_float(bot, "RouteDist"), last_cost, .01);
            CHECK_NEAR(w.get_float(pawn, "NextPathRadius"), r.radius, .01);
            CHECK(w.get_object(bot, "RouteGoal") == last_goal);
            if (!first || !r.hops) continue;
            CHECK(cache.element(0).object() == first);
            CHECK(cache.element(r.hops - 1).object() == goal);
            CHECK(w.event_parms(bot, "UpdateCurrentRouteDist", {}, {}, true));
            float walked = 0.f;
            Vec3 at = from;
            for (int i = 0; i < cache.array().num; ++i) {
                const auto next = w.get_vec(cache.element(i).object(), "Location");
                walked += std::hypot(next.x-at.x, next.y-at.y);
                at = next;
            }
            CHECK_NEAR(w.get_float(bot, "fCurrentRouteDistance"), walked, .01);
            const int usage = read_int_prop(w, first, "UsageCount");
            CHECK(w.event(bot, "OccupyPath"));
            CHECK(w.event(bot, "OccupyPath"));
            CHECK_EQ(read_int_prop(w, first, "UsageCount"), usage + 1);
            CHECK(w.event(bot, "UnoccupyPath"));
            CHECK_EQ(read_int_prop(w, first, "UsageCount"), usage);
        }
        auto* start = pt2(w, 7717);
        w.set_vec(pawn, "Location", w.get_vec(start, "Location"));
        me_set_bot_anchor(w, pawn, start);
        w.set_object(bot, "MoveGoal", nullptr);
        CHECK(bot_query<int32_t>(w, bot, "ActorReachable", pt2(w, 7845)));
        CHECK(!bot_query<int32_t>(w, bot, "ActorReachable", pt2(w, 7850)));
        CHECK(bot_query<int32_t>(w, pawn, "ReachedPoint", w.get_vec(start, "Location")));
        auto end = w.get_vec(pt2(w, 7850), "Location");
        CHECK(!bot_query<int32_t>(w, pawn, "ReachedPoint", end));
        CHECK(bot_query<Object*>(w, bot, "FindPathTo", end) == pt2(w, 7706));
    });
}

// Behavioral coverage for the AI combat natives: once a bot faces the player
// inside its weapon's combat range, the per-tick enemy tracking on the AI
// controller must produce the distances/directions the scripts consume, and
// the firing-state classification must follow the PC rules (combat range at
// 800 units with the default combat weapon table).
TEST(me_sp01_bot_combat_distances_and_firing_state) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    CHECK(data && stage);
    if (!data || !stage) return;
    const std::string root(stage);
    const auto levels = sp01::read_levels(root + "/zone0.levels");
    MeRuntime rt;
    sp01::boot(rt, data, root + "/plain", levels, "FRA");
    sp01::Session session(rt);
    session.prepare(levels, root);
    const auto game = session.start();
    CHECK(game.error.empty());
    auto& w = session.scene.world;
    without_intro(w);
    auto& k = *w.kismet();

    stream_factory_floor(session);
    auto* base = w.linker().find_class("Engine.SeqAct_ActorFactory");
    PadSample pad;
    pad.dt = 1.f / 60;
    for (bool recycle : {false, true}) {
        for (auto* seq : k.sequences())
            for (auto* node : k.sequence_objects(seq))
                if (base && node && node->cls && node->is_a(base) &&
                    k.variables_matching(node, nullptr, "RecycleBot 1").empty() != recycle)
                    k.activate_input(node, 0);
        for (int i = 0; i < 120; ++i) CHECK(session.tick(pad));
    }

    Object* bot = nullptr, *ctrl = nullptr;
    auto* bot_cls = w.linker().find_class("TdGame.TdBotPawn");
    for (const auto& pair : k.spawned())
        if (pair.pawn && pair.controller && bot_cls && pair.pawn->is_a(bot_cls)) {
            bot = pair.pawn;
            ctrl = pair.controller;
            break;
        }
    CHECK(bot != nullptr && ctrl != nullptr && game.pawn != nullptr);
    if (!bot || !ctrl || !game.pawn) return;

    // The factory spawn chain must equip the bots: SetupTemplate is designed
    // by retail as a multi-phase setup re-invoked from streaming completion
    // callbacks, ending with the inventory, weapon selection and combat
    // senses populated.
    int teams = 0, weapons = 0, total = 0, fully_setup = 0;
    for (const auto& pair : k.spawned()) {
        if (!pair.controller) continue;
        ++total;
        if (w.get_object(pair.controller, "Team")) ++teams;
        if (w.get_object(pair.pawn, "MyWeapon") || w.get_object(pair.pawn, "Weapon")) ++weapons;
        if (read_int_prop(w, pair.pawn, "SetupTemplateCount") >= 4) ++fully_setup;
    }
    std::printf("    combat-setup controllers=%d teams=%d weapons=%d setup-complete=%d\n",
                total, teams, weapons, fully_setup);
    CHECK_EQ(total, 15);  // 14 officers plus the helicopter
    CHECK_EQ(weapons, 14);
    CHECK_EQ(teams, 14);
    CHECK_EQ(fully_setup, 14);

    // Put the bot 800 units in front of the player (inside the default
    // CombatRange_Max=3000, outside the 240000 near threshold squared) and
    // make the player its enemy.
    const Vec3 pp = w.get_vec(game.pawn, "Location");
    w.set_vec(bot, "Location", {pp.x + 800.f, pp.y, pp.z});
    w.set_object(ctrl, "Enemy", game.pawn);
    for (int i = 0; i < 30; ++i) CHECK(session.tick(pad));

    const float dist_sq = w.get_float(ctrl, "EnemyDistanceSq");
    const float dist = w.get_float(ctrl, "EnemyDistance");
    const float dist2d = w.get_float(ctrl, "EnemyDistance2d");
    const Vec3 dir = w.get_vec(ctrl, "EnemyDir");
    std::printf("    enemy-tracking sq=%.1f dist=%.1f dist2d=%.1f dir=(%.3f,%.3f,%.3f) mood=%d range=%d\n",
                dist_sq, dist, dist2d, dir.x, dir.y, dir.z,
                int(w.get_byte(bot, "FiringMood")), int(w.get_byte(bot, "FiringRange")));
    std::printf("    burst min=%d max=%d delay=(%.2f,%.2f)\n",
                read_int_prop(w, bot, "CurrentBurstMin"), read_int_prop(w, bot, "CurrentBurstMax"),
                w.get_float(bot, "BurstDelayMin"), w.get_float(bot, "BurstDelayMax"));

    // The enemy vector maintenance runs in PostSuperTick every tick.
    // He has started to run at the player: compared with the places now.
    const Vec3 to = w.get_vec(game.pawn, "Location"), me = w.get_vec(bot, "Location");
    const float flat = std::hypot(to.x - me.x, to.y - me.y);
    CHECK(flat > 500.f && flat < 900.f);
    CHECK_NEAR(dist2d, flat, 25.f);  // from eyes to eyes, hers ahead of her body
    CHECK(dist >= dist2d && dist < dist2d + 20.f);
    CHECK_NEAR(dist_sq, dist * dist, 1.f);
    // Direction bot -> enemy is -X here, normalized.
    CHECK(dir.x < -0.95f);
    CHECK(dir.z > -0.2f && dir.z < 0.2f);
    // The firing-state classification populated the burst table from the
    // equipped weapon.
    CHECK(read_int_prop(w, bot, "CurrentBurstMin") >= 1);
    CHECK(read_int_prop(w, bot, "CurrentBurstMax") >= read_int_prop(w, bot, "CurrentBurstMin"));
    CHECK(w.get_float(bot, "BurstDelayMin") > 0.f);

    // PC 0x011eaa60: the distances a bot keeps, from the ranges of its pawn,
    // its aggression, what it does and how it moves.
    struct Kept {
        int aggression, action;
        bool walking;
        float least, most, preferred;
    };
    const Kept kept[] = {
        {0, 0, false, 250, 1900, 700},  {0, 0, true, 250, 2300, 700},   {0, 1, false, 250, 1900, 1100},
        {0, 2, true, 400, 2300, 1100},  {1, 0, false, 250, 2500, 1100}, {1, 1, true, 250, 2900, 1100},
        {1, 2, false, 400, 2500, 1100}, {2, 0, true, 250, 999999, 999999}, {2, 2, false, 400, 999999, 999999},
    };
    w.set_bool(bot, "bForceCombatRange_Max", true);
    w.set_bool(bot, "bForceCombatRange_Preferred", true);
    w.set_float(bot, "ForcedCombatRange_Max", 1900);
    w.set_float(bot, "ForcedCombatRange_Preferred", 700);
    for (const auto& k : kept) {
        w.set_byte(ctrl, "AggressionLevel", uint8_t(k.aggression));
        w.set_byte(ctrl, "CurrentAdvanceAction", uint8_t(k.action));
        w.set_bool(bot, "bIsWalking", k.walking);
        w.event(ctrl, "UpdateCombatDistances");
        CHECK_EQ(w.get_float(ctrl, "fMinCombatDistance"), k.least);
        CHECK_EQ(w.get_float(ctrl, "fMaxCombatDistance"), k.most);
        CHECK_EQ(w.get_float(ctrl, "fPreferredCombatDistance"), k.preferred);
    }

    // 01236380: judged with no weapon in hand, he keeps his range, so that he takes the times of the weapon with it.
    auto* weapon = w.get_object(bot, "Weapon");
    CHECK(weapon && w.get_object(bot, "MyWeapon") == weapon && w.get_object(weapon, "Owner") == bot);
    w.set_byte(bot, "FiringMood", 0);
    w.set_byte(bot, "FiringRange", 2);
    w.set_float(ctrl, "EnemyDistanceSq", 100.f);
    w.set_float(bot, "BurstDelayMin", 77.f);
    w.set_object(bot, "Weapon", nullptr);
    w.event(ctrl, "UpdateFiringMood");
    CHECK_EQ(int(w.get_byte(bot, "FiringRange")), 2);
    w.set_object(bot, "Weapon", weapon);
    w.event(ctrl, "UpdateFiringMood");
    CHECK_EQ(int(w.get_byte(bot, "FiringRange")), 0);
    CHECK(w.get_float(bot, "BurstDelayMin") < 77.f);

    for (const auto& err : w.event_errors()) std::printf("    event-error %dx %s\n", err.second, err.first.c_str());
    for (const auto& miss : rt.vm->missing_natives()) std::printf("    missing-native %s\n", miss.c_str());
    CHECK(w.event_errors().empty());
    CHECK(rt.vm->missing_natives().empty());
}

// Behavioral coverage for the retail combat damage loop: a spawned bot must
// take script-driven damage through the cooked TakeDamage chain, die when its
// health is exhausted, and Faith must regenerate health after avoiding damage
// long enough, exactly as the TdPlayerPawn script drives it.
TEST(me_sp01_bot_damage_death_and_player_regen) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    CHECK(data && stage);
    if (!data || !stage) return;
    const std::string root(stage);
    const auto levels = sp01::read_levels(root + "/zone0.levels");
    MeRuntime rt;
    sp01::boot(rt, data, root + "/plain", levels, "FRA");
    sp01::Session session(rt);
    session.prepare(levels, root);
    const auto game = session.start();
    CHECK(game.error.empty());
    auto& w = session.scene.world;
    me_keep_story_input(w);
    auto& k = *w.kismet();

    auto* base = w.linker().find_class("Engine.SeqAct_ActorFactory");
    for (auto* seq : k.sequences())
        for (auto* node : k.sequence_objects(seq))
            if (base && node && node->cls && node->is_a(base)) k.activate_input(node, 0);

    PadSample pad;
    pad.dt = 1.f / 60;
    for (int i = 0; i < 120; ++i) CHECK(session.tick(pad));
    Object* bot = nullptr, *ctrl = nullptr;
    auto* bot_cls = w.linker().find_class("TdGame.TdBotPawn");
    for (const auto& pair : k.spawned())
        if (pair.pawn && pair.controller && bot_cls && pair.pawn->is_a(bot_cls)) {
            bot = pair.pawn;
            ctrl = pair.controller;
            break;
        }
    CHECK(bot && ctrl && game.pawn);
    if (!bot || !ctrl || !game.pawn) return;

    Object* dmg_type = w.linker().find_class("Engine.DamageType");
    Object* player_ctrl = w.get_object(game.pawn, "Controller");
    auto deal_damage = [&](Object* victim, int amount) {
        const Vec3 loc = w.get_vec(victim, "Location");
        return w.event_parms(victim, "TakeDamage", [&](Function* fn, uint8_t* parms) {
            for (Property* p : fn->own_props) {
                if (!(p->prop_flags & CPF_Parm) || (p->prop_flags & CPF_ReturnParm)) continue;
                const std::string pn = names().str(p->name);
                if ((pn == "Damage" || pn == "DamageAmount") && p->pk == PropKind::Int) {
                    std::memcpy(parms + p->offset, &amount, sizeof amount);
                } else if (pn == "EventInstigator" && p->pk == PropKind::Object) {
                    std::memcpy(parms + p->offset, &player_ctrl, sizeof player_ctrl);
                } else if (pn == "InstigatedBy" && p->pk == PropKind::Object) {
                    // UE3 TakeDamage's InstigatedBy is the instigating Controller;
                    // the script dereferences it as one (InstigatedBy.Pawn).
                    std::memcpy(parms + p->offset, &player_ctrl, sizeof player_ctrl);
                } else if (pn == "HitLocation" && p->pk == PropKind::Struct) {
                    std::memcpy(parms + p->offset, &loc, sizeof loc);
                } else if (pn == "DamageType" && (p->pk == PropKind::Object || p->pk == PropKind::Class)) {
                    std::memcpy(parms + p->offset, &dmg_type, sizeof dmg_type);
                }
            }
        });
    };

    // Non-lethal damage reduces the bot's scripted health.
    const int health0 = read_int_prop(w, bot, "Health");
    CHECK(health0 > 0);
    CHECK(deal_damage(bot, 10));
    int health1 = read_int_prop(w, bot, "Health");
    std::printf("    bot-damage before=%d after10=%d dead=%d\n", health0, health1,
                int(w.get_bool(bot, "bIsDead")));
    CHECK(health1 < health0);

    // Lethal damage kills the bot through the cooked Died chain.
    CHECK(deal_damage(bot, 100000));
    for (int i = 0; i < 30; ++i) CHECK(session.tick(pad));
    const int health2 = read_int_prop(w, bot, "Health");
    const bool dead = w.get_bool(bot, "bIsDead") || health2 <= 0 || !w.is_live(bot);
    std::printf("    bot-death health=%d bIsDead=%d live=%d\n", health2,
                int(w.get_bool(bot, "bIsDead")), int(w.is_live(bot)));
    CHECK(dead);

    // Faith: scripted damage then regeneration over the following seconds.
    const int player_health0 = read_int_prop(w, game.pawn, "Health");
    CHECK(player_health0 > 0);
    CHECK(deal_damage(game.pawn, 30));
    const int player_health1 = read_int_prop(w, game.pawn, "Health");
    std::printf("    player-damage before=%d after=%d\n", player_health0, player_health1);
    CHECK(player_health1 < player_health0);
    for (int i = 0; i < 60 * 8; ++i) CHECK(session.tick(pad));
    const int player_health2 = read_int_prop(w, game.pawn, "Health");
    std::printf("    player-regen after8s=%d (was %d)\n", player_health2, player_health1);
    CHECK(player_health2 > player_health1);

    // Verify TdHudEffectManager.DisplayHit consumes all 3 cooked parameters
    // (HitDir, Damage, DamageType) cleanly (the SP01 fall-damage path) and
    // records live HUD hit_flash telemetry.
    if (Object* hud_obj = w.get_object(player_ctrl, "myHUD")) {
        if (Object* mgr = w.get_object(hud_obj, "EffectManager")) {
            CHECK(w.event_parms(mgr, "DisplayHit", [&](Function* fn, uint8_t* parms) {
                const Vec3 dir{0.f, 0.f, 1.f};
                const int32_t dmg = 40;
                const uint8_t kind = 1;
                for (Property* p : fn->own_props) {
                    if (!(p->prop_flags & CPF_Parm) || (p->prop_flags & CPF_ReturnParm)) continue;
                    const std::string pn = names().str(p->name);
                    if (pn == "HitDir" && p->pk == PropKind::Struct) std::memcpy(parms + p->offset, &dir, sizeof dir);
                    else if (pn == "Damage" && p->pk == PropKind::Int) std::memcpy(parms + p->offset, &dmg, sizeof dmg);
                    else if (pn == "DamageType" && p->pk == PropKind::Byte) *(parms + p->offset) = kind;
                }
            }));
            const auto tele = session.hud_telemetry();
            CHECK(tele.hit_flash > 0.5f);
            CHECK(!tele.reaction_active);
        }
    }

    for (const auto& err : w.event_errors()) std::printf("    event-error %dx %s\n", err.second, err.first.c_str());
    for (const auto& miss : rt.vm->missing_natives()) std::printf("    missing-native %s\n", miss.c_str());
    CHECK(w.event_errors().empty());
    CHECK(rt.vm->missing_natives().empty());
}

namespace {
struct FlightStage {
    std::filesystem::path root = std::filesystem::temp_directory_path() /
        ("me-flight-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    FlightStage() {
        if (!std::filesystem::create_directory(root)) throw std::runtime_error("Flight stage exists");
    }
    ~FlightStage() {
        std::error_code error;
        std::filesystem::remove_all(root, error);
    }
};

Object* flight_export(World& world, const char* package, int id) {
    for (auto* o : world.linker().objects())
        if (o && o->export_index + 1 == id && o->package && o->package->name() == package)
            return o;
    throw std::runtime_error(std::string(package) + " #" + std::to_string(id));
}

bool flight_bool(World& w, Object* o, const char* function) {
    bool result = false;
    CHECK(w.event_parms(o, function, {}, [&](Function* fn, const uint8_t* p) {
        CHECK(fn->return_prop);
        result = bool_get(fn->return_prop, p + fn->return_prop->offset);
    }, true));
    return result;
}

Object* flight_action(World& w, const char* type, Object* sequence, Object* target) {
    auto* action = w.new_subobject(w.linker().find_class(type), sequence);
    if (!action) throw std::runtime_error(type);
    w.set_object(action, "ParentSequence", sequence);
    if (target) {
        auto* targets = reinterpret_cast<ScriptArray*>(action->props + w.prop_of(action, "Targets")->offset);
        array_resize(*targets, 1, sizeof(Object*));
        static_cast<Object**>(targets->data)[0] = target;
    }
    return action;
}

bool impulse(Object* op, int pin) {
    return apt::property(op, "OutputLinks").element(pin).field("bHasImpulse").flag();
}

// The outputs sent since the last look. An output is sent in the tick of its
// action, so its impulse is gone after that tick.
struct SentOutputs {
    explicit SentOutputs(Kismet& kismet) : k(kismet) { k.set_trace(true); next(); }
    ~SentOutputs() { k.set_trace(false); }
    void next() { from = k.trace_lines().size(); }
    bool has(Object* op, int pin) const {
        const std::string head = " out " + op->cls->path() + (op->name.none() ? "" : " " + names().str(op->name)) + " [";
        const std::string tail = " [" + std::to_string(pin) + "] ";
        const auto& lines = k.trace_lines();
        for (size_t i = from; i < lines.size(); ++i)
            if (lines[i].second.find(head) != std::string::npos && lines[i].second.find(tail) != std::string::npos)
                return true;
        return false;
    }
    Kismet& k;
    size_t from = 0;
};

void flight_int(Object* obj, const char* field, int32_t value) {
    auto slot = apt::property(obj, field);
    if (!slot.property || slot.property->pk != PropKind::Int) throw std::runtime_error(field);
    std::memcpy(obj->props + slot.property->offset, &value, sizeof value);
}

void flight_pin(Object* op, int pin, const char* name, bool value) {
    auto field = apt::property(op, "OutputLinks").element(pin).field(name);
    if (!field.property || !field.data) throw std::runtime_error(name);
    bool_set(field.property, const_cast<uint8_t*>(field.data), value);
}

void flight_world(int zone, const std::function<void(sp01::Session&, const GameStartup&)>& test) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* plain = std::getenv("ME_CAMPAIGN_PLAIN");
    if (!data || !plain) return;
    const auto& levels = campaign::chapter_for_map("Escape_p")->zones.at(zone);
    FlightStage stage;
    const auto dir = stage.root / "zone0";
    if (!std::filesystem::create_directories(dir)) throw std::runtime_error("Flight stage exists");
    {
        MeRuntime cooker;
        sp01::boot(cooker, data, plain, levels, "INT");
        World world(cooker.linker, *cooker.vm);
        instance_me_meshes(world);
        std::string why;
        if (!world.adopt_levels(levels, &why)) throw std::runtime_error(why);
        campaign::prepare_collision_cook(world);
        LevelCollisionSourceHashes hashes;
        for (const auto& level : levels) {
            LevelCollisionIdentity id;
            CollisionGeometry mesh, brushes;
            if (!level_collision_identity(cooker.linker, level, "", &id, &why, &hashes, 3) ||
                !mesh.cook_level_instanced((dir / (level + ".alc")).string(), cooker.linker, level,
                                           id.key, id.sources, &why) ||
                !brushes.build_me_volumes(cooker.linker, level, &why))
                throw std::runtime_error(level + ": " + why);
            if (!brushes.triangle_count()) continue;
            me_volume_key(id.key);
            if (!brushes.save_level_instanced((dir / (level + ".volumes.alc")).string(),
                                              cooker.linker, id.key, id.sources, &why))
                throw std::runtime_error(level + ": " + why);
        }
    }
    MeRuntime rt;
    sp01::boot(rt, data, plain, levels, "INT");
    sp01::Session session(rt);
    session.prepare(levels, stage.root.string());
    auto& w = session.scene.world;
    const auto game = session.start();
    if (!game.error.empty()) throw std::runtime_error(game.error);
    // Isolate each operation from the queued Start or Office checkpoint graph.
    for (auto* event : w.kismet()->events()) {
        if (apt::type_name(event) != "SeqEvt_TdCheckpointLoaded") continue;
        auto outputs = apt::property(event, "OutputLinks");
        for (int i = 0; i < outputs.array().num; ++i) flight_pin(event, i, "bHasImpulse", false);
    }
    test(session, game);
    for (const auto& e : w.event_errors()) std::printf("    error %s\n", e.first.c_str());
    for (const auto& n : w.vm().missing_natives()) std::printf("    missing %s\n", n.c_str());
    CHECK(w.event_errors().empty());
    CHECK(w.vm().missing_natives().empty());
}
}  // namespace

namespace {
void campaign_wire(Object* op, const char* pin, Object* variable) {
    auto links = apt::property(op, "VariableLinks");
    for (int i = 0; i < links.array().num; ++i) {
        auto row = links.element(i);
        auto desc = row.field("LinkDesc");
        if (!desc.data || str_get(*reinterpret_cast<const ScriptArray*>(desc.data)) != pin) continue;
        auto* slot = const_cast<uint8_t*>(row.field("LinkedVariables").data);
        if (!slot) break;
        auto& vars = *reinterpret_cast<ScriptArray*>(slot);
        array_resize(vars, 1, sizeof(Object*));
        static_cast<Object**>(vars.data)[0] = variable;
        return;
    }
    throw std::runtime_error(std::string("missing connector ") + pin);
}
}  // namespace

// 01259ee0: input 0 opens the two noise controls of her camera, any other input closes them. Duration has no reader.
TEST(me_campaign_camera_shake_drives_the_noise_controls) {
    patrol_case([](World& w, sp01::Session&, Object* pawn) {
        auto* seq = w.get_object(pt2(w, 8169), "ParentSequence");
        auto make = [&](const char* type) { return w.new_subobject(w.linker().find_class(type), seq); };
        auto& k = *w.kismet();
        auto* roll = w.get_object(pawn, "CameraNoiseControlRoll1p");
        auto* pitch = w.get_object(pawn, "CameraNoiseControlPitch1p");
        CHECK(roll && pitch);
        for (Object* target : {pawn, w.get_object(pawn, "Controller")}) {
            auto* shake = make("TdGame.SeqAct_TdCameraShake");
            auto* variable = make("Engine.SeqVar_Object");
            w.set_object(variable, "ObjValue", target);
            campaign_wire(shake, "Target", variable);
            w.set_float(shake, "Amplitude", 250.75f);
            w.set_float(shake, "Frequency", .5f);
            w.set_float(shake, "BlendIn", .25f);
            w.set_float(shake, "BlendOut", .5f);
            for (auto* control : {roll, pitch}) {
                w.set_float(control, "ControlStrength", 0);
                w.set_float(control, "StrengthTarget", 0);
                w.set_float(control, "BlendTimeToGo", 0);
            }
            CHECK(k.activate_input(shake, 0));
            CHECK(w.get_object(shake, "PlayerPawn") == pawn);
            for (auto* control : {roll, pitch}) {
                CHECK_EQ(read_int_prop(w, control, "MinAngle"), -250);
                CHECK_EQ(read_int_prop(w, control, "MaxAngle"), 250);
                CHECK_EQ(w.get_float(control, "Frequency"), control == roll ? .5f : .5f * 1.1f);
                CHECK_EQ(w.get_float(control, "StrengthTarget"), 1.f);
                CHECK_EQ(w.get_float(control, "BlendTimeToGo"), .25f);
                CHECK_EQ(w.get_float(control, "ControlStrength"), 0.f);
            }
            CHECK(impulse(shake, 0));
            CHECK(k.activate_input(shake, 1));
            for (auto* control : {roll, pitch}) {
                CHECK_EQ(w.get_float(control, "StrengthTarget"), 0.f);
                CHECK_EQ(w.get_float(control, "BlendTimeToGo"), .5f);
                CHECK_EQ(read_int_prop(w, control, "MaxAngle"), 250);
            }
        }
        // The streaming zone keeps the Activated of its parent: only Out.
        auto* zone = make("TdGame.SeqAct_StreamingZone");
        CHECK(k.activate_input(zone, 0));
        CHECK(impulse(zone, 0));
        for (const auto& [where, reasons] : k.stops()) for (const auto& [reason, count] : reasons)
            CHECK(reason.find("StreamingZone") == std::string::npos && reason.find("CameraShake") == std::string::npos);
    });
}

namespace {
// What turns a bone has to give the same view bone by bone and through the whole pose.
void both_poses(const std::function<void(World&, sp01::Session&, Object*)>& run) {
    const bool before = pose_chain_slow;
    for (bool slow : {false, true}) {
        pose_chain_slow = slow;
        patrol_case(run);
    }
    pose_chain_slow = before;
}
}  // namespace

TEST(me_update_arms_matches_four_independent_bone_reads) {
    both_poses([](World& w, sp01::Session&, Object* pawn) {
        auto* tree = animtree_runtime(w, w.get_object(pawn, "Mesh"));
        const auto bones = apt::property(pawn, "BoneNames1p"), nodes = apt::property(pawn, "MorphNodeWeight1p");
        if (!tree || bones.array().num < 8 || nodes.array().num < 4) throw std::runtime_error("missing arm controls");
        const auto bone = [&](Name name) {
            int b;
            if (!tree->find_bone_index(name, &b)) throw std::runtime_error("missing arm bone");
            return tree->bone_matrix(b);
        };
        for (int step = 0; step < 8; ++step) {
            tree->tick(1.f / 30.f);
            const auto update = [&] {
                for (int i = 0; i < 4; ++i) w.set_float(nodes.element(i).object(), "NodeWeight", -2.f);
                CHECK(w.event_parms(pawn, "Update1pArms", {}));
            };
            // Exercise the first read of a fresh plan as well as a pose whose bones are cached.
            if (step % 2) update();
            float expected[4];
            for (int i : {0, 1}) {
                const auto arm = bone(names().make(i ? "LeftForeArm" : "RightForeArm"));
                const auto roll = bone(bones.element(i ? 7 : 1).as<Name>(PropKind::Name));
                const auto pair = forearm_weights(forearm_turn(arm, roll));
                expected[2 * i] = pair.one;
                expected[2 * i + 1] = pair.other;
            }
            if (!(step % 2)) update();
            for (int i = 0; i < 4; ++i) {
                const auto value = w.get_float(nodes.element(i).object(), "NodeWeight");
                CHECK(!std::memcmp(&value, &expected[i], sizeof value));
            }
        }
        if (!pose_chain_slow)
            amrtest::pose_cost("update arms", 20000, [&](int) { w.event_parms(pawn, "Update1pArms", {}); });
    });
}

// Every number below comes from the machine code of the PC (01223560 for the two controls of AT_C1P in one chain,
// 00d134c0 for the bone), run on made-up objects with the C rand seeded with 1.
TEST(me_camera_shake_turns_the_eye_as_the_pc) {
    struct Row { int yaw, yaw_target, roll, roll_target; float strength; };
    struct Case { float amplitude, frequency, blend, dt; std::array<Row, 12> rows; };
    const Case cases[] = {
        {1500, .003f, .1f, 1.f / 30.f, {{{-72, -1459, -51, -1039, 0.333333343f}, {-141, -1459, -100, -1039, 0.666666687f},
            {-76, 1168, -46, 992, 1}, {-14, 1168, 5, 992, 1}, {-30, -337, -34, -781, 1}, {-45, -337, -71, -781, 1},
            {6, 975, -25, 849, 1}, {54, 975, 18, 849, 1}, {-21, -1454, -35, -1044, 1}, {-92, -1454, -85, -1044, 1},
            {-28, 1204, -63, 364, 1}, {33, 1204, -42, 364, 1}}}},
        {7500, .1f, .1f, 1.f / 62.f, {{{-180, -7459, -97, -4034, 0.161290318f}, {-356, -7459, -192, -4034, 0.322580636f},
            {-527, -7459, -284, -4034, 0.483870953f}, {-694, -7459, -374, -4034, 0.645161271f},
            {-857, -7459, -462, -4034, 0.806451559f}, {-1016, -7459, -548, -4034, 0.967741907f}, {-1171, -7459, -632, -4034, 1},
            {-1323, -7459, -714, -4034, 1}, {-1263, 1166, -600, 3999, 1}, {-1205, 1166, -489, 3999, 1},
            {-1148, 1166, -381, 3999, 1}, {-1093, 1166, -276, 3999, 1}}}},
    };
    both_poses([&](World& w, sp01::Session&, Object* pawn) {
        auto* tree = animtree_runtime(w, w.get_object(pawn, "Mesh1p"));
        auto* yaw = w.get_object(pawn, "CameraNoiseControlRoll1p");
        auto* roll = w.get_object(pawn, "CameraNoiseControlPitch1p");
        CHECK(tree && yaw && roll && w.get_object(yaw, "NextControl") == roll);
        auto put = [&](Object* o, const char* name, int32_t v) { std::memcpy(o->props + w.prop_of(o, name)->offset, &v, 4); };
        auto eye = [&] {
            Quat q{};
            CHECK(tree->bone_transform(names().make("EyeJoint"), 2, nullptr, &q));
            return q;
        };
        auto view = [&] {
            Rot3 r{};
            CHECK(w.event_parms(pawn, "GetCameraAnimation", {}, [&](Function* fn, const uint8_t* args) {
                for (auto* p : fn->own_props)
                    if (p->pk == PropKind::Struct && prop_struct_type(p)->name == names().make("Rotator"))
                        std::memcpy(&r, args + p->offset, sizeof r);
            }));
            return r;
        };
        auto strength = [&](float value) {
            for (auto* control : {yaw, roll})
                for (const char* name : {"ControlStrength", "StrengthTarget"}) w.set_float(control, name, value);
        };
        // The spring at the head of the same chain rests.
        auto* spring = tree->find_skel_control(names().make("CameraRoll"));
        CHECK(spring && w.get_object(spring, "NextControl") == yaw);
        put(spring, "LazyRotation", int16_t(w.get_rot(w.get_object(pawn, "Controller"), "Rotation").yaw));
        const int weapon_state = w.get_byte(pawn, "WeaponAnimState");
        CHECK(weapon_state != 2);
        for (const auto& c : cases) {
            for (auto* control : {yaw, roll}) {
                put(control, "MinAngle", -int(c.amplitude));
                put(control, "MaxAngle", int(c.amplitude));
                w.set_float(control, "Frequency", control == roll ? c.frequency * 1.1f : c.frequency);
                w.set_float(control, "TimeToUpdate", 0);
                put(control, "CurrentAngle", 0);
                put(control, "LastSign", 1);
            }
            // The two noises of each arm take numbers from the same rand.
            const auto lists = apt::property(w.get_object(w.get_object(pawn, "Mesh1p"), "Animations"), "SkelControlLists");
            for (int i = 0; i < lists.array().num; ++i)
                for (auto* other = lists.element(i).field("ControlHead").object(); other; other = w.get_object(other, "NextControl"))
                    if (other != yaw && other != roll && w.prop_of(other, "TimeToUpdate")) w.set_float(other, "TimeToUpdate", 1e6f);
            strength(0);
            for (auto* control : {yaw, roll}) CHECK(tree->set_control_strength(control, 1.f, c.blend));
            const auto stream = core_natives_crt_state();
            core_natives_seed(1);
            for (const auto& row : c.rows) {
                tree->tick(c.dt);
                CHECK_EQ(read_int_prop(w, yaw, "CurrentAngle"), row.yaw);
                CHECK_EQ(read_int_prop(w, yaw, "TargetAngle"), row.yaw_target);
                CHECK_EQ(read_int_prop(w, roll, "CurrentAngle"), row.roll);
                CHECK_EQ(read_int_prop(w, roll, "TargetAngle"), row.roll_target);
                CHECK_NEAR(w.get_float(yaw, "ControlStrength"), row.strength, 1e-6f);
                CHECK_NEAR(w.get_float(roll, "ControlStrength"), row.strength, 1e-6f);
                CHECK_EQ(w.get_rot(yaw, "BoneRotation").yaw, row.yaw);
                CHECK_EQ(w.get_rot(roll, "BoneRotation").roll, row.roll);
            }
            const auto& last = c.rows.back();
            const auto turned = eye();
            const auto shaken = view();
            strength(0);
            tree->tick(0);  // The same clips, without the noise.
            const auto still = eye();
            const auto calm = view();
            const auto want = quat_mul(quat_mul(still, quat_from_rot({0, last.yaw & ~3, 0})),
                                       quat_from_rot({0, 0, last.roll & ~3}));
            CHECK_NEAR(std::abs(want.x * turned.x + want.y * turned.y + want.z * turned.z + want.w * turned.w), 1.f, 1e-6f);
            // What her camera reads moves by the two angles, in units of 65536 to a turn.
            const auto part = [](int a, int b) { return double(int16_t(a - b)); };
            const double moved = std::hypot(part(shaken.pitch, calm.pitch), part(shaken.yaw, calm.yaw), part(shaken.roll, calm.roll));
            const double asked = std::hypot(double(last.yaw & ~3), double(last.roll & ~3));
            CHECK(asked > 40. && std::abs(moved - asked) < 4. + .03 * asked);
            core_natives_seed(stream);
        }
        // Weapon state 2 brings the view back to rest.
        w.set_byte(pawn, "WeaponAnimState", 2);
        for (int i = 0; i < 2; ++i) {
            w.set_float(yaw, "TimeToUpdate", 0);
            tree->tick(1.f / 30.f);
            CHECK_EQ(read_int_prop(w, yaw, "TargetAngle"), 0);
        }
        w.set_byte(pawn, "WeaponAnimState", uint8_t(weapon_state));
    });
}

// The numbers come from the machine code of the PC (01223210) run on made-up objects: half a turn per second at 30 ticks,
// across the wrap of the angle, then still.
TEST(me_camera_leans_in_a_turn_as_the_pc) {
    struct Case { Vec3 velocity; float dilation; std::array<int, 16> lean; };
    const Case cases[] = {
        {{300, -240, 0}, 1.f, {0, -131, -240, -331, -407, -470, -523, -567, -472, -393, -328, -273, -228, -190, -158, -132}},
        {{0, 0, 0}, 1.f, {0, -34, -62, -86, -106, -122, -136, -147, -123, -102, -85, -71, -59, -49, -41, -34}},
        // The spring keeps the time of the wall clock in slow motion.
        {{300, -240, 0}, .3f, {0, -131, -240, -331, -407, -470, -523, -567, -472, -393, -328, -273, -228, -190, -158, -132}},
    };
    const int lazy[] = {-5536, -5354, -5021, -4561, -3996, -3343, -2617, -1830, -1174, -627, -172, 208, 524, 788, 1008, 1191};
    both_poses([&](World& w, sp01::Session&, Object* pawn) {
        auto* tree = animtree_runtime(w, w.get_object(pawn, "Mesh1p"));
        auto* controller = w.get_object(pawn, "Controller");
        auto* spring = tree ? tree->find_skel_control(names().make("CameraRoll")) : nullptr;
        CHECK(spring && controller);
        auto put = [&](int32_t v) { std::memcpy(spring->props + w.prop_of(spring, "LazyRotation")->offset, &v, 4); };
        auto eye = [&] {
            Quat q{};
            CHECK(tree->bone_transform(names().make("EyeJoint"), 2, nullptr, &q));
            return q;
        };
        // What the camera gives to the picture and to the aim of a shot.
        auto view = [&] {
            Rot3 r{};
            CHECK(w.event_parms(pawn, "CalcCamera", {}, [&](Function* fn, const uint8_t* args) {
                std::memcpy(&r, args + fn->find_prop(names().make("out_Rotation"))->offset, sizeof r);
            }));
            return r;
        };
        const auto rotation = w.get_rot(controller, "Rotation");
        const auto velocity = w.get_vec(pawn, "Velocity");
        const float saved = w.get_float(w.world_info(), "SavedDeltaSeconds");
        for (const auto& c : cases) {
            put(60000 - 65536);
            w.set_vec(pawn, "Velocity", c.velocity);
            w.set_float(w.world_info(), "SavedDeltaSeconds", 1.f / 30.f);
            for (int k = 0; k < 16; ++k) {
                w.set_rot(controller, "Rotation", {rotation.pitch, 60000 + 1092 * std::min(k, 7), 0});
                tree->tick(c.dilation / 30.f);
                CHECK_EQ(read_int_prop(w, spring, "LazyRotation"), lazy[k]);
                CHECK_EQ(w.get_rot(spring, "BoneRotation").yaw, c.lean[size_t(k)]);
                CHECK_EQ(w.get_float(spring, "ControlStrength"), 1.f);
            }
            const auto leaning = eye();
            const auto seen = view();
            put(int16_t(60000 + 1092 * 7));
            tree->tick(0);
            const auto want = quat_mul(eye(), quat_from_rot({0, c.lean[15] & ~3, 0}));
            CHECK_NEAR(std::abs(want.x * leaning.x + want.y * leaning.y + want.z * leaning.z + want.w * leaning.w), 1.f, 1e-6f);
            // The view rolls by the angle and keeps its direction, so a shot goes where it went.
            const auto level = view();
            CHECK(std::abs(c.lean[15]) > 30);
            CHECK_NEAR(float(int16_t(seen.roll - level.roll)), float(-(c.lean[15] & ~3)), 1.f);
            CHECK_NEAR(float(int16_t(seen.pitch - level.pitch)), 0.f, 1.f);
            CHECK_NEAR(float(int16_t(seen.yaw - level.yaw)), 0.f, 1.f);
        }
        // Switched off, it comes back by itself from where she looks.
        w.set_float(spring, "ControlStrength", 0);
        w.set_float(spring, "StrengthTarget", 0);
        put(0);
        tree->tick(1.f / 30.f);
        CHECK_EQ(read_int_prop(w, spring, "LazyRotation"), int16_t(60000 + 1092 * 7));
        CHECK_NEAR(w.get_float(spring, "ControlStrength"), 1.f / 3.f, 1e-5f);
        w.set_rot(controller, "Rotation", rotation);
        w.set_vec(pawn, "Velocity", velocity);
        w.set_float(w.world_info(), "SavedDeltaSeconds", saved);
    });
}

TEST(me_lazy_spring_follows_its_own_parameters_as_the_pc) {
    // GOG 01223210 with the parameters of the springs of the arms: every axis as source and as target, a speed that does
    // not count, one sign only, a heavy weapon, and the aim mode 3 of a move. Each row: LazyRotation, angle, strength.
    struct Row { int lazy, angle; float strength; };
    struct Case {
        const char* name;
        uint8_t axis, source;
        bool positive, scaled, heavy;
        float part, time;
        int least, most, lazy;
        std::array<uint8_t, 8> mode;
        std::array<Row, 8> rows;
    };
    constexpr float third = 1.f / 3.f;
    const Case cases[] = {
        {"pitch to roll", 2, 1, false, false, false, .08f, .25f, -1000, 1000, 0, {1, 1, 1, 1, 1, 1, 1, 1},
         {{{-200, -104, 1}, {-280, -41, 1}, {-256, 12, 1}, {-142, 59, 1}, {50, 100, 1}, {310, 135, 1}, {628, 165, 1}, {997, 192, 1}}}},
        {"yaw to pitch, one sign", 1, 0, true, false, false, -.1f, .2f, -200, 1000, -5536, {1, 1, 1, 1, 1, 1, 1, 1},
         {{{-5536, 0, 1}, {-5354, -91, 1}, {-5021, -166, 1}, {-4561, -200, 1}, {-3996, -200, 1}, {-3343, -200, 1}, {-2617, -200, 1}, {-1830, -200, 1}}}},
        {"roll to yaw, heavy", 0, 2, false, false, true, .9f, .05f, -1000, 1000, 0, {1, 1, 1, 1, 1, 1, 1, 1},
         {{{0, 0, 1}, {-266, -60, 1}, {-622, -80, 1}, {-1007, -86, 1}, {-1402, -89, 1}, {-1800, -90, 1}, {-2200, -90, 1}, {-2600, -90, 1}}}},
        {"off in aim mode 3", 2, 1, false, false, false, .8f, .25f, -1000, 1000, 0, {1, 3, 3, 3, 3, 3, 1, 1},
         {{{-200, -1000, 1}, {-280, -416, 2 * third}, {-256, 124, third}, {-142, 593, 0}, {-142, 593, 0}, {-142, 593, 0}, {2700, 593, third}, {2793, 485, 2 * third}}}},
        {"scaled in aim mode 3", 2, 1, false, true, false, .8f, .25f, -1000, 1000, 0, {3, 3, 3, 3, 3, 3, 3, 3},
         {{{-200, -260, 1}, {-280, -104, 1}, {-256, 31, 1}, {-142, 148, 1}, {50, 249, 1}, {310, 337, 1}, {628, 414, 1}, {997, 480, 1}}}},
    };
    both_poses([&](World& w, sp01::Session&, Object* pawn) {
        auto* tree = animtree_runtime(w, w.get_object(pawn, "Mesh1p"));
        auto* controller = w.get_object(pawn, "Controller");
        auto* spring = tree ? tree->find_skel_control(names().make("CameraRoll")) : nullptr;
        const auto* moves = w.prop_of(pawn, "Moves");
        CHECK(spring && controller && moves);
        ScriptArray list{};
        std::memcpy(&list, pawn->props + moves->offset, sizeof list);
        Object* move = nullptr;
        std::memcpy(&move, static_cast<const uint8_t*>(list.data) + w.get_byte(pawn, "MovementState") * sizeof move, sizeof move);
        CHECK(move);
        const auto put = [&](const char* name, int32_t v) { std::memcpy(spring->props + w.prop_of(spring, name)->offset, &v, 4); };
        const auto rotation = w.get_rot(controller, "Rotation");
        const auto velocity = w.get_vec(pawn, "Velocity");
        const float saved = w.get_float(w.world_info(), "SavedDeltaSeconds");
        const auto mode = w.get_byte(move, "AimMode");
        auto* held = w.get_object(pawn, "MyWeapon");
        std::string why;
        auto* gun = w.linker().find_class("TdSharedContent.TdWeapon_AssaultRifle_FNSCARL");
        auto* weapon = gun ? w.spawn(gun, pawn, {}, w.get_vec(pawn, "Location"), {}, nullptr, &why) : nullptr;
        if (!weapon) throw std::runtime_error("no weapon: " + why);
        w.set_byte(weapon, "WeaponType", 1);
        w.set_vec(pawn, "Velocity", {30, 40, 0});
        w.set_float(w.world_info(), "SavedDeltaSeconds", 1.f / 30.f);
        for (const auto& c : cases) {
            w.set_byte(spring, "AffectedAxis", c.axis);
            w.set_byte(spring, "SourceAxis", c.source);
            w.set_bool(spring, "bOnlyPositiveInput", c.positive);
            w.set_bool(spring, "bScaleByVelocity", c.scaled);
            w.set_float(spring, "SpringMultiplier", c.part);
            w.set_float(spring, "InterpolateTime", c.time);
            w.set_float(spring, "ControlStrength", 1);
            w.set_float(spring, "StrengthTarget", 1);
            w.set_float(spring, "BlendTimeToGo", 0);
            put("MinAngle", c.least);
            put("MaxAngle", c.most);
            put("LazyRotation", c.lazy);
            w.set_rot(spring, "BoneRotation", {});
            w.set_object(pawn, "MyWeapon", c.heavy ? weapon : held);
            for (int k = 0; k < 8; ++k) {
                w.set_byte(move, "AimMode", c.mode[size_t(k)]);
                w.set_rot(controller, "Rotation", {700 * k - 1500, 60000 + 1092 * k, -400 * k});
                tree->tick(1.f / 30.f);
                const auto& want = c.rows[size_t(k)];
                const auto turned = w.get_rot(spring, "BoneRotation");
                const int angles[] = {turned.yaw, turned.pitch, turned.roll};
                const bool same = read_int_prop(w, spring, "LazyRotation") == want.lazy && angles[c.axis] == want.angle &&
                                  std::abs(w.get_float(spring, "ControlStrength") - want.strength) < 1e-5f;
                if (!same)
                    std::printf("    %s, tick %d: %d %d %g\n", c.name, k, read_int_prop(w, spring, "LazyRotation"),
                                angles[c.axis], w.get_float(spring, "ControlStrength"));
                CHECK(same);
                for (int other = 0; other < 3; ++other) CHECK(other == c.axis || angles[other] == 0);
            }
        }
        w.set_object(pawn, "MyWeapon", held);
        w.destroy(weapon);
        w.set_byte(move, "AimMode", mode);
        w.set_rot(controller, "Rotation", rotation);
        w.set_vec(pawn, "Velocity", velocity);
        w.set_float(w.world_info(), "SavedDeltaSeconds", saved);
    });
}

// Her arms and her right hand stay behind the view in a turn: three springs each, in the order of the tree.
TEST(me_arms_stay_behind_a_turn_of_the_view) {
    both_poses([&](World& w, sp01::Session&, Object* pawn) {
        auto* tree = animtree_runtime(w, w.get_object(pawn, "Mesh1p"));
        auto* controller = w.get_object(pawn, "Controller");
        CHECK(tree && controller);
        if (!tree || !controller) return;
        const auto rotation = w.get_rot(controller, "Rotation");
        const float saved = w.get_float(w.world_info(), "SavedDeltaSeconds");
        w.set_float(w.world_info(), "SavedDeltaSeconds", 1.f / 30.f);
        auto turn = [&](const char* bone) {
            Quat q{};
            CHECK(tree->bone_transform(names().make(bone), 2, nullptr, &q));
            return q;
        };
        // The hand on its forearm: the springs of the chest move both.
        auto hand = [&] {
            const auto arm = turn("RightForeArm");
            return quat_mul({-arm.x, -arm.y, -arm.z, arm.w}, turn("RightHand"));
        };
        struct Chain { const char* names[3]; Quat turned, want; };
        Chain chains[] = {{{"WeaponYaw", "WeaponPitch", "WeaponRoll"}, {}, {}}, {{"RightHandPitch", "RightHandYaw", "RightHandRoll"}, {}, {}}};
        for (int k = -40; k < 10; ++k) {  // first at rest, so that nothing is left of an earlier turn
            const int turned = std::max(k, 0);
            w.set_rot(controller, "Rotation", {rotation.pitch + 300 * turned, rotation.yaw + 900 * turned, 0});
            tree->tick(1.f / 30.f);
        }
        chains[0].turned = turn("SpineX"), chains[1].turned = hand();
        const auto end = w.get_rot(controller, "Rotation");
        for (auto& chain : chains) {
            chain.want = {0, 0, 0, 1};
            for (const char* name : chain.names) {
                auto* spring = tree->find_skel_control(names().make(name));
                CHECK(spring);
                if (!spring) return;
                CHECK_EQ(w.get_float(spring, "ControlStrength"), 1.f);
                const auto r = w.get_rot(spring, "BoneRotation");
                std::printf("    %s %d %d %d lazy %d\n", name, r.pitch, r.yaw, r.roll, read_int_prop(w, spring, "LazyRotation"));
                CHECK(std::abs(r.pitch) + std::abs(r.yaw) + std::abs(r.roll) > 40);
                chain.want = quat_mul(chain.want, quat_from_rot({r.pitch & ~3, r.yaw & ~3, r.roll & ~3}));
                const bool pitch = w.get_byte(spring, "SourceAxis") == 1;
                const int32_t caught = int16_t(pitch ? end.pitch : end.yaw);
                std::memcpy(spring->props + w.prop_of(spring, "LazyRotation")->offset, &caught, 4);
            }
        }
        tree->tick(0);  // the same clips, with nothing left to catch up
        const Quat still[] = {turn("SpineX"), hand()};
        for (int i = 0; i < 2; ++i) {
            const auto want = quat_mul(still[i], chains[i].want);
            const auto& got = chains[i].turned;
            CHECK_NEAR(std::abs(want.x * got.x + want.y * got.y + want.z * got.z + want.w * got.w), 1.f, 1e-5f);
        }
        w.set_rot(controller, "Rotation", rotation);
        w.set_float(w.world_info(), "SavedDeltaSeconds", saved);
    });
}

// 01222D50 and 012220C0. She looks down: her arms and what they hold turn as far as the view, her chest does not. A pistol
// in one hand is held by the right arm alone when she stands, a run or a heavy weapon takes both.
TEST(me_her_arms_follow_the_view_up_and_down) {
    both_poses([&](World& w, sp01::Session&, Object* pawn) {
        auto* tree = animtree_runtime(w, w.get_object(pawn, "Mesh1p"));
        auto* controller = w.get_object(pawn, "Controller");
        CHECK(tree && controller);
        if (!tree || !controller) return;
        const auto rotation = w.get_rot(controller, "Rotation");
        const auto walk = w.get_byte(pawn, "CurrentWalkingState"), arms = w.get_byte(pawn, "WeaponAnimState");
        const auto arm = [&](const char* bone) {
            Quat q{};
            CHECK(tree->bone_transform(names().make(bone), 2, nullptr, &q));
            return q;
        };
        const auto look = [&](int pitch) { w.set_rot(controller, "Rotation", {pitch, w.get_rot(pawn, "Rotation").yaw, 0}); };
        struct Case { int walk, arms; bool left, right; };
        for (const Case c : {Case{4, 0, true, true}, Case{0, 3, true, true}, Case{0, 2, false, true}, Case{0, 0, false, false}}) {
            w.set_byte(pawn, "CurrentWalkingState", uint8_t(c.walk));
            w.set_byte(pawn, "WeaponAnimState", uint8_t(c.arms));
            look(0);
            for (int k = 0; k < 40; ++k) tree->tick(1.f / 30.f);
            const Quat level[] = {arm("SpineXLeft"), arm("SpineXRight")};
            look(-6000);
            tree->tick(0);
            const Quat down[] = {arm("SpineXLeft"), arm("SpineXRight")};
            for (int i = 0; i < 2; ++i) {
                const auto &a = level[i], &b = down[i];
                const float cosine = std::abs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w);
                const float turned = 2.f * std::acos(std::min(cosine, 1.f)) * 10430.378f;
                std::printf("    walk %d arms %d %s %.0f\n", c.walk, c.arms, i ? "right" : "left", double(turned));
                CHECK_NEAR(turned, (i ? c.right : c.left) ? 6000.f : 0.f, 30.f);
            }
        }
        w.set_byte(pawn, "CurrentWalkingState", walk);
        w.set_byte(pawn, "WeaponAnimState", arms);
        w.set_rot(controller, "Rotation", rotation);
    });
}

// The sway of her two arms is one pair of controls that both bones name. The PC ticks it once in a tick.
TEST(me_arms_sway_once_in_a_tick) {
    both_poses([&](World& w, sp01::Session&, Object* pawn) {
        auto* mesh = w.get_object(pawn, "Mesh1p");
        auto* tree = animtree_runtime(w, mesh);
        CHECK(tree);
        if (!tree) return;
        const auto lists = apt::property(w.get_object(mesh, "Animations"), "SkelControlLists");
        std::map<Object*, int> sways;  // how many bones name each
        for (int i = 0; i < lists.array().num; ++i) {
            const auto bone = names().str(lists.element(i).field("BoneName").as<Name>(PropKind::Name));
            if (bone != "SpineXLeft" && bone != "SpineXRight") continue;
            for (auto* c = lists.element(i).field("ControlHead").object(); c; c = w.get_object(c, "NextControl"))
                if (apt::is_a(c, "TdSkelControlRandom")) ++sways[c];
        }
        CHECK_EQ(int(sways.size()), 2);
        for (const auto& [sway, bones] : sways) {
            CHECK_EQ(bones, 2);
            const int32_t target = 1000, start = 0;
            w.set_float(sway, "TimeToUpdate", .4f);
            std::memcpy(sway->props + w.prop_of(sway, "TargetAngle")->offset, &target, 4);
            std::memcpy(sway->props + w.prop_of(sway, "CurrentAngle")->offset, &start, 4);
        }
        tree->tick(1.f / 30.f);
        for (const auto& [sway, bones] : sways) {
            CHECK_NEAR(w.get_float(sway, "TimeToUpdate"), .4f - 1.f / 30.f, 1e-5f);
            CHECK(std::abs(read_int_prop(w, sway, "CurrentAngle") - 100) <= 1);
        }
    });
}

// 01222B60 and 012229D0. With a pistol in her hand a shot throws the hand back. It waits, then comes home. With two hands on
// the weapon nothing moves.
TEST(me_a_shot_throws_her_hand_back) {
    both_poses([&](World& w, sp01::Session&, Object* pawn) {
        auto* tree = animtree_runtime(w, w.get_object(pawn, "Mesh1p"));
        auto* control = w.get_object(pawn, "RecoilControl1p");
        CHECK(tree && control);
        if (!tree || !control) return;
        auto* held = w.get_object(pawn, "MyWeapon");
        const auto state = w.get_byte(pawn, "WeaponAnimState");
        std::string why;
        auto* gun = w.linker().find_class("TdSharedContent.TdWeapon_AssaultRifle_FNSCARL");
        auto* weapon = gun ? w.spawn(gun, pawn, {}, w.get_vec(pawn, "Location"), {}, nullptr, &why) : nullptr;
        if (!weapon) throw std::runtime_error("no weapon: " + why);
        w.set_object(pawn, "MyWeapon", weapon);
        const auto choose = [&](int type, int now) {
            w.set_byte(weapon, "WeaponType", uint8_t(type));
            w.set_byte(pawn, "WeaponAnimState", uint8_t(now));
            CHECK(w.call_with_object(pawn, names().make("UpdateWeaponSkelControls"), nullptr, "UpdateWeaponSkelControls"));
            return w.get_float(control, "StrengthTarget");
        };
        for (int type = 0; type < 3; ++type)
            for (int now = 0; now < 4; ++now) CHECK_EQ(choose(type, now), type == 2 && now == 2 ? 1.f : 0.f);
        const auto throw_back = [&](float value, float delay, float least, float most) {
            auto* fn = w.vm().find_function(control, names().make("AddImpulse"));
            CHECK(fn);
            std::vector<uint8_t> parms(size_t(fn->props_size));
            const float given[] = {value, delay, least, most};
            size_t k = 0;
            for (auto* p : fn->own_props)
                if (p->pk == PropKind::Float && k < 4) std::memcpy(parms.data() + p->offset, &given[k++], 4);
            CHECK_EQ(k, 4u);
            const_cast<Vm&>(w.vm()).call(control, fn, parms.data());
        };
        struct Arm { Vec3 hand, elbow; Quat turn; };
        const auto arm = [&] {
            Arm a{};
            CHECK(tree->bone_transform(names().make("RightHand"), 1, &a.hand, &a.turn));
            CHECK(tree->bone_transform(names().make("RightForeArm"), 1, &a.elbow, nullptr));
            return a;
        };
        const auto apart = [](Vec3 a, Vec3 b) { return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z); };
        // How far the hand is behind its place in the clip, along itself, in one pose with the control and without.
        const auto behind = [&] {
            const float strength = w.get_float(control, "ControlStrength");
            const auto with = arm();
            w.set_float(control, "ControlStrength", 0);
            w.set_float(control, "StrengthTarget", 0);
            tree->tick(0);
            const auto without = arm();
            w.set_float(control, "ControlStrength", strength);
            w.set_float(control, "StrengthTarget", strength);
            tree->tick(0);
            const auto x = quat_rotate(without.turn, {1, 0, 0});
            const Vec3 d{with.hand.x - without.hand.x, with.hand.y - without.hand.y, with.hand.z - without.hand.z};
            const float along = d.x * x.x + d.y * x.y + d.z * x.z;
            CHECK(std::abs(with.turn.x * without.turn.x + with.turn.y * without.turn.y + with.turn.z * without.turn.z +
                           with.turn.w * without.turn.w) > .99999f);
            CHECK(apart(with.hand, without.hand) < std::abs(along) + .01f);
            return std::array<float, 2>{along, apart(with.elbow, without.elbow)};
        };
        const float dt = 1.f / 30.f;
        // The springs of the hand come after the recoil and would turn its axis.
        for (const char* name : {"RightHandPitch", "RightHandYaw", "RightHandRoll"}) {
            auto* spring = tree->find_skel_control(names().make(name));
            CHECK(spring);
            for (const char* most : {"MinAngle", "MaxAngle"})
                std::memset(spring->props + w.prop_of(spring, most)->offset, 0, 4);
        }
        CHECK_EQ(choose(2, 2), 1.f);
        for (int i = 0; i < 30; ++i) tree->tick(dt);
        CHECK_EQ(w.get_float(control, "ControlStrength"), 1.f);
        throw_back(6, .1f, 0, 8);
        tree->tick(0);
        const float x = w.get_vec(control, "EffectorLocation").x;
        CHECK(x > 3.f && x <= 6.f);  // it started a little in front
        const auto thrown = behind();
        std::printf("    thrown back %.3f of %.3f, elbow %.3f\n", thrown[0], x, thrown[1]);
        CHECK_NEAR(thrown[0], x, .01f);
        CHECK(thrown[1] > .1f);
        int waits = 0, home = 0;
        for (float was = x; home < 60; ++home) {
            tree->tick(dt);
            const float now = w.get_vec(control, "EffectorLocation").x;
            if (now == was && now == x) ++waits;
            else if (now <= 0.f) break;
            else CHECK_NEAR(now, was - std::max(15.f * was * dt, .05f), 1e-4f);
            was = now;
        }
        std::printf("    waits %d ticks, home after %d\n", waits, home);
        CHECK(waits >= 3 && waits <= 4);
        CHECK(home > waits + 3 && home < 20);
        CHECK(std::abs(behind()[0]) < .06f);
        // The other weapons.
        CHECK_EQ(choose(1, 2), 0.f);
        for (int i = 0; i < 30; ++i) tree->tick(dt);
        throw_back(6, .1f, 0, 8);
        tree->tick(0);
        CHECK(std::abs(behind()[0]) < 1e-4f);
        w.set_object(pawn, "MyWeapon", held);
        w.set_byte(pawn, "WeaponAnimState", state);
        w.destroy(weapon);
    });
}

namespace {
struct Placed { Vec3 at; Quat turn; };
Placed placed(AnimTreeRuntime* tree, const char* bone, int space = 1) {
    Placed out{};
    CHECK(tree->bone_transform(names().make(bone), space, &out.at, &out.turn));
    return out;
}
float apart(Vec3 a, Vec3 b) { return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z); }
// How far the grip is out of the reach of the arm.
float beyond(AnimTreeRuntime* tree, Vec3 grip) {
    const auto arm = placed(tree, "LeftArm").at, elbow = placed(tree, "LeftForeArm").at, hand = placed(tree, "LeftHand").at;
    return std::max(0.f, apart(arm, grip) - apart(arm, elbow) - apart(elbow, hand));
}
float same_turn(const Quat& a, const Quat& b) { return std::abs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w); }
}  // namespace

// 012128C0 and 00D15120. The left hand holds the weapon where the right one carries it. It lets go of a pistol and of the
// weapon she throws away, and of nothing at all.
TEST(me_the_left_hand_holds_the_weapon) {
    both_poses([&](World& w, sp01::Session&, Object* pawn) {
        auto* held = w.get_object(pawn, "MyWeapon");
        const auto state = w.get_byte(pawn, "WeaponAnimState");
        std::string why;
        auto* gun = w.linker().find_class("TdSharedContent.TdWeapon_AssaultRifle_FNSCARL");
        auto* weapon = gun ? w.spawn(gun, pawn, {}, w.get_vec(pawn, "Location"), {}, nullptr, &why) : nullptr;
        if (!weapon) throw std::runtime_error("no weapon: " + why);
        for (const char* body : {"Mesh1p", "Mesh3p"}) {
            auto* tree = animtree_runtime(w, w.get_object(pawn, body));
            auto* control = tree ? tree->find_skel_control(names().make("LeftHandLocalIKController")) : nullptr;
            CHECK(control);
            if (!control) continue;
            const auto wait = [&](Object* now, int type, int anim) {
                w.set_object(pawn, "MyWeapon", now);
                w.set_byte(weapon, "WeaponType", uint8_t(type));
                w.set_byte(pawn, "WeaponAnimState", uint8_t(anim));
                for (int i = 0; i < 20; ++i) tree->tick(1.f / 30.f);
                return w.get_float(control, "ControlStrength");
            };
            CHECK(wait(nullptr, 1, 1) < 1e-4f);
            const auto open = placed(tree, "LeftHand"), grip = placed(tree, "LeftHand_GameIK");
            CHECK(wait(weapon, 1, 1) > .9999f);
            const auto hand = placed(tree, "LeftHand"), goal = placed(tree, "LeftHand_GameIK");
            const float left = beyond(tree, goal.at);
            std::printf("    %s: open %.3f, holding %.4f from the grip, %.4f out of reach\n", body, apart(open.at, grip.at),
                        apart(hand.at, goal.at), left);
            CHECK_NEAR(apart(hand.at, goal.at), left, .02f);
            CHECK(same_turn(hand.turn, goal.turn) > .99999f);
            CHECK(apart(open.at, grip.at) > .05f);
            CHECK(wait(weapon, 2, 1) < 1e-4f);
            CHECK(wait(weapon, 0, 1) > .9999f);
            CHECK(wait(weapon, 1, 4) < 1e-4f);
            // Each tick asks for the whole blend again: two thirds of the way at 30 pictures a second.
            w.set_byte(pawn, "WeaponAnimState", 1);
            tree->tick(1.f / 30.f);
            CHECK_NEAR(w.get_float(control, "ControlStrength"), 2.f / 3.f, .01f);
        }
        w.set_object(pawn, "MyWeapon", held);
        w.set_byte(pawn, "WeaponAnimState", state);
        w.destroy(weapon);
    });
}

TEST(me_a_policeman_holds_his_rifle_with_both_hands) {
    patrol_case([](World& w, sp01::Session& s, Object*) {
        CHECK(w.kismet()->activate_input(pt2(w, 8162), 0));
        patrol_ticks(s, 12 + 2 * kSetup);
        auto* pawn = w.get_object(pt2(w, 8449), "ObjValue");
        if (!pawn) throw std::runtime_error("patrol cop was not spawned");
        auto* tree = animtree_runtime(w, w.get_object(pawn, "Mesh3p"));
        auto* control = tree ? tree->find_skel_control(names().make("LeftHandLocalIKController")) : nullptr;
        CHECK(control && w.get_object(pawn, "MyWeapon"));
        if (!control) return;
        const bool before = w.get_bool(pawn, "bEnableInverseKinematics");
        for (bool on : {true, false}) {
            w.set_bool(pawn, "bEnableInverseKinematics", on);
            for (int i = 0; i < 240; ++i) tree->tick(1.f / 30.f);
            const auto hand = placed(tree, "LeftHand"), grip = placed(tree, "LeftHand_GameIK");
            const float left = beyond(tree, grip.at);
            std::printf("    %s: %.4f from the grip, %.4f out of reach, strength %g\n", on ? "on" : "off",
                        apart(hand.at, grip.at), left, w.get_float(control, "ControlStrength"));
            CHECK(on ? w.get_float(control, "ControlStrength") > .9999f : w.get_float(control, "ControlStrength") < 1e-4f);
            if (on) CHECK_NEAR(apart(hand.at, grip.at), left, .02f);
        }
        std::printf("    his own setting: %d\n", before);
    });
}

// TdPawn.SetLeftHandWorldIKLocation: a script puts her hands on a ledge, in the world.
TEST(me_the_hands_reach_the_place_of_the_script) {
    both_poses([&](World& w, sp01::Session&, Object* pawn) {
        auto* tree = animtree_runtime(w, w.get_object(pawn, "Mesh1p"));
        CHECK(tree);
        if (!tree) return;
        for (const char* side : {"Left", "Right"}) {
            const std::string hand = std::string(side) + "Hand", name = hand + "WorldIKController";
            auto* control = tree->find_skel_control(names().make(name));
            CHECK(control);
            if (!control) continue;
            tree->tick(0);
            const auto before = placed(tree, hand.c_str(), 0);
            const auto shoulder = placed(tree, (std::string(side) + "Arm").c_str(), 0).at;
            const Vec3 goal{before.at.x + (shoulder.x - before.at.x) * .3f, before.at.y + (shoulder.y - before.at.y) * .3f,
                            before.at.z + 6.f};
            const uint8_t world = 0;
            std::memcpy(control->props + w.prop_of(control, "EffectorLocationSpace")->offset, &world, 1);
            w.set_vec(control, "EffectorLocation", goal);
            const auto strength = [&](float value) {
                w.set_float(control, "ControlStrength", value);
                w.set_float(control, "StrengthTarget", value);
                tree->tick(0);
            };
            strength(1);
            const auto after = placed(tree, hand.c_str(), 0);
            std::printf("    %s: %.4f from the place, it moved by %.3f\n", side, apart(after.at, goal), apart(after.at, before.at));
            CHECK(apart(after.at, goal) < .05f);
            CHECK(same_turn(after.turn, before.turn) > .99999f);
            CHECK(apart(placed(tree, (std::string(side) + "Arm").c_str(), 0).at, shoulder) < 1e-3f);
            strength(0);
            CHECK(apart(placed(tree, hand.c_str(), 0).at, before.at) < 1e-3f);
        }
    });
}

// TdPlayerPawn.SetHipsOffset and UpdateRightShoulderOffset, 00D134C0: the script moves the hips of both bodies along the
// axes of the actor, and the right shoulder along its own.
TEST(me_the_hips_and_the_shoulder_follow_the_script) {
    both_poses([&](World& w, sp01::Session&, Object* pawn) {
        const auto facing = quat_from_rot(w.get_rot(pawn, "Rotation"));
        const auto check = [&](const char* body, const char* name, const char* bone, Vec3 shift, bool own) {
            auto* tree = animtree_runtime(w, w.get_object(pawn, body));
            auto* control = tree ? tree->find_skel_control(names().make(name)) : nullptr;
            CHECK(control);
            if (!control) return;
            const auto put = [&](Vec3 v, float strength) {
                w.set_vec(control, "BoneTranslation", v);
                w.set_float(control, "ControlStrength", strength);
                w.set_float(control, "StrengthTarget", strength);
                tree->tick(0);
                return placed(tree, bone, 0);
            };
            const auto before = put({}, 1), whole = put(shift, 1), half = put(shift, .5f);
            const auto turn = own ? before.turn : facing;
            const auto want = quat_rotate(turn, shift);
            const Vec3 moved{whole.at.x - before.at.x, whole.at.y - before.at.y, whole.at.z - before.at.z};
            std::printf("    %s %s: moved (%.3f %.3f %.3f), wanted (%.3f %.3f %.3f)\n", body, bone, moved.x, moved.y, moved.z,
                        want.x, want.y, want.z);
            CHECK(apart(moved, want) < .02f);
            CHECK_NEAR(apart(half.at, before.at), apart(whole.at, before.at) / 2, .02f);
            CHECK(same_turn(whole.turn, before.turn) > .99999f);
            CHECK(apart(put({}, 1).at, before.at) < 1e-3f);
        };
        check("Mesh1p", "HipsControl", "Hips", {-12, 3, 2}, false);
        check("Mesh3p", "HipsControl", "Hips", {-12, 3, 2}, false);
        check("Mesh1p", "OneHandedRightShoulderOffset", "RightShoulder", {0, 4, -1}, true);
    });
}

// 012246B0. She runs into a wall: each hand goes to the place it touches, held inside a box in front of her.
TEST(me_the_hands_rest_on_the_wall) {
    both_poses([&](World& w, sp01::Session&, Object* pawn) {
        const auto state = w.get_byte(pawn, "AgainstWallState");
        for (const char* body : {"Mesh1p", "Mesh3p"}) {
            auto* tree = animtree_runtime(w, w.get_object(pawn, body));
            CHECK(tree);
            if (!tree) continue;
            const auto root = placed(tree, "root", 0);
            for (const char* side : {"Left", "Right"}) {
                const bool left = side[0] == 'L';
                auto* control = tree->find_skel_control(names().make(side));
                CHECK(control);
                if (!control) continue;
                const auto low = w.get_vec(control, "MinLocation"), high = w.get_vec(control, "MaxLocation");
                const Vec3 inside{(low.x + high.x) / 2, low.y * .3f + high.y * .7f, (low.z + high.z) / 2};
                const auto offset = w.get_vec(control, "HandOffset");
                // From the space of the bones to the world, by the bone that lies at its origin or not.
                const auto here = placed(tree, "root", 1);
                const auto back = quat_mul(root.turn, {-here.turn.x, -here.turn.y, -here.turn.z, here.turn.w});
                const auto turned = quat_rotate(back, {inside.x - here.at.x, inside.y - here.at.y, inside.z - here.at.z});
                w.set_vec(pawn, left ? "AgainstWallLeftHand" : "AgainstWallRightHand",
                          {root.at.x + turned.x - offset.x, root.at.y + turned.y - offset.y, root.at.z + turned.z - offset.z});
                w.set_byte(pawn, "AgainstWallState", left ? 2 : 3);
                w.set_vec(control, "EffectorLocation", low);
                w.set_vec(control, "TargetLocation", low);
                tree->tick(1.f / 30.f);
                const auto first = w.get_vec(control, "EffectorLocation"), target = w.get_vec(control, "TargetLocation");
                std::printf("    %s %s: goal %.3f off, first step %.4f of the way\n", body, side, apart(target, inside),
                            apart(first, low) / apart(target, low));
                CHECK(apart(target, inside) < .1f);
                CHECK_NEAR(apart(first, low) / apart(target, low), 6.f / 30.f, 1e-3f);
                // The other hand's wall does not move it, and the box holds it.
                w.set_byte(pawn, "AgainstWallState", left ? 3 : 2);
                w.set_vec(pawn, left ? "AgainstWallLeftHand" : "AgainstWallRightHand", {});
                tree->tick(1.f / 30.f);
                CHECK(apart(w.get_vec(control, "TargetLocation"), target) < 1e-6f);
                w.set_byte(pawn, "AgainstWallState", 1);
                tree->tick(1.f / 30.f);
                const auto held = w.get_vec(control, "TargetLocation");
                CHECK(held.x >= low.x && held.x <= high.x && held.y >= low.y && held.y <= high.y && held.z >= low.z &&
                      held.z <= high.z);
            }
        }
        w.set_byte(pawn, "AgainstWallState", state);
    });
}

// 01212E30 and 01214B80. Faith stands and turns: her feet stay where they are, up to a limit. Past it she steps with a
// clip of a quarter turn, and her legs follow by that quarter turn.
TEST(me_faith_steps_when_she_turns_on_the_spot) {
    both_poses([&](World& w, sp01::Session&, Object* pawn) {
        auto* tree = animtree_runtime(w, w.get_object(pawn, "Mesh"));
        CHECK(tree);
        if (!tree) return;
        const auto body = w.get_rot(pawn, "Rotation");
        auto* controller = w.get_object(pawn, "Controller");
        const auto view = w.get_rot(controller, "Rotation");
        // A view to one side turns her hips a little, so it stays the same until she is over her legs again.
        const auto look = [&](int32_t yaw) { w.set_rot(controller, "Rotation", {0, yaw, 0}); };
        const auto put_legs = [&](int32_t yaw) { std::memcpy(pawn->props + w.prop_of(pawn, "LegRotation")->offset, &yaw, 4); };
        // The PC keeps the angle of the legs within one turn, so it may be a whole turn away from the body.
        const auto legs = [&] { return body.yaw + int16_t(read_int_prop(w, pawn, "LegRotation") - body.yaw); };
        const auto hips = [&] {  // how far they turned, in degrees
            Quat q{};
            CHECK(tree->bone_transform(names().make("Hips"), 0, nullptr, &q));
            const auto side = quat_rotate(q, Vec3{1, 0, 0}), up = quat_rotate(q, Vec3{0, 1, 0});
            const auto& flat = std::hypot(side.x, side.y) > std::hypot(up.x, up.y) ? side : up;
            return std::atan2(flat.y, flat.x) * 57.29578f;
        };
        w.set_byte(pawn, "MovementState", 1);
        w.set_vec(pawn, "Velocity", {});
        put_legs(body.yaw);
        look(body.yaw);
        for (int i = 0; i < 30; ++i) tree->tick(1.f / 30.f);
        const float before = hips();
        float limit = 0.f;
        for (auto* node : tree->nodes())
            if (apt::is_a(node, "TdAnimNodeTurn") && tree->node_weight(node) > .5f) limit = w.get_float(node, "ExtendedRegionLimit");
        CHECK(limit > 45.f && limit < 170.f);
        for (const int side : {1, -1}) {
            put_legs(body.yaw);
            look(body.yaw);
            const auto turned = [&](float degrees) {
                w.set_rot(pawn, "Rotation", {0, body.yaw + side * int(degrees * 65536.f / 360.f), 0});
                tree->tick(1.f / 30.f);
            };
            for (int i = 0; i < 10; ++i) turned(45.f);
            CHECK_EQ(legs(), body.yaw);
            CHECK_NEAR(std::remainder(hips() - before, 360.f), 0.f, 4.f);
            const auto off = [&] {  // the hips against the legs
                return std::fabs(std::remainder(hips() - before - float(legs() - body.yaw) * (360.f / 65536.f), 360.f));
            };
            int ticks = 0;
            float furthest = 0.f;
            for (turned(limit + 5.f); ticks < 90 && std::abs(legs() - body.yaw) < 16384 - 1200; ++ticks) {
                turned(limit + 5.f);
                furthest = std::max(furthest, off());
            }
            CHECK(ticks > 5 && ticks < 60);
            // Her legs already turn. The clip turns its root too, and must not turn the body a second time.
            CHECK(furthest < 30.f);
            for (int i = 0; i < 30; ++i) turned(limit + 5.f);
            CHECK(std::abs(legs() - body.yaw - side * 16384) < 1200);  // the clip ends inside a tick
            look(legs());
            for (int i = 0; i < 30; ++i) turned(std::abs(legs() - body.yaw) * (360.f / 65536.f));  // over her legs again
            std::printf("    limit %g, stepped in %d ticks, legs %d, hips off by %.1f in the step, %.1f after it\n",
                        limit, ticks, legs() - body.yaw, furthest, off());
            CHECK_NEAR(off(), 0.f, 4.f);
        }
        w.set_rot(pawn, "Rotation", body);
        w.set_rot(controller, "Rotation", view);
        put_legs(body.yaw);
    });
}

// 01213A50 with the times of the first person tree: down in .1 s, up in .4, a little too far, at rest after 1.1 s.
TEST(me_faith_dips_when_she_lands) {
    both_poses([&](World& w, sp01::Session&, Object* pawn) {
        auto* tree = animtree_runtime(w, w.get_object(pawn, "Mesh1p"));
        auto* node = w.get_object(pawn, "LandNode1p");
        CHECK(tree && node);
        if (!tree || !node) return;
        auto height = [&] {
            Vec3 at{};
            CHECK(tree->bone_transform(names().make("EyeJoint"), 0, &at, nullptr));
            return at.z;
        };
        tree->tick(1.f / 30.f);
        const float rest = height();
        w.set_float(node, "Landed", 1.f);
        float lowest = 0.f, after = 0.f;
        int bottom = 0;
        for (int k = 1; k <= 36; ++k) {
            tree->tick(1.f / 30.f);
            const float moved = height() - rest;
            if (moved < lowest) lowest = moved, bottom = k;
            if (k > 10) after = std::max(after, std::abs(moved));
            if (k == 32) CHECK_EQ(w.get_float(node, "Landed"), 1.f);
        }
        std::printf("    dip %g at %d, then within %g\n", lowest, bottom, after);
        CHECK_EQ(bottom, 3);
        CHECK_NEAR(lowest, -8.1f, .5f);
        CHECK(after < 1.5f);  // her breathing
        CHECK_EQ(w.get_float(node, "Landed"), 0.f);
    });
}

// The nodes that choose or mix the poses of a move, by the machine code of the PC: 012118a0, 01213ed0, 01213350,
// 01211b60, 01213950, 0120e270 with 01214100, 01210e80 and 01214090.
TEST(me_faith_pose_nodes_follow_the_move) {
    both_poses([&](World& w, sp01::Session&, Object* pawn) {
        auto* controller = w.get_object(pawn, "Controller");
        const auto view = w.get_rot(controller, "Rotation");
        const auto body = w.get_rot(pawn, "Rotation");
        const auto put = [&](Object* o, const char* name, int32_t v) { std::memcpy(o->props + w.prop_of(o, name)->offset, &v, 4); };
        const auto move = [&](int index) { return apt::property(pawn, "Moves").element(index).object(); };
        for (const char* mesh : {"Mesh1p", "Mesh3p"}) {
            const bool third = std::string(mesh) == "Mesh3p";
            auto* tree = animtree_runtime(w, w.get_object(pawn, mesh));
            CHECK(tree);
            if (!tree) return;
            tree->tick(0);
            const auto ticks = [&](int state, int count = 30) {
                w.set_byte(pawn, "MovementState", uint8_t(state));
                for (int i = 0; i < count; ++i) tree->tick(1.f / 30.f);
            };
            // The node of this class that plays now, and the weights of its children.
            const auto playing = [&](const char* type) {
                Object* found = nullptr;
                for (auto* node : tree->nodes())
                    if (apt::is_a(node, type) && tree->node_weight(node) > .5f) found = node;
                return found;
            };
            const auto weighs = [&](const char* type, std::initializer_list<float> want) {
                auto* node = playing(type);
                bool same = node;
                std::string got;
                for (int i = 0; node && i < int(want.size()); ++i) {
                    const float weight = apt::property(node, "Children").element(i).field("Weight").as<float>(PropKind::Float);
                    same &= std::abs(weight - want.begin()[i]) < 1e-3f;
                    got += " " + std::to_string(weight);
                }
                if (!same) std::printf("    %s %s:%s\n", mesh, type, node ? got.c_str() : " does not play");
                return same;
            };
            const auto chooses = [&](const char* type, int want) {
                auto* node = playing(type);
                const int child = node ? apt::property(node, "ActiveChildIndex").as<int32_t>(PropKind::Int) : -1;
                if (child != want) std::printf("    %s %s: child %d, not %d\n", mesh, type, child, want);
                return child == want;
            };
            // She hangs: feet on the wall, free, then a look over each shoulder.
            auto* grab = move(3);
            w.set_byte(pawn, "CurrentGrabTurnType", 0);
            w.set_byte(grab, "GrabType", 0);
            w.set_byte(grab, "PreviousGrabType", 0);
            w.set_bool(grab, "bSlopedLedge", false);
            w.set_float(grab, "StartTurningAngle", 8192);
            w.set_vec(pawn, "MoveNormal", {1, 0, 0});
            w.set_vec(pawn, "MoveLedgeNormal", {0, 0, 1});
            ticks(3);
            CHECK(weighs("TdAnimNodeGrabbing", {1, 0, 0, 0, 0, 0}));
            CHECK(weighs("TdAnimNodeGrabSlope", {1, 0, 0}));
            w.set_vec(pawn, "MoveLedgeNormal", {0, .38268343f, .92387953f});  // 22.5 degrees
            ticks(3, 1);
            CHECK(weighs("TdAnimNodeGrabSlope", {.5f, 0, .5f}));
            w.set_vec(pawn, "MoveLedgeNormal", {0, -.8660254f, .5f});
            ticks(3, 1);
            CHECK(weighs("TdAnimNodeGrabSlope", {0, 1, 0}));
            w.set_byte(pawn, "CurrentGrabTurnType", 2);
            w.set_rot(controller, "Rotation", {0, body.yaw - 20480, 0});
            ticks(3, 1);
            CHECK(weighs("TdAnimNodeGrabbing", {0, 0, .5f, 0, .5f, 0}));
            w.set_rot(controller, "Rotation", {0, body.yaw + 14336, 0});
            ticks(3, 1);
            CHECK(weighs("TdAnimNodeGrabbing", {0, 0, 0, .75f, 0, .25f}));
            w.set_byte(pawn, "CurrentGrabTurnType", 0);
            w.set_byte(grab, "GrabType", 1);
            ticks(3);
            CHECK(weighs("TdAnimNodeGrabbing", {0, 1, 0, 0, 0, 0}));
            // On a narrow ledge, right, left, then still: the last pose stays.
            for (const float strafe : {.5f, -.5f, 0.f}) {
                w.set_float(move(30), "StrafeFactor", strafe);
                ticks(30);
                CHECK(chooses("TdAnimNodeLedgeWalk", strafe > 0.f ? 0 : 1));
            }
            for (const int hint : {1, 2, 3}) {
                w.set_byte(move(31), "TransferHint", uint8_t(hint));
                ticks(31);
                CHECK(chooses("TdAnimNodeGrabTransfer", hint - 1));
            }
            for (const float angle : {.78539816f, -.39269908f, 0.f}) {
                w.set_float(move(60), "SwingAngle", angle);
                ticks(60);
                const float front = std::max(angle, 0.f) * .63661977f, back = std::max(-angle, 0.f) * .63661977f;
                CHECK(weighs("TdAnimNodeSwing", {front, 1.f - front - back, back}));
            }
            // In play her root is put back in the space of the body; a film uses the other child.
            w.set_rot(controller, "Rotation", view);
            const bool film = w.get_bool(controller, "bCinematicMode");
            for (const bool on : {true, false}) {
                w.set_bool(controller, "bCinematicMode", on);
                ticks(1);
                CHECK(chooses("TdAnimNodeCinematicSwitch", on ? 0 : 1));
            }
            w.set_bool(controller, "bCinematicMode", film);
            if (third) {
                const auto aim = w.get_byte(move(1), "AimMode");
                w.set_byte(move(1), "AimMode", 3);
                ticks(1);
                CHECK(chooses("TdAnimNodeAimState", 1));
                w.set_byte(move(1), "AimMode", aim);
                ticks(1);
                CHECK(chooses("TdAnimNodeAimState", 0));
            }
        }
        put(pawn, "RemoteViewYaw", view.yaw);
        w.set_byte(pawn, "MovementState", 1);
    });
}

TEST(me_sp01_kismet_ai_edge_stationary_touch) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data || !stage) return;
    const std::string root(stage);
    const auto levels = sp01::read_levels(root + "/zone0.levels");
    MeRuntime rt;
    sp01::boot(rt, data, root + "/plain", levels, "FRA");
    sp01::Session session(rt);
    session.prepare(levels, root);
    auto game = session.start();
    if (!game.error.empty()) throw std::runtime_error(game.error);
    auto& w = session.scene.world;
    auto& k = *w.kismet();
    auto* touch = flight_export(w, "Edge_LookAt", 66);
    auto* volume = w.get_object(touch, "Originator");
    CHECK(touch->cls == w.linker().find_class("TdGame.SeqEvent_TdTouch"));
    CHECK(volume == flight_export(w, "Edge_LookAt", 81));
    w.set_float(touch, "ReTriggerDelay", 0);
    w.set_float(game.pawn, "VelocityMagnitude", 0);
    w.set_vec(game.pawn, "Velocity", {});
    w.set_vec(game.pawn, "Location", actor_shape(w, volume).location);
    CHECK(shapes_overlap(actor_shape(w, game.pawn), actor_shape(w, volume)));
    k.notify_touch(volume, game.pawn, true);
    CHECK(impulse(touch, 0));
    CHECK(apt::property(touch, "TouchedList").element(0).object() == game.pawn);
    // The event still waits for its tick, so it keeps this one for the end of that.
    k.notify_touch(volume, game.pawn, false);
    CHECK(!impulse(touch, 1));
    CHECK_EQ(apt::property(touch, "TouchedList").array().num, 0);
    SentOutputs sent(k);
    k.tick(1.f / 30);
    CHECK(sent.has(touch, 0) && sent.has(touch, 1));
    CHECK(w.event_errors().empty());
    CHECK(rt.vm->missing_natives().empty());
}

TEST(me_sp01_kismet_ai_flight_intro) {
    flight_world(0, [](sp01::Session& session, const GameStartup& game) {
        auto& w = session.scene.world;
        auto& k = *w.kismet();
        auto bridge = [&](int id) { return flight_export(w, "Escape_Intro-Off_Spt", id); };
        auto intro = [&](int id) { return flight_export(w, "Escape_Intro_Spt", id); };
        auto persistent = [&](int id) { return flight_export(w, "Escape_p", id); };
        auto* pc = game.player_controller;
        auto* pawn = game.pawn;
        auto* disable = persistent(1433);
        CHECK(k.activate_input(disable, 0));
        CHECK(w.get_bool(pc, "bDisableLoadFromLastCheckpoint"));
        CHECK(k.activate_input(persistent(1425), 0));
        CHECK(!w.get_bool(pc, "bDisableLoadFromLastCheckpoint"));
        w.set_bool(disable, "bCallHandler", false);
        CHECK(k.activate_input(disable, 0));
        CHECK(!w.get_bool(pc, "bDisableLoadFromLastCheckpoint"));

        auto* language = bridge(2723);
        const auto* original = w.game_config();
        ConfigDb synthetic;
        synthetic.files.emplace_back();
        synthetic.files.back().stem = "TdGame";
        int expected = 0;
        for (const char* locale : {"int", "FRA", "deu"}) {
            synthetic.files.back().name = std::string("TdGame.") + locale;
            w.set_game_config(synthetic);
            CHECK(k.activate_input(language, 0));
            for (int i = 0; i != 3; ++i) {
                CHECK(impulse(language, i) == (i == expected));
                flight_pin(language, i, "bHasImpulse", false);
            }
            flight_pin(language, expected, "bDisabled", true);
            CHECK(k.activate_input(language, 0));
            CHECK(!impulse(language, expected));
            flight_pin(language, expected++, "bDisabled", false);
        }
        w.set_game_config(*original);
        CHECK(k.activate_input(bridge(2710), 0));
        auto* mesh = w.get_object(bridge(1094), "StaticMeshComponent");
        CHECK(apt::property(mesh, "Materials").element(4).object() == bridge(1641));
        auto light = [&](int id, int mic, const char* parameter, float value) {
            CHECK(k.activate_input(bridge(id), 0));
            auto rows = apt::property(bridge(mic), "ScalarParameterValues");
            int matches = 0;
            for (int i = 0; i < rows.array().num; ++i) {
                auto row = rows.element(i);
                if (row.field("ParameterName").as<Name>(PropKind::Name) != names().make(parameter)) continue;
                CHECK_NEAR(row.field("ParameterValue").as<float>(PropKind::Float), value, .001f);
                ++matches;
            }
            CHECK_EQ(matches, 1);
        };
        light(2713, 1644, "LightUp", 1);
        light(2711, 1644, "LightUp", 0);
        light(2714, 1645, "LightSingle", 1);
        light(2712, 1645, "LightSingle", 0);

        // A visibility request is sufficient to exercise the owner-thread flush
        // without unloading any of this test's object references.
        auto& stream = *session.streaming;
        CHECK(!flight_bool(w, pc, "IsLoadingLevel"));
        CHECK(stream.release_request("Escape_Intro_Aud"));
        CHECK(stream.request("Escape_Intro_Aud", false));
        stream.tick(w.frame());
        CHECK(!stream.level_visible("Escape_Intro_Aud"));
        CHECK(flight_bool(w, pc, "IsLoadingLevel"));
        CHECK(stream.request("Escape_Intro_Aud", true));
        CHECK(k.activate_input(bridge(2698), 0));
        const int frame = k.frame();
        CHECK(k.activate_input(persistent(1464), 0));
        CHECK_EQ(k.frame(), frame);
        CHECK(!impulse(bridge(2698), 0));
        CHECK(stream.level_visible("Escape_Intro_Aud"));
        CHECK(!flight_bool(w, pc, "IsLoadingLevel"));

        // Only the first combo has a usable descriptor. None must never
        // become a literal package request, including in the latent update.
        auto* multi = w.new_subobject(w.linker().find_class("Engine.SeqAct_MultiLevelStreaming"), persistent(1564));
        w.set_object(multi, "ParentSequence", persistent(1564));
        auto* levels = w.prop_of(multi, "Levels");
        auto& rows = *reinterpret_cast<ScriptArray*>(multi->props + levels->offset);
        const int stride = prop_element_stride(prop_inner(levels));
        array_resize(rows, 3, stride);
        auto descriptors = apt::property(w.world_info(), "StreamingLevels");
        Object* level = nullptr;
        for (int i = 0; i < descriptors.array().num; ++i) {
            auto* candidate = descriptors.element(i).object();
            if (candidate && w.get_name(candidate, "PackageName") == names().make("Escape_Intro_Aud"))
                level = candidate;
        }
        if (!level) throw std::runtime_error("missing streaming descriptor");
        auto* unnamed = w.new_subobject(level->cls, w.world_info());
        w.set_name(unnamed, "PackageName", {});
        auto combos = apt::property(multi, "Levels");
        int row = 0;
        for (Object* descriptor : {level, unnamed, static_cast<Object*>(nullptr)}) {
            auto combo = combos.element(row++);
            CHECK(combo.field("LevelName").as<Name>(PropKind::Name).none());
            std::memcpy(const_cast<uint8_t*>(combo.field("Level").data), &descriptor, sizeof descriptor);
        }
        CHECK(stream.release_request("Escape_Intro_Aud"));
        const auto* audio = stream.state().find("Escape_Intro_Aud");
        CHECK(audio && audio->loaded && !audio->kismet_load);
        const int requests = stream.stats().requests;
        CHECK(k.activate_input(multi, 0));
        // Resident Escape_Intro_Aud re-arms kismet_load without a redundant load
        // request under batched story streaming, while None entries never issue a
        // literal "None" request (which would miss state_.find() and bump requests).
        CHECK_EQ(stream.stats().requests, requests);
        CHECK(audio->kismet_load);
        {
            SentOutputs sent(k);
            k.tick(1.f / 30);
            CHECK(w.get_bool(multi, "bStatusIsOk"));
            CHECK(sent.has(multi, 0));
        }

        // #2027 is a one-shot. Make it repeatable for the enter/leave pair.
        auto* touch = intro(2027);
        auto* trigger = w.get_object(touch, "Originator");
        flight_int(touch, "MaxTriggerCount", 0);
        w.set_float(touch, "ReTriggerDelay", 0);
        w.set_float(touch, "Momentum", 20.f);
        // The native touch path does not call TdTouch.ShouldActivate.
        w.set_float(pawn, "VelocityMagnitude", 0);
        w.set_vec(pawn, "Velocity", {});
        w.set_bool(touch, "bEnabled", false);
        CHECK(!k.touch_check(touch, trigger, pawn, true, true));
        CHECK(!k.touch_check(touch, trigger, pawn, true));
        CHECK_EQ(read_int_prop(w, touch, "TriggerCount"), 0);
        w.set_bool(touch, "bEnabled", true);
        for (int hp : {-1, 0}) {
            flight_int(pawn, "Health", hp);
            CHECK(!k.touch_check(touch, trigger, pawn, true));
        }
        flight_int(pawn, "Health", 100);
        auto* projectile = w.new_subobject(w.linker().find_class("Engine.Projectile"), trigger);
        w.set_object(projectile, "Instigator", pawn);
        w.set_bool(touch, "bUseInstigator", true);
        CHECK(k.touch_check(touch, trigger, projectile, true, true));
        CHECK_EQ(apt::property(touch, "TouchedList").array().num, 0);
        CHECK(k.touch_check(touch, trigger, projectile, true));
        CHECK(impulse(touch, 0));
        k.tick(1.f / 30);  // an event that still waits keeps the next one for later
        CHECK(w.get_object(touch, "Originator") == trigger && w.get_object(touch, "Instigator") == pawn);
        CHECK(!k.touch_check(touch, trigger, pawn, true));
        const float activation = w.get_float(touch, "ActivationTime");
        const bool player_only = w.get_bool(touch, "bPlayerOnly");
        w.set_bool(touch, "bEnabled", false);
        CHECK(!k.touch_check(touch, trigger, projectile, false, true));
        CHECK(!k.touch_check(touch, trigger, projectile, false));
        CHECK(!impulse(touch, 1));
        CHECK_EQ(read_int_prop(w, touch, "TriggerCount"), 1);
        CHECK(apt::property(touch, "TouchedList").element(0).object() == pawn);
        w.set_bool(touch, "bEnabled", true);
        CHECK(k.touch_check(touch, trigger, projectile, false, true));
        CHECK(w.get_float(touch, "ActivationTime") == activation);
        CHECK(w.get_bool(touch, "bPlayerOnly") == player_only);
        CHECK(k.touch_check(touch, trigger, projectile, false));
        CHECK(impulse(touch, 1));
        CHECK(!k.touch_check(touch, trigger, projectile, false));
        CHECK_EQ(apt::property(touch, "TouchedList").array().num, 0);

        // Synthetic cause, retail Actor.OnCauseDamage -> TakeDamage -> HandleDamage.
        auto* damage = intro(2025);
        auto* action = w.new_subobject(w.linker().find_class("Engine.SeqAct_CauseDamage"), intro(2034));
        w.set_object(action, "ParentSequence", intro(2034));
        w.set_object(action, "Instigator", pawn);
        w.set_float(action, "DamageAmount", 10.f);
        w.set_object(action, "DamageType", w.linker().find_class("TdGame.TdDmgType_Barge"));
        auto* targets = reinterpret_cast<ScriptArray*>(action->props + w.prop_of(action, "Targets")->offset);
        array_resize(*targets, 1, sizeof(Object*));
        static_cast<Object**>(targets->data)[0] = intro(951);
        CHECK(k.activate_input(action, 0));
        CHECK(impulse(damage, 0));
        CHECK_EQ(read_int_prop(w, damage, "TriggerCount"), 1);
        CHECK_NEAR(w.get_float(damage, "CurrentDamage"), 9.f, .001f);
        CHECK(k.activate_input(action, 0));
        CHECK_EQ(read_int_prop(w, damage, "TriggerCount"), 1);

        // A callback can throw during the sequence walk. A subsequent flush
        // must publish the visibility request without waiting for another tick.
        struct Interrupted {};
        session.set_action_observer([&](Object* node, int) {
            if (node == disable) throw Interrupted{};
        });
        k.restore_delayed_activation(disable->path(), 0, 0.f);
        bool interrupted = false;
        try {
            k.tick(1.f / 30);
        } catch (const Interrupted&) {
            interrupted = true;
        }
        session.set_action_observer({});
        CHECK(interrupted);
        CHECK(stream.release_request("Escape_Intro_Aud"));
        CHECK(stream.request("Escape_Intro_Aud", false));
        stream.tick(w.frame());
        CHECK(!stream.level_visible("Escape_Intro_Aud"));
        CHECK(stream.request("Escape_Intro_Aud", true));
        k.flush_level_streaming();
        CHECK(stream.level_visible("Escape_Intro_Aud"));
    });
}

TEST(me_sp01_kismet_ai_flight_buttons) {
    flight_world(0, [](sp01::Session& session, const GameStartup& game) {
        auto& w = session.scene.world;
        auto& k = *w.kismet();
        auto bridge = [&](int id) { return flight_export(w, "Escape_Intro-Off_Spt", id); };
        auto* pawn = game.pawn;
        auto* pc = game.player_controller;
        auto* move = apt::property(pawn, "Moves").element(39).object();
        // A timeout before reaching the pose cancels the one-shot interaction.
        auto* used = bridge(2731);
        auto loc = w.get_vec(bridge(2921), "Location");
        loc.x -= 50;
        loc.z = w.get_vec(bridge(1094), "Location").z + 93.2f;
        w.set_vec(pawn, "Location", loc);
        w.set_rot(pawn, "Rotation", {});
        w.set_rot(pc, "Rotation", {});
        CHECK_EQ(k.player_use(pawn, pc), 1);
        CHECK(w.get_bool(used, "bInteract"));
        CHECK(w.event(move, "OnTimer"));
        CHECK(!w.get_bool(used, "bInteract"));
        CHECK(!impulse(used, 0) && !impulse(used, 3));
        PadSample pad;
        pad.dt = 1.f / 30;
        CHECK(session.tick(pad));
        CHECK(!w.get_bool(used, "bActive"));
        CHECK_EQ(w.get_byte(pawn, "MovementState"), 1);
    });
    flight_world(0, [](sp01::Session& session, const GameStartup& game) {
        auto& w = session.scene.world;
        auto& k = *w.kismet();
        auto bridge = [&](int id) { return flight_export(w, "Escape_Intro-Off_Spt", id); };
        auto* pawn = game.pawn;
        auto* pc = game.player_controller;
        auto* move = apt::property(pawn, "Moves").element(39).object();
        // #13838 at +66 jumps past Interacted (+96) to +105 when
        // OkToInteract (#6550 at operand +80) returns zero.
        auto* start_interact = w.vm().find_function(move, names().make("StartInteract"));
        if (!start_interact || start_interact->script.size() < 106)
            throw std::runtime_error("missing StartInteract bytecode");
        const auto* code = start_interact->script.data();
        uint32_t callee = 0;
        std::memcpy(&callee, code + 80, sizeof callee);
        CHECK(code[66] == 0x07 && code[67] == 105 && code[68] == 0);
        CHECK(code[79] == 0x1c && w.linker().object(callee) ==
              w.vm().find_function(pawn, names().make("OkToInteract")));
        CHECK(code[95] == 0x1b && code[105] == 0x07);
        CHECK(!flight_bool(w, pawn, "OkToInteract"));
        PadSample pad;
        pad.dt = 1.f / 30;
        for (int id : {2921, 2922}) {
            auto* button = bridge(id);
            auto* used = bridge(id == 2921 ? 2731 : 2730);
            auto loc = w.get_vec(button, "Location");
            if (id == 2921) loc.x -= 50;
            else loc.y += 50;
            loc.z = w.get_vec(bridge(1094), "Location").z + 93.2f;
            w.set_vec(pawn, "Location", loc);
            w.set_rot(pawn, "Rotation", {0, id == 2921 ? 0 : -16384, 0});
            w.set_rot(pc, "Rotation", w.get_rot(pawn, "Rotation"));
            CHECK(k.check_activate(used, button, pawn, nullptr, true));
            CHECK(!w.get_bool(used, "bInteract"));
            pad.buttons = MeCross;
            CHECK(session.tick(pad));
            CHECK(!w.get_bool(used, "bInteract"));
            pad.buttons = 0;  // TdPlayerController.UseRelease +95 calls Use.
            CHECK(session.tick(pad));
            CHECK_EQ(w.get_byte(pawn, "MovementState"), 39);
            CHECK(w.get_object(move, "CurrentEvent") == used && w.get_object(move, "CurrentTrigger") == button);
            CHECK(w.get_bool(used, "bInteract") && w.get_bool(used, "bActive"));
            CHECK_EQ(k.player_use(pawn, pc), 0);
            CHECK(!impulse(used, 0) && !impulse(used, 3));
            int start = -1, finish = -1;
            for (int i = 0; i < 60 && finish < 0; ++i) {
                CHECK(session.tick(pad));
                if (impulse(used, 0)) {
                    CHECK_EQ(start, -1);
                    CHECK(w.get_bool(move, "bReachedTrigger"));
                    start = i;
                }
                CHECK(!impulse(used, 1) && !impulse(used, 2));
                if (impulse(used, 3)) finish = i;
            }
            CHECK(start > 0 && finish > start);
            CHECK(!w.get_bool(used, "bInteract"));
            CHECK_EQ(w.get_byte(pawn, "MovementState"), 1);
        }
        CHECK(session.tick(pad));
        CHECK(!w.get_bool(bridge(2730), "bActive"));
        CHECK(w.get_object(pawn, "Base") == bridge(1094));
        CHECK(w.get_bool(pawn, "bLockBase"));
    });
}

TEST(me_sp01_kismet_ai_flight_lift) {
    for (int hz : {30, 60}) for (bool office_first : {true, false}) {
        flight_world(0, [&](sp01::Session& session, const GameStartup& game) {
            auto& w = session.scene.world;
            auto& k = *w.kismet();
            auto bridge = [&](int id) { return flight_export(w, "Escape_Intro-Off_Spt", id); };
            auto* lift = bridge(1094);
            auto* enter = bridge(2718);
            auto* play = bridge(2703);
            auto* join = bridge(2715);
            auto* open = bridge(2693);
            auto* pawn = game.pawn;
            const auto start = w.get_vec(lift, "Location");
            // Standing position after the high-button animation.
            w.set_vec(pawn, "Location", {start.x - 120, start.y + 50, start.z + 93.2f});
            CHECK(k.activate_input(enter, 0));
            CHECK(w.get_object(pawn, "Base") == lift);
            CHECK(w.get_bool(pawn, "bLockBase"));
            CHECK(!w.get_bool(pawn, "bAllowMoveChange"));
            CHECK_NEAR(w.get_vec(pawn, "RelativeLocation").z, 93.2f, .01f);
            int exits = 0, joins = 0, next = 0;
            session.set_action_observer([&](Object* node, int pin) {
                if (node == join) ++joins;
                if (node == enter && pin == 1) ++exits;
                if (node == open) ++next;
            });
            CHECK(k.activate_input(play, 0));
            PadSample pad;
            pad.dt = 1.f / hz;
            bool carried = true;
            for (int i = 0; i < 5 * hz + 5; ++i) {
                if (i == hz && office_first) CHECK(k.send_remote(names().make("Office_Streamed"), pawn));
                CHECK(session.tick(pad));
                const auto floor = w.get_vec(lift, "Location");
                const auto pos = w.get_vec(pawn, "Location");
                const auto hit = session.scene.collision.trace(pos, {pos.x, pos.y, pos.z - 140}, {30, 30, 0});
                carried &= std::abs(pos.z - floor.z - 93.2f) < .02f &&
                           std::abs(pos.x - floor.x + 120) < .02f &&
                           std::abs(pos.y - floor.y - 50) < .02f &&
                           hit.actor == lift && hit.normal.z > .99f &&
                           w.get_object(pawn, "Base") == lift && w.get_byte(pawn, "Physics") == PHYS_Walking &&
                           w.get_bool(pawn, "bBlockActors") && w.get_bool(pawn, "bCollideActors");
                if (i == 2 * hz) {
                    CHECK_EQ(joins, int(office_first));
                    CHECK_EQ(exits, 0);
                    CHECK(w.get_bool(pawn, "bLockBase"));
                }
            }
            CHECK(carried);
            CHECK_NEAR(w.get_vec(lift, "Location").z - start.z, 1679.98828125f, .02f);
            if (!office_first) {
                CHECK_EQ(joins, 1);
                CHECK_EQ(exits, 0);
                CHECK(w.get_bool(pawn, "bLockBase"));
                CHECK(k.send_remote(names().make("Office_Streamed"), pawn));
                for (int i = 0; i < 4; ++i) CHECK(session.tick(pad));
            }
            CHECK_EQ(joins, 2);
            CHECK_EQ(next, 1);
            CHECK_EQ(exits, 1);
            CHECK(!w.get_bool(pawn, "bLockBase") && w.get_bool(pawn, "bAllowMoveChange"));
            session.set_action_observer({});
        });
    }
}

TEST(me_sp01_kismet_ai_flight_office) {
    flight_world(2, [](sp01::Session& session, const GameStartup& game) {
        auto& w = session.scene.world;
        auto& k = *w.kismet();
        auto cs = [&](int id) { return flight_export(w, "Escape_Off_CS", id); };
        auto* pawn = game.pawn;
        auto* pc = game.player_controller;
        auto* fov = cs(372);
        auto* action = cs(378);
        CHECK_NEAR(w.get_float(fov, "NewFOV"), 70.f, .001f);
        for (float f : {70.f, 90.f}) {
            w.set_float(fov, "NewFOV", f);
            CHECK(k.activate_input(fov, 0));
            CHECK(w.get_object(fov, "PlayerPawn") == pawn);
            CHECK_NEAR(w.get_float(pc, "DesiredFOV"), f, .001f);
            CHECK_NEAR(w.get_float(pc, "FOVZoomRate"), std::max(1.f, 2 * std::abs(90.f - f)), .001f);
        }
        // The native also accepts a controller target and follows myPawn.
        auto* variable = w.new_subobject(w.linker().find_class("Engine.SeqVar_Object"), cs(387));
        w.set_object(variable, "ObjValue", pc);
        auto links = apt::property(fov, "VariableLinks").element(0).field("LinkedVariables").array();
        if (links.num != 1) throw std::runtime_error("expected a single camera target");
        auto& link = *static_cast<Object**>(links.data);
        auto* local_pawn = link;
        link = variable;
        w.set_float(fov, "NewFOV", 82.f);
        CHECK(k.activate_input(fov, 0));
        CHECK(w.get_object(fov, "PlayerPawn") == pawn);
        CHECK_NEAR(w.get_float(pc, "DesiredFOV"), 82.f, .001f);
        CHECK_NEAR(w.get_float(pc, "FOVZoomRate"), 16.f, .001f);
        // Leave the cached Targets populated while the connector resolves to None.
        w.set_object(variable, "ObjValue", nullptr);
        auto property_name = apt::property(fov, "VariableLinks").element(0).field("PropertyName");
        const Name saved = property_name.as<Name>(PropKind::Name);
        const Name none{};
        std::memcpy(const_cast<uint8_t*>(property_name.data), &none, sizeof none);
        w.set_float(fov, "NewFOV", 59.f);
        CHECK(k.activate_input(fov, 0));
        CHECK(apt::property(fov, "Targets").element(0).object() == pc);
        CHECK(!w.get_object(fov, "PlayerPawn"));
        CHECK_NEAR(w.get_float(pc, "DesiredFOV"), 82.f, .001f);
        std::memcpy(const_cast<uint8_t*>(property_name.data), &saved, sizeof saved);
        link = local_pawn;
        CHECK(k.activate_input(action, 0));
        CHECK(w.get_object(action, "PlayerPawn") == pawn);
        CHECK(w.get_object(action, "DestinationActor") == cs(438));
        CHECK_EQ(w.get_byte(pawn, "MovementState"), 93);
        auto* move = apt::property(pawn, "Moves").element(93).object();
        const auto location = w.get_vec(cs(438), "Location");
        const auto target = w.get_vec(move, "TargetLocation");
        CHECK(target.x == location.x && target.y == location.y && target.z == location.z);
        CHECK(w.get_rot(move, "TargetRotation").yaw == w.get_rot(cs(438), "Rotation").yaw);
        k.tick(1.f / 30);
        CHECK(!impulse(action, 0) && !impulse(action, 1));
        CHECK(w.event_parms(action, "AbortScriptedMove", {}, {}, true));
        CHECK(w.event_parms(action, "FinishScriptedMove", {}, {}, true));
        CHECK(impulse(action, 1) && !impulse(action, 0));
        w.set_byte(pawn, "MovementState", 1);
        k.tick(1.f / 30);
        CHECK(!impulse(action, 0) && !impulse(action, 1));
        CHECK(k.activate_input(action, 0));
        CHECK(w.event_parms(action, "FinishScriptedMove", {}, {}, true));
        CHECK(impulse(action, 0) && !impulse(action, 1));
        w.set_byte(pawn, "MovementState", 1);
        k.tick(1.f / 30);
        CHECK(!impulse(action, 0) && !impulse(action, 1));
        auto office = [&](int id) { return flight_export(w, "Escape_Off_Spt", id); };
        CHECK(k.activate_input(office(10171), 0));
        CHECK(impulse(office(11164), 0));

        // #386 is the base Engine event and substitutes only projectile owners.
        auto* touch = cs(386);
        auto* trigger = cs(441);
        CHECK(touch->cls == w.linker().find_class("Engine.SeqEvent_Touch"));
        CHECK(w.get_bool(touch, "bUseInstigator") && w.get_bool(touch, "bForceOverlapping"));
        flight_int(touch, "MaxTriggerCount", 0);
        w.set_float(touch, "ReTriggerDelay", 0);
        auto query = [&]() {
            bool result = false;
            CHECK(w.event_parms(touch, "CheckTouchActivate", [&](Function* fn, uint8_t* p) {
                std::memcpy(p + fn->find_prop(names().make("InOriginator"))->offset, &trigger, sizeof trigger);
                std::memcpy(p + fn->find_prop(names().make("InInstigator"))->offset, &pawn, sizeof pawn);
                auto* test = fn->find_prop(names().make("bTest"));
                bool_set(test, p + test->offset, true);
            }, [&](Function* fn, const uint8_t* p) {
                result = bool_get(fn->return_prop, p + fn->return_prop->offset);
            }, true));
            return result;
        };
        auto center = actor_shape(w, trigger).location;
        w.set_vec(pawn, "Location", {center.x + 10000, center.y, center.z});
        CHECK(!query());
        w.set_vec(pawn, "Location", center);
        flight_int(pawn, "Health", 0);
        CHECK(!query());
        flight_int(pawn, "Health", 100);
        for (float speed : {0.f, 320.f}) {
            w.set_vec(pawn, "Velocity", {speed, 0, 0});
            w.set_float(pawn, "VelocityMagnitude", speed);
            CHECK(query());
            CHECK(k.touch_check(touch, trigger, pawn, true));
            CHECK(w.get_object(touch, "Originator") == trigger && w.get_object(touch, "Instigator") == pawn);
            CHECK(apt::property(touch, "TouchedList").element(0).object() == pawn);
            CHECK(k.touch_check(touch, trigger, pawn, false));
            CHECK_EQ(apt::property(touch, "TouchedList").array().num, 0);
        }
    });
}

TEST(me_sp01_kismet_ai_flight_street_none_viewpoint) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* plain = std::getenv("ME_CAMPAIGN_PLAIN");
    if (!data || !plain) return;
    MeRuntime rt;
    sp01::boot(rt, data, plain, campaign::chapter_for_map("Escape_p")->zones.at(7), "INT");
    auto* cls = rt.linker.find_class("TdGame.TdAimBot");
    auto* fn = rt.linker.find_function(cls, names().make("GetTargetViewpointLocation"));
    // GOG 41238, Target.GetViewpointLocation() on the false arm of the
    // conditional. The local Target is None. A PC Vector occupies 12 bytes.
    if (!fn || fn->script.size() < 103 || fn->script[81] != EX_Context ||
        fn->script[91] != EX_VirtualFunction) throw std::runtime_error("unexpected viewpoint expression");
    std::vector<uint8_t> locals(fn->props_size);
    Frame frame{};
    frame.node = fn;
    frame.object = cls->cdo;
    frame.code = fn->script.data();
    frame.code_size = int32_t(fn->script.size());
    frame.locals = locals.data();
    frame.ip = 81;
    float result[] = {1, 2, 3, 4};
    try {
        rt.vm->step(frame, cls->cdo, reinterpret_cast<uint8_t*>(result));
    } catch (const VmError& error) {
        std::printf("    %s\n", error.message.c_str());
        CHECK(false);
        return;
    }
    CHECK_EQ(frame.ip, 102);
    for (int i = 0; i < 3; ++i) CHECK_EQ(result[i], 0.f);
    CHECK_EQ(result[3], 4.f);
}

// GOG 41238 script reference: invoking the two TdBotPawn handlers
// directly on these targets with the matching input impulse gives the
// flags below. AIImmobile leaves the pawn flag clear.
TEST(me_sp01_kismet_ai_flight_street_receivers) {
    flight_world(7, [](sp01::Session& session, const GameStartup&) {
        auto& w = session.scene.world;
        auto& k = *w.kismet();
        auto spt = [&](int id) { return flight_export(w, "Escape_St1_Spt", id); };
        CHECK(k.activate_input(spt(14261), 0));
        CHECK(k.activate_input(spt(14258), 0));
        CHECK(k.activate_input(spt(14255), 0));
        for (int i = 0; i < 120; ++i) k.tick(1.f / 30);
        for (int id : {13905, 13906, 13907, 14285}) {
            auto* op = spt(id);
            auto targets = k.linked_object_values(op, "Target");
            CHECK_EQ(targets.size(), id == 14285 ? 3u : 1u);
            for (auto* p : targets)
                if (!w.is_live(p)) throw std::runtime_error("street factory did not spawn a pawn");
            for (int pin : {0, 1}) {
                CHECK(k.activate_input(op, pin));
                for (auto* p : targets) {
                    auto* ai = w.get_object(p, "Controller");
                    if (id != 14285) {
                        CHECK(!w.get_bool(p, "bImmobile"));
                        CHECK_EQ(w.get_bool(ai, "bIsImmobile"), pin == 0);
                    } else {
                        CHECK_EQ(w.get_bool(p, "bForceStasis"), pin == 0);
                        CHECK_EQ(w.get_bool(p, "bStasis"), pin == 0);
                    }
                }
                k.tick(1.f / 30);
            }
        }
    });
}

// The barge door (Interp 14206) hears a hit on each side: Play from one, Reverse from the other, and it has no flag
// that rewinds it. A second hit from the same side leaves it where it stands (0x00e51d70). The game ships the output
// of the other side disabled, so a hit there does nothing; its Reverse brings the door back from there (0x00e52308).
TEST(me_flight_barge_door_goes_on_from_where_it_stands) {
    flight_world(7, [](sp01::Session& session, const GameStartup&) {
        auto& w = session.scene.world;
        auto& k = *w.kismet();
        auto* interp = flight_export(w, "Escape_St1_Spt", 14206);
        const auto doors = k.linked_object_values(interp, "Bargedoor");
        CHECK_EQ(doors.size(), 1u);
        if (doors.size() != 1 || !doors[0]) return;
        const auto yaw = [&] { return w.get_rot(doors[0], "Rotation").yaw; };
        const auto hit = [&] { CHECK(k.activate_output_link(flight_export(w, "Escape_St1_Spt", 14638), 0)); };
        std::vector<int> turns;
        const auto run = [&] {
            turns.assign(1, yaw());
            for (int i = 0; i < 20; ++i) {
                k.tick(1.f / 30);
                turns.push_back(yaw());
            }
        };
        const int shut = yaw();
        hit();
        run();
        const auto there = turns;
        const int open = yaw();
        std::printf("    door shut %d open %d\n", shut, open);
        CHECK(std::abs(open - shut) > 8000);
        CHECK(!w.get_bool(interp, "bActive"));
        hit();
        run();
        for (int at : turns) CHECK(std::abs(at - open) <= 1);
        CHECK(!w.get_bool(interp, "bActive"));
        CHECK(!k.activate_output_link(flight_export(w, "Escape_St1_Spt", 14636), 0));
        run();
        for (int at : turns) CHECK(std::abs(at - open) <= 1);
        CHECK(k.activate_input(interp, 1));
        run();
        // The way back passes the places of the way there, without a jump.
        const auto widest = [](const std::vector<int>& at) {
            int most = 0;
            for (size_t i = 1; i < at.size(); ++i) most = std::max(most, std::abs(at[i] - at[i - 1]));
            return most;
        };
        CHECK(widest(turns) <= widest(there) + 100);
        CHECK(std::abs(yaw() - shut) <= 1);
        CHECK_EQ(w.get_float(interp, "Position"), 0.f);
        CHECK(!w.get_bool(interp, "bActive"));
    });
}

// LevelReset sends Reverse to the doors of the lift (Interp 10578; its twin 10579 holds no door). Shut doors stay shut: the PC goes back
// from the present place, it does not jump to the end first. Open ones shut in the time of the way back.
TEST(me_flight_level_reset_leaves_shut_lift_doors_shut) {
    flight_world(2, [](sp01::Session& session, const GameStartup&) {
        auto& w = session.scene.world;
        auto& k = *w.kismet();
        const auto spt = [&](int id) { return flight_export(w, "Escape_Off_Spt", id); };
        const int id = 10578, reset = 11075, open = 11091;
        std::vector<Object*> doors;
        for (const char* group : {"lowerdoors", "lowerdoors2"})
            for (auto* door : k.linked_object_values(spt(id), group)) doors.push_back(door);
        CHECK(doors.size() >= 2);
        std::vector<Vec3> shut;
        for (auto* door : doors) shut.push_back(w.get_vec(door, "Location"));
        const auto away = [&] {
            float most = 0.f;
            for (size_t i = 0; i < doors.size(); ++i) {
                const auto at = w.get_vec(doors[i], "Location");
                most = std::max(most, std::hypot(at.x - shut[i].x, at.y - shut[i].y, at.z - shut[i].z));
            }
            return most;
        };
        const auto farthest = [&] {
            float most = 0.f;
            for (int i = 0; i < 60; ++i) k.tick(1.f / 30), most = std::max(most, away());
            return most;
        };
        CHECK(k.activate_output_link(spt(reset), 0));
        CHECK(farthest() < .01f);
        CHECK(!w.get_bool(spt(id), "bActive"));
        CHECK(k.activate_output_link(spt(open), 0));
        farthest();
        const float gap = away();
        std::printf("    doors %d open by %.2f\n", id, gap);
        CHECK(gap > 20.f);
        CHECK(k.activate_output_link(spt(reset), 0));
        CHECK(farthest() <= gap + .01f);
        CHECK(away() < .01f);
    });
}

// The class in a field of an object.
Object** class_slot(World& w, Object* o, const char* field) { return reinterpret_cast<Object**>(o->props + w.prop_of(o, field)->offset); }

// A spawner of this zone gets a factory that lays `weapon` down, and runs. Answers the pickup.
Object* lay_weapon_down(sp01::Session& session, Object* weapon) {
    auto& w = session.scene.world;
    auto& k = *w.kismet();
    auto* base = w.linker().find_class("TdGame.SeqAct_TdActorFactory");
    auto* pickup_class = w.linker().find_class("TdGame.TdPickup");
    Object* op = nullptr;
    for (auto* seq : k.sequences())
        for (auto* node : k.sequence_objects(seq))
            if (!op && node && node->is_a(base) && node->cls == base) op = node;
    CHECK(op && weapon && pickup_class);
    if (!op || !weapon || !pickup_class) return nullptr;
    auto* factory = const_cast<Vm&>(w.vm()).new_object(w.linker().find_class("TdGame.TdActorFactoryPickup"), op, names().make("LayDown"));
    CHECK(factory);
    if (!factory) return nullptr;
    store_reference(factory, w.prop_of(factory, "InventoryClass")->offset, weapon);
    w.set_bool(factory, "bLiveForever", true);
    w.set_object(op, "Factory", factory);
    flight_int(op, "SpawnCount", 1);
    for (const char* field : {"MainWeaponAmmoDrop_Easy", "MainWeaponAmmoDrop_Medium", "MainWeaponAmmoDrop_Hard"})
        flight_int(op, field, 3);
    const auto how = ai_arrival;
    ai_arrival = AiArrival::Stages;  // the way of the console for policemen, a weapon does not take it
    const auto find = [&] {
        Object* found = nullptr;
        for (auto* actor : w.actors())
            if (w.is_live(actor) && actor->is_a(pickup_class)) found = actor;
        return found;
    };
    CHECK(!find());
    CHECK(k.activate_input(op, 0));
    for (int i = 0; i < 120 && !find(); ++i) k.tick(1.f / 30);
    ai_arrival = how;
    auto* pickup = find();
    CHECK(pickup);
    return pickup;
}

// 011bd460: a spawner whose factory is a TdActorFactoryPickup lays a weapon down. The convoy gets its sniper rifle this way.
TEST(me_flight_spawner_lays_a_weapon_down) {
    flight_world(2, [](sp01::Session& session, const GameStartup&) {
        auto& w = session.scene.world;
        auto* weapon = w.linker().find_class("TdSharedContent.TdWeapon_AssaultRifle_FNSCARL");
        auto* pickup = lay_weapon_down(session, weapon);
        if (!pickup) return;
        auto* inside = w.get_object(pickup, "Inventory");
        CHECK(inside && inside->cls == weapon);
        CHECK(*class_slot(w, pickup, "InventoryClass") == weapon);
        CHECK(w.get_object(pickup, "PickMesh"));
        CHECK_EQ(w.get_float(pickup, "LifeSpan"), 0.f);
        CHECK_EQ(apt::property(pickup, "AmmoCount").as<int32_t>(PropKind::Int), 3);
    });
}

// The class of the weapon can come with a level, as the Barrett M95 of the convoy does. The level leaves while the pickup
// lies there. Its classes and what their defaults need stay in memory, only their paths go, so the pickup is still whole.
// The check behind the list of holders (ME_GC=check) throws for a reference that did leave and that nobody reported.
TEST(me_flight_level_leaves_while_its_weapon_lies_there) {
    flight_world(4, [](sp01::Session& session, const GameStartup& game) {
        auto& w = session.scene.world;
        auto& lk = w.linker();
        const char* level = "Escape_R1_Spt";
        const auto mode = lk.collector();
        lk.set_collector(Collector::Check);
        auto* base = lk.find_class("TdGame.TdWeapon");
        Class* weapon = nullptr;
        for (auto* o : lk.objects()) {
            if (!o || o->kind != ObjKind::Class || !o->package || o->package->name() != level) continue;
            auto* type = static_cast<Class*>(o);
            if (!weapon && type->cdo && type->cdo->is_a(base)) weapon = type;
        }
        CHECK(weapon && (weapon->lifetime & kMayLeave));
        if (!weapon) return;
        std::printf("    %s of %s\n", names().str(weapon->name).c_str(), level);
        auto* pickup = lay_weapon_down(session, weapon);
        if (!pickup) return;
        auto* inside = w.get_object(pickup, "Inventory");
        CHECK(inside && *class_slot(w, pickup, "InventoryClass") == weapon);

        auto& stream = *session.streaming;
        PadSample pad;
        pad.dt = 1.f / 30;
        CHECK(stream.release_request(level));
        for (int i = 0; i < 300 && stream.level_loaded(level); ++i) CHECK(session.tick(pad));
        CHECK(!stream.level_loaded(level));
        CHECK(w.is_live(pickup) && w.is_live(game.pawn));
        CHECK(*class_slot(w, pickup, "InventoryClass") == weapon && !(weapon->lifetime & kLeft));
        CHECK(w.get_object(pickup, "Inventory") == inside && w.is_live(inside) && inside->cls == weapon);
        CHECK(w.get_object(pickup, "PickMesh") && !(w.get_object(pickup, "PickMesh")->lifetime & kLeft));
        for (int i = 0; i < 70; ++i) CHECK(session.tick(pad));  // the check looks at everything every 60 ticks
        CHECK_EQ(lk.missed_references(), size_t(0));
        lk.set_collector(mode);
    });
}

// GOG 0125ae02..0125ae81 updates each associated spawner and consumes
// one MSVCR80 rand result per non-null entry in SpawnedList order.
TEST(me_sp01_kismet_ai_flight_street_damping) {
    flight_world(7, [](sp01::Session& session, const GameStartup&) {
        auto& w = session.scene.world;
        auto& k = *w.kismet();
        auto lw = [&](int id) { return flight_export(w, "Escape_St1_LW", id); };
        // GOG 0x00fbea3c takes the initial remainder from the same rand() as landing recovery.
        for (int id : {4612, 4613, 4614}) {
            auto* op = lw(id);
            const auto next = 214013u * core_natives_crt_state() + 2531011u;
            CHECK(k.activate_input(op, 0));
            CHECK_EQ(core_natives_crt_state(), next);
            CHECK_EQ(w.get_float(op, "Remainder"), float((next >> 16) & 32767) / 32767.f);
        }
        for (int i = 0; i < 90; ++i) k.tick(1.f / 30);
        for (int id : {4674, 4673}) {
            auto* op = lw(id);
            const float lo = id == 4674 ? .000060f : .00060f;
            const float hi = id == 4674 ? .000064f : .00064f;
            auto targets = k.linked_object_values(op, "Target");
            CHECK_EQ(targets.size(), id == 4674 ? 1u : 2u);
            uint32_t state = core_natives_crt_state();
            CHECK(k.activate_input(op, 0));
            for (auto* target : targets) {
                if (!w.is_live(target)) throw std::runtime_error("street crowd did not spawn");
                auto* spawner = w.get_object(target, "Spawner");
                if (!spawner) throw std::runtime_error("missing crowd spawner");
                CHECK_EQ(w.get_float(spawner, "MinVelDamping"), lo);
                CHECK_EQ(w.get_float(spawner, "MaxVelDamping"), hi);
                auto list = apt::property(spawner, "SpawnedList");
                CHECK(list.array().num > 0);
                for (int i = 0; i < list.array().num; ++i) {
                    auto* agent = list.element(i).object();
                    if (!agent) continue;
                    state = 214013u * state + 2531011u;
                    const float u = float((state >> 16) & 32767) * (1.f / 32767.f);
                    CHECK_EQ(w.get_float(agent, "VelDamping"), lo + (hi - lo) * u);
                }
            }
            CHECK_EQ(core_natives_crt_state(), state);
        }
    });
}

// GOG 41238, 01bPlaza_Tunnels, frames 68 and 169 activate these two
// actions. At frame 300 every linked officer has completed all five setup
// phases with the assault template and a loaded SCAR-L.
TEST(me_sp01_kismet_ai_flight_plaza_inventory) {
    flight_world(8, [](sp01::Session& session, const GameStartup&) {
        auto& w = session.scene.world;
        auto& k = *w.kismet();
        auto tunnel = [&](int id) { return flight_export(w, "Escape_St1-Plaza_Spt", id); };
        for (int id : {5025, 5026}) {
            auto* op = tunnel(id);
            auto* factory = w.get_object(op, "Factory");
            CHECK(apt::property(op, "BotTemplate").object() == w.linker().find_class("TdGame.AITemplate_Default"));
            CHECK(!apt::property(factory, "Template").object());
            CHECK(k.linked_object_values(op, "RecycleBot 1").empty());
            CHECK(k.activate_input(op, 0));
        }
        for (int i = 0; i < 120; ++i) k.tick(1.f / 30);
        for (int id : {5194, 5196, 5198, 5174, 5175, 5176}) {
            auto* pawn = w.get_object(tunnel(id), "ObjValue");
            if (!w.is_live(pawn)) throw std::runtime_error("missing Plaza assault pawn");
            auto* ctrl = w.get_object(pawn, "Controller");
            auto* tmpl = w.get_object(ctrl, "myTemplate");
            auto* weapon = w.get_object(pawn, "Weapon");
            CHECK(tmpl && tmpl->cls == w.linker().find_class("TdGame.AITemplate_Assault"));
            CHECK_EQ(read_int_prop(w, pawn, "SetupTemplateCount"), 5);
            CHECK(weapon && apt::type_name(weapon) == "TdWeapon_AssaultRifle_FNSCARL");
            if (weapon) CHECK_EQ(read_int_prop(w, weapon, "AmmoCount"), 30);
        }
    });
}

TEST(me_sp01_kismet_ai_flight_crowds) {
    flight_world(0, [](sp01::Session& session, const GameStartup&) {
        auto& w = session.scene.world;
        auto& k = *w.kismet();
        auto lw = [&](int id) { return flight_export(w, "Escape_Intro_LW", id); };
        k.tick(1.f / 30);
        k.tick(1.f / 30);
        for (int i = 4156; i <= 4160; ++i) {
            CHECK(w.get_bool(lw(i), "bActive"));
            CHECK(w.get_bool(lw(i), "bSpawningActive"));
            CHECK(apt::property(lw(i), "SpawnedList").array().num <= 1);
        }
        for (int i = 0; i < 60; ++i) k.tick(1.f / 30);
        for (int i = 4156; i <= 4160; ++i) {
            auto* op = lw(i);
            const int count = i == 4158 ? 5 : 8;
            auto list = apt::property(op, "SpawnedList");
            CHECK_EQ(list.array().num, count);
            auto* first = list.element(0).object();
            CHECK(w.is_live(first));
            CHECK(w.get_object(first, "Spawner") == op);
            CHECK(w.get_bool(w.get_object(first, "LightEnvironment"), "bEnabled"));
            CHECK(k.activate_input(op, 1));
            if (i == 4156) CHECK(k.activate_input(op, 2));
            k.tick(1.f / 30);
            CHECK(!w.get_bool(op, "bActive"));
            CHECK_EQ(list.array().num, count);
            CHECK(w.is_live(first));
            CHECK(k.activate_input(op, 2));
            CHECK_EQ(list.array().num, 0); // 00fbef98 runs immediately on an inactive action.
            k.tick(1.f / 30);
            CHECK_EQ(list.array().num, 0);
            CHECK(!w.is_live(first));
        }

        auto* op = lw(4156);
        auto list = apt::property(op, "SpawnedList");
        auto* base = flight_action(w, "Engine.SeqAct_CrowdSpawner", w.get_object(op, "ParentSequence"), nullptr);
        CHECK(k.activate_input(base, 0));
        CHECK(w.get_bool(base, "bSpawningActive"));
        for (int pin : {1, 2}) {
            CHECK(k.activate_input(op, pin));
            CHECK(k.activate_input(op, 0));
            CHECK(w.get_bool(op, "bSpawningActive"));
            CHECK_EQ(read_int_prop(w, op, "TotalSpawnNum"), 0);
            auto times = apt::property(op, "SpawnLocsHiddenTimes");
            CHECK_EQ(times.array().num, 7);
            for (int i = 0; i < times.array().num; ++i)
                CHECK(times.element(i).as<float>(PropKind::Float) == 3.4e38f);
            k.tick(.5f);
            CHECK(list.array().num > 0);
            CHECK(k.activate_input(op, 1));
            k.tick(1.f / 30);
        }
        CHECK(k.activate_input(op, 2));
        CHECK(k.activate_input(op, 0));
        k.tick(.5f);
        const int before = list.array().num;
        CHECK(before > 1);
        CHECK(w.destroy(list.element(0).object()));
        k.tick(0.f);
        CHECK_EQ(list.array().num, before - 1);
        auto* survivor = list.element(0).object();
        CHECK(w.event(op, "Reset")); // Engine #18533 calls native KillAgents.
        CHECK_EQ(list.array().num, 0);
        CHECK(!w.is_live(survivor));
        k.tick(.5f);
        auto* agent = list.element(0).object();
        CHECK(w.is_live(agent));
        CHECK(k.activate_input(op, 1));
        k.tick(1.f / 30);
        CHECK(w.is_live(agent));
        k.remove_level({op});
        CHECK_EQ(list.array().num, 0);
        CHECK(!w.is_live(agent));
    });
}

TEST(me_sp01_kismet_ai_flight_swat_glass) {
    flight_world(2, [](sp01::Session& session, const GameStartup& game) {
        auto& w = session.scene.world;
        auto& k = *w.kismet();
        auto office = [&](int id) { return flight_export(w, "Escape_Off_Spt", id); };
        CHECK(k.send_remote(names().make("Office_CS_Finished"), game.pawn));
        for (int i = 0; i < 6 + 3 * kSetup; ++i) k.tick(1.f / 30);
        CHECK_EQ(read_int_prop(w, office(10625), "SpawnedCount"), 3);
        for (int id : {11604, 11607, 11587}) {
            auto* pawn = w.get_object(office(id), "ObjValue");
            auto* ctrl = w.get_object(pawn, "myController");
            CHECK(w.is_live(pawn) && w.is_live(ctrl));
            CHECK(w.get_bool(ctrl, "bMuted"));
        }
        CHECK(k.activate_input(office(10648), 1));
        auto* first = w.get_object(office(11604), "ObjValue");
        CHECK(!w.get_bool(w.get_object(first, "myController"), "bMuted"));

        // Without Target links the same two inputs control the global manager.
        auto* info = w.get_object(w.world_info(), "Game");
        auto* voice = w.get_object(info, "VoiceOverManager");
        CHECK(voice);
        auto* mute = office(10648);
        for (int id : {11604, 11607, 11587}) w.set_object(office(id), "ObjValue", nullptr);
        CHECK(k.activate_input(mute, 0));
        CHECK(w.get_bool(voice, "bMuted"));
        CHECK(k.activate_input(mute, 1));
        CHECK(!w.get_bool(voice, "bMuted"));
        w.set_object(office(11604), "ObjValue", first);

        CHECK(k.activate_input(office(10133), 0));
        CHECK(w.get_bool(first, "bForceWalking"));
        CHECK(k.activate_input(office(10597), 0));
        CHECK(w.get_bool(first, "bForceCombatRange_Max"));
        CHECK_NEAR(w.get_float(first, "ForcedCombatRange_Max"), 3072.f, .001f);
        CHECK_NEAR(w.get_float(first, "ForcedCombatRange_Preferred"), 512.f, .001f);
        CHECK(k.activate_input(office(10597), 1));
        CHECK(!w.get_bool(first, "bForceCombatRange_Max"));
        CHECK(k.activate_input(office(10133), 1));
        CHECK(!w.get_bool(first, "bForceWalking"));

        auto* noise = flight_action(w, "Engine.SeqAct_MakeNoise", office(11467), office(4521));
        w.set_object(office(4521), "Instigator", game.pawn);
        w.set_float(noise, "Loudness", .75f);
        w.set_float(game.pawn, "noise1time", -1.f);
        CHECK(k.activate_input(noise, 0));
        CHECK_NEAR(w.get_float(game.pawn, "noise1loudness"), .75f, .001f);
        w.set_object(office(4521), "Instigator", nullptr);

        auto* cause = flight_action(w, "Engine.SeqAct_CauseDamage", office(11467), office(4521));
        w.set_object(cause, "Instigator", game.pawn);
        w.set_float(cause, "DamageAmount", 10.f);
        auto* barge = w.linker().find_class("TdGame.TdDmgType_Barge");
        CHECK(barge);
        std::memcpy(cause->props + w.prop_of(cause, "DamageType")->offset, &barge, sizeof barge);
        auto* engine = w.game_engine();
        auto* subtitle = office(10863);
        w.set_bool(engine, "bSubtitlesEnabled", false);
        CHECK(k.activate_input(subtitle, 0));
        CHECK(!k.subtitle());
        w.set_bool(engine, "bSubtitlesEnabled", true);
        w.set_bool(engine, "bSubtitlesForcedOff", true);
        CHECK(k.activate_input(subtitle, 0));
        CHECK(!k.subtitle());
        w.set_bool(engine, "bSubtitlesForcedOff", false);
        const float priority = w.get_float(subtitle, "Priority");
        w.set_float(subtitle, "Priority", 0.f);
        CHECK(k.activate_input(subtitle, 0));
        CHECK(!k.subtitle());
        w.set_float(subtitle, "Priority", priority);
        const float duration = w.get_float(subtitle, "Duration");
        w.set_float(subtitle, "Duration", 0.f);
        CHECK(k.activate_input(subtitle, 0));
        CHECK(!k.subtitle());
        w.set_float(subtitle, "Duration", duration);
        CHECK(k.activate_input(subtitle, 0));
        CHECK(k.subtitle());
        if (k.subtitle()) {
            CHECK(k.subtitle()->text.find("ELEVATOR") != std::string::npos);
            CHECK_NEAR(k.subtitle()->duration, 5.f, .001f);
        }
        w.set_float(subtitle, "Duration", .05f);
        CHECK(k.activate_input(subtitle, 0));
        CHECK(k.activate_input(cause, 0));
        CHECK(impulse(office(11165), 0));
        for (int i = 0; i < 5; ++i) k.tick(1.f / 30);
        CHECK(!k.subtitle()); // A replacement must not leave the old five-second cue queued.
        for (int id : {9977, 10697, 10913, 10420, 10171, 10305})
            CHECK(read_int_prop(w, office(id), "ActivateCount") > 0);
        auto* particles = w.get_object(office(47), "ParticleSystem");
        bool found = false;
        for (auto* actor : w.actors()) {
            if (!apt::is_a(actor, "EmitterSpawnable")) continue;
            auto* component = w.get_object(actor, "ParticleSystemComponent");
            found |= particles && w.get_object(component, "Template") == particles;
        }
        CHECK(found);
        CHECK_EQ(read_int_prop(w, office(9977), "SpawnedCount"), 1);
        CHECK_EQ(read_int_prop(w, office(11164), "TriggerCount"), 1);
        CHECK_EQ(w.get_byte(office(4522), "CollisionType"), 2);
        // Both retail InterpActors have bNoDelete. Actor.OnDestroy #841
        // calls ShutDown, leaving the level actors hidden and nonblocking.
        for (int id : {4521, 4522}) {
            CHECK(w.get_bool(office(id), "bNoDelete"));
            CHECK(w.get_bool(office(id), "bHidden"));
            CHECK(!w.get_bool(office(id), "bCollideActors"));
        }
    });
}

// The pursuit helicopter of the cooked level sees the player, then flies from air node to air node.
TEST(me_sp01_kismet_ai_flight_helicopter_flies_its_air_route) {
    flight_world(4, [](sp01::Session& session, const GameStartup& game) {
        auto& w = session.scene.world;
        CHECK(w.kismet()->send_remote(names().make("Heli_Spawn"), game.pawn));
        PadSample pad;
        pad.dt = 1.f / 30;
        Object* heli = nullptr;
        for (int i = 0; i < 150 && !heli; ++i) {
            CHECK(session.tick(pad));
            heli = w.get_object(flight_export(w, "Escape_R1_Spt", 11363), "ObjValue");
        }
        auto* pilot = w.get_object(heli, "Controller");
        CHECK(w.is_live(heli) && w.is_live(pilot));
        if (!w.is_live(heli) || !w.is_live(pilot)) return;
        const auto gap = [](Vec3 a, Vec3 b) { return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z); };
        const Vec3 start = w.get_vec(heli, "Location");

        // Without an enemy the PC aircraft stands still in the air.
        w.set_object(pilot, "Enemy", nullptr);
        w.set_object(pilot, "Player", nullptr);
        const Vec3 waits = w.get_vec(heli, "Location");
        for (int i = 0; i < 10; ++i) CHECK(session.tick(pad));
        CHECK(gap(w.get_vec(heli, "Location"), waits) == 0.f);

        // From the roof of the Chase checkpoint a wall hides the aircraft. A look from the open air
        // gives it an enemy, and it keeps that one behind the wall.
        const Vec3 roof{922.64f, 1560.96f, 12509.15f}, open{waits.x, waits.y + 1500.f, waits.z};
        w.set_object(pilot, "Player", game.pawn);
        w.set_bool(w.get_object(game.pawn, "Controller"), "bGodMode", true);
        std::set<Object*> goals;
        float top = 0.f, step = 0.f, lean = 0.f, off_seat = 0.f;
        int still = 0;
        Vec3 last = w.get_vec(heli, "Location");
        // The crew sits in the doors: a fixed place and yaw in the frame of the aircraft.
        std::vector<std::pair<Object*, Vec3>> crew;
        std::vector<int> yaws;
        for (int i = 0; i < 2; ++i) {
            auto* gunner = apt::property(heli, "Seats").element(i).field("StoragePawn").object();
            CHECK(w.is_live(gunner) && w.get_object(gunner, "Base") == heli);
            if (!w.is_live(gunner)) return;
            crew.push_back({gunner, w.get_vec(gunner, "RelativeLocation")});
            yaws.push_back(w.get_rot(gunner, "RelativeRotation").yaw);
        }
        CHECK(std::abs(std::abs(int16_t(yaws[0] - yaws[1])) - 0x8000) < 0x2000);
        for (int i = 0; i < 900; ++i) {
            w.set_vec(game.pawn, "Location", i >= 10 && i < 15 ? open : roof);
            CHECK(session.tick(pad));
            CHECK((w.get_object(pilot, "Enemy") == game.pawn) == (i >= 10));
            const Vec3 at = w.get_vec(heli, "Location");
            still += at.x == last.x && at.y == last.y && at.z == last.z;
            step = std::max(step, gap(at, last));
            top = std::max(top, gap(w.get_vec(heli, "Velocity"), {}));
            last = at;
            const Rot3 pose = w.get_rot(heli, "Rotation");
            lean = std::max(lean, float(std::abs(int16_t(pose.roll)) + std::abs(int16_t(pose.pitch))));
            for (size_t k = 0; k < crew.size(); ++k) {
                const auto turn = quat_from_rot(pose);
                const Vec3 arm = quat_rotate(turn, crew[k].second);
                off_seat = std::max(off_seat, gap(w.get_vec(crew[k].first, "Location"),
                                                  {at.x + arm.x, at.y + arm.y, at.z + arm.z}));
                const Vec3 looks = quat_rotate(quat_from_rot(w.get_rot(crew[k].first, "Rotation")), {1, 0, 0});
                const Vec3 door = quat_rotate(turn, quat_rotate(quat_from_rot({0, yaws[k], 0}), {1, 0, 0}));
                CHECK(gap(looks, door) < .01f);
            }
            if (auto* goal = w.get_object(pilot, "BestAttackNode"))
                if (gap(at, w.get_vec(goal, "Location")) < 1000.f) goals.insert(goal);
        }
        CHECK(!goals.empty());
        CHECK(gap(last, start) > 3000.f);
        CHECK(still <= 11);
        CHECK(top > 400.f && top <= 2050.f);
        CHECK(step < 2050.f / 30 + 1.f);
        CHECK(lean > 1000.f);
        CHECK(off_seat < .5f);
        CHECK(!w.native_gaps().count("TdVehicle_Helicopter.moveToward"));
    });
}

// The PC recordings of this chapter: every bot of a level is gone on the tick before that level is.
TEST(me_sp01_kismet_ai_flight_level_takes_its_helicopter_and_bots) {
    flight_world(4, [](sp01::Session& session, const GameStartup& game) {
        auto& w = session.scene.world;
        const char* level = "Escape_R1_Spt";
        CHECK(w.kismet()->send_remote(names().make("Heli_Spawn"), game.pawn));
        PadSample pad;
        pad.dt = 1.f / 30;
        Object* heli = nullptr;
        for (int i = 0; i < 150 && !heli; ++i) {
            CHECK(session.tick(pad));
            heli = w.get_object(flight_export(w, level, 11363), "ObjValue");
        }
        const auto alive = [&](const char* type) {
            auto* cls = w.linker().find_class(type);
            size_t at = 0;
            int count = 0;
            while (auto* actor = cls ? w.next_actor_of_class(cls, &at) : nullptr) count += w.is_live(actor);
            return count;
        };
        CHECK(w.is_live(heli));
        CHECK_EQ(alive("TdGame.TdVehicle_Helicopter"), 1);
        CHECK_EQ(alive("TdSpContent.TdBotPawn_SupportHelicopterGunner"), 2);
        const int brains = alive("TdGame.TdAIController"), teams = alive("TdGame.AITeam");
        std::printf("    %d controllers, %d teams\n", brains, teams);
        CHECK(brains >= 2 && teams >= 1);

        auto& stream = *session.streaming;
        CHECK(stream.release_request(level));
        for (int i = 0; i < 300 && stream.level_loaded(level); ++i) CHECK(session.tick(pad));
        CHECK(!stream.level_loaded(level));
        CHECK_EQ(alive("TdGame.TdVehicle_Helicopter"), 0);
        CHECK_EQ(alive("TdGame.TdBotPawn"), 0);
        CHECK_EQ(alive("TdGame.TdAIController"), 0);
        CHECK_EQ(alive("TdGame.AITeam"), 0);
        CHECK(w.is_live(game.pawn));
        for (int i = 0; i < 30; ++i) CHECK(session.tick(pad));
    });
}

TEST(me_sp01_kismet_ai_flight_chase) {
    flight_world(4, [](sp01::Session& session, const GameStartup& game) {
        auto& w = session.scene.world;
        auto& k = *w.kismet();
        auto r1 = [&](int id) { return flight_export(w, "Escape_R1_Spt", id); };
        auto bridge = [&](int id) { return flight_export(w, "Escape_Off-R1_Spt", id); };
        CHECK(k.send_remote(names().make("Heli_Spawn"), game.pawn));
        CHECK(k.send_remote(names().make("Fake_Pursuit_Sounds"), game.pawn));
        for (int i = 0; i < 100 + 2 * kSetup; ++i) k.tick(1.f / 30);
        CHECK_EQ(read_int_prop(w, bridge(5384), "ActivateCount"), 1);
        CHECK_EQ(read_int_prop(w, r1(10569), "SpawnedCount"), 2);
        CHECK_EQ(read_int_prop(w, r1(10613), "SpawnedCount"), 1);
        CHECK_EQ(read_int_prop(w, r1(10528), "ActivateCount"), 1);
        auto* heli = w.get_object(r1(11363), "ObjValue");
        CHECK(w.is_live(heli));
        CHECK_EQ(read_int_prop(w, heli, "NumberOfGunners"), 2);
        CHECK(apt::property(r1(10613), "SpawnedChoppers").element(0).object() == heli);
        for (int i = 0; i < 2; ++i)
            CHECK(apt::property(heli, "Seats").element(i).field("StoragePawn").object() ==
                  w.get_object(r1(i ? 11364 : 11374), "ObjValue"));
        auto* ctrl = w.get_object(heli, "Controller");
        CHECK(w.is_live(ctrl));
        CHECK(k.activate_input(r1(10529), 0));
        CHECK(w.get_object(ctrl, "TargetActor") == game.pawn);
        CHECK(k.activate_input(r1(10616), 0));
        CHECK(!impulse(r1(10616), 0));
        w.set_bool(r1(10616), "bPhysXNotGate", true);
        CHECK(k.activate_input(r1(10616), 0));
        CHECK(impulse(r1(10616), 0));
        auto* inc = flight_export(w, "Edge_SB01_Mus", 56);
        CHECK(k.activate_input(inc, 0));
        CHECK_NEAR(w.get_float(inc, "ValueA"), .3f + 1.f - .1f, 1.e-6f);
        CHECK(impulse(inc, 1) && impulse(inc, 4));
        CHECK(!impulse(inc, 0) && !impulse(inc, 2) && !impulse(inc, 3));
        float a = .3f + 1.f - .1f;
        for (int pass = 0; pass < 3; ++pass) {
            for (int id : {97, 99})
                CHECK_EQ(w.get_float(flight_export(w, "Edge_SB01_Mus", id), "FloatValue"), a);
            CHECK_EQ(w.get_float(flight_export(w, "Edge_SB01_Mus", 98), "FloatValue"), .3f);
            CHECK(k.activate_input(inc, 0));
            a = a + a - .1f;
            CHECK_EQ(w.get_float(inc, "ValueA"), a);
        }
        auto* sequence = w.get_object(inc, "ParentSequence");
        auto* named = w.new_subobject(w.linker().find_class("Engine.SeqVar_Named"), sequence);
        w.set_object(named, "ParentSequence", sequence);
        auto links = apt::property(inc, "VariableLinks").element(0).field("LinkedVariables").array();
        if (links.num != 2) throw std::runtime_error("expected two linked A variables");
        auto& link = *static_cast<Object**>(links.data);
        auto* direct = link;
        auto previous = w.get_name(direct, "VarName");
        const Name counter = names().make("FlightCounter");
        w.set_name(direct, "VarName", counter);
        w.set_name(named, "FindVarName", counter);
        link = named;
        CHECK(k.activate_input(inc, 0));
        CHECK_EQ(w.get_float(direct, "FloatValue"), a + a - .1f);
        link = direct;
        w.set_name(direct, "VarName", previous);

        auto* mesh = flight_export(w, "Escape_R1_LW", 1262);
        auto* actor = flight_export(w, "Escape_R1_LW", 261);
        CHECK(k.activate_input(mesh, 0));
        CHECK(w.get_object(mesh, "NewStaticMesh"));
        CHECK(w.get_object(actor, "ReplicatedMesh") == w.get_object(mesh, "NewStaticMesh"));
        auto* abort = flight_action(w, "Engine.SeqAct_AIAbortMoveToActor", sequence, heli);
        k.set_trace(true);
        CHECK(k.activate_input(abort, 0));
        k.set_trace(false);
        bool receiver = false;
        for (const auto& line : k.trace_lines())
            receiver |= line.second.find("handler OnAIAbortMoveToActor " + ctrl->path()) != std::string::npos;
        CHECK(receiver);
        for (int id : {5345, 5346}) {
            CHECK(k.activate_input(bridge(id), 0));
            for (int i = 0; i < 6 + 4 * kSetup; ++i) k.tick(1.f / 30);
            CHECK_EQ(read_int_prop(w, bridge(id), "SpawnedCount"), id == 5345 ? 4 : 3);
        }
        CHECK(k.activate_input(bridge(5278), 0));
        auto* shooter = w.get_object(bridge(5521), "ObjValue");
        w.set_object(bridge(5572), "ObjValue", shooter);
        CHECK(k.activate_input(bridge(5258), 0));
        CHECK(w.get_bool(shooter, "bWantsToFire"));
        CHECK(k.activate_input(bridge(5258), 1));
        CHECK(!w.get_bool(shooter, "bWantsToFire"));
        CHECK(k.activate_input(r1(10710), 0));
        auto* fire = r1(10579);
        CHECK(k.activate_input(fire, 0));
        k.tick(1.f / 30);
        auto* dummy = w.get_object(fire, "DummyPawn");
        CHECK(w.get_bool(dummy, "bHidden"));
        CHECK(w.get_object(dummy, "FireAction") == fire);
        CHECK_EQ(read_int_prop(w, fire, "ShotsFired"), 1);
        CHECK(w.get_object(r1(11238), "ObjValue"));
        auto* pool = w.get_object(w.world_info(), "MyEmitterPool");
        auto effects = apt::property(pool, "ActiveComponents");
        bool pooled = false;
        for (int i = 0; i < effects.array().num; ++i)
            pooled |= w.get_object(effects.element(i).object(), "Template") == r1(9748);
        CHECK(pooled);
        CHECK(w.get_bool(bridge(5278), "bActive"));
        CHECK(!impulse(bridge(5278), 0));
        auto* thrower = w.get_object(w.get_object(bridge(5524), "ObjValue"), "myController");
        CHECK(flight_bool(w, thrower, "IsThrowingKismetTriggeredGrenade"));
        CHECK(w.event_parms(thrower, "GotoState", [&](Function* fn, uint8_t* p) {
            const Name next = names().make("WhatToDo");
            auto* state = fn->find_prop(names().make("NewState"));
            CHECK(state);
            if (state) std::memcpy(p + state->offset, &next, sizeof next);
        }, {}, true));
        CHECK(w.get_bool(fire, "bActive"));
        CHECK(w.is_live(w.get_object(fire, "DummyPawn")));
        CHECK(w.event(dummy, "WeaponFired"));
        CHECK(!impulse(fire, 1));
        CHECK(w.event(dummy, "WeaponFired"));
        CHECK(impulse(fire, 1));
        CHECK_NEAR(w.get_float(dummy, "LifeSpan"), 1.f, .001f);
        SentOutputs sent(k);
        k.tick(1.f / 30);
        CHECK(!w.get_bool(fire, "bActive"));
        CHECK_EQ(read_int_prop(w, fire, "ShotsFired"), 3);
        CHECK(!w.get_bool(bridge(5278), "bActive"));
        CHECK(sent.has(bridge(5278), 0));

        CHECK(k.activate_input(fire, 0));
        CHECK(w.get_bool(fire, "bActive"));
        CHECK(k.activate_input(fire, 1));
        CHECK(impulse(fire, 2));
        CHECK_NEAR(w.get_float(w.get_object(fire, "DummyPawn"), "LifeSpan"), 1.f, .001f);
        k.tick(1.f / 30);
        CHECK(!w.get_bool(fire, "bActive"));

        auto* grenade = bridge(5278);
        auto* bot = w.get_object(bridge(5524), "ObjValue");
        w.set_object(bridge(5524), "ObjValue", nullptr);
        CHECK(k.activate_input(grenade, 0));
        CHECK_EQ(apt::property(grenade, "Targets").array().num, 0);
        CHECK(w.get_object(grenade, "GrenadeTargetArea") == bridge(5924));
        sent.next();
        k.tick(1.f / 30);
        CHECK(!w.get_bool(grenade, "bActive"));
        CHECK(sent.has(grenade, 0) && !sent.has(grenade, 1));
        w.set_object(bridge(5524), "ObjValue", bot);
        CHECK(k.activate_input(grenade, 0));
        flight_int(bot, "Health", 0);
        sent.next();
        k.tick(1.f / 30);
        CHECK(!w.get_bool(grenade, "bActive"));
        CHECK(!sent.has(grenade, 0) && sent.has(grenade, 1));

        const auto saved = k.checkpoint_capture();
        for (bool restore : {true, false}) {
            CHECK(k.activate_input(fire, 0));
            auto* active = w.get_object(fire, "DummyPawn");
            if (restore) {
                CHECK(w.destroy(active));
                CHECK(k.activate_input(fire, 0));
                auto* replacement = w.get_object(fire, "DummyPawn");
                CHECK(replacement != active && w.get_bool(replacement, "bHidden"));
                active = replacement;
            }
            auto* inv = w.get_object(active, "InvManager");
            auto* weapon = w.get_object(active, "Weapon");
            CHECK(w.is_live(active) && w.is_live(inv) && w.is_live(weapon));
            w.set_object(r1(11281), "ObjValue", game.pawn);
            CHECK(k.activate_input(fire, 0));
            CHECK(w.get_object(fire, "Target") == game.pawn);
            CHECK(w.get_bool(w.get_object(fire, "DummyPawn"), "bHidden"));
            if (restore) k.checkpoint_restore(saved, [&](const std::string& path) { return w.linker().find(path); });
            else k.remove_level({fire});
            CHECK(!w.get_object(fire, "DummyPawn"));
            CHECK(!w.is_live(active) && !w.is_live(inv) && !w.is_live(weapon));
        }
    });
}

namespace {

void patrol_path_case(const std::function<void(World&, Object*, Object*, Object*)>& run) {
    if (!std::getenv("ME_SP01_DATA") && !std::getenv("ME_SP01_STAGE")) {
        amrtest::skip("requires SP01 patrol data");
        return;
    }
    patrol_case([&](World& w, sp01::Session& s, Object* player) {
        CHECK(w.kismet()->activate_input(pt2(w, 8169), 0));
        patrol_ticks(s, 7 + kSetup);
        auto* pawn = w.get_object(pt2(w, 8521), "ObjValue");
        auto* bot = w.get_object(pawn, "Controller");
        if (!pawn || !bot || !player) throw std::runtime_error("missing patrol actors");
        run(w, pawn, bot, player);
    });
}

}  // namespace

TEST(me_sp01_bot_path_inputs_refresh_between_searches) {
    patrol_path_case([](World& w, Object*, Object* bot, Object* player) {
        auto* field = w.prop_of(bot,"OldPath");
        if (!field || field->pk != PropKind::Array || !prop_inner(field) ||
            prop_element_stride(prop_inner(field)) != sizeof(Object*))
            throw std::runtime_error("missing bot path");
        auto& old = *reinterpret_cast<ScriptArray*>(bot->props + field->offset);
        array_resize(old,1,sizeof(Object*));
        auto* spec = pt2(w,7953);
        CHECK(apt::is_a(spec,"ProscribedReachSpec"));
        std::memcpy(old.data,&spec,sizeof spec);
        w.set_float(bot,"EnemyDistance",950.f);
        w.set_float(bot,"EnemyDistance2d",799.f);
        w.set_float(bot,"PopulatedPathsCost",.25f);
        w.set_bool(bot,"bAvoidPopulatedPaths",true);
        w.set_object(bot,"Enemy",player);
        const auto prior = apt::property(bot,"OldPath");
        const path::TravelInputs a(w, bot, prior);
        array_resize(old,0,sizeof(Object*));
        w.set_float(bot,"EnemyDistance",800.f);
        w.set_float(bot,"EnemyDistance2d",800.f);
        w.set_float(bot,"PopulatedPathsCost",.5f);
        const path::TravelInputs b(w, bot, prior);
        CHECK(a.contains(spec) && !b.contains(spec));
        CHECK_EQ(a.distance,950.f);
        CHECK_EQ(a.threshold,1000.f);
        CHECK_EQ(b.threshold,1200.f);
        CHECK_EQ(a.populated,.25f);
        CHECK_EQ(b.populated,.5f);
        w.set_object(bot,"Enemy",nullptr);
        CHECK(!path::TravelInputs(w, bot, prior).avoid);
    });
}

TEST(me_sp01_bot_walk_refreshes_actor_blockers) {
    patrol_path_case([](World& w, Object* pawn, Object* bot, Object* player) {
        auto* start = w.linker().find("Edge_Pt2_Spt.TheWorld.PersistentLevel.PathNode_232");
        if (!start) throw std::runtime_error("missing patrol walk start");

        // The walk traces with 0x1020de: Others without Pawns. A plain actor
        // stops it, a pawn only when it is stationary (PC 0x00f2e070).
        const auto from = w.get_vec(start, "Location");
        const Vec3 goal{from.x + 200.f, from.y, from.z};
        w.set_vec(pawn, "Velocity", {});
        w.set_vec(pawn, "Location", from);
        const auto home = w.get_vec(player, "Location");
        const Vec3 on_the_way{from.x + 100.f, from.y, from.z};
        std::string why;
        auto* crate = w.spawn(w.linker().find_class("TdGame.TdPickup"), nullptr, {}, home, {}, nullptr, &why);
        if (!crate) throw std::runtime_error("no plain blocker: " + why);
        for (auto* actor : {player, crate}) {
            w.set_bool(actor, "bCollideActors", true);
            w.set_bool(actor, "bBlockActors", true);
            auto* component = w.get_object(actor, "CollisionComponent");
            w.set_bool(component, "CollideActors", true);
            w.set_bool(component, "BlockActors", true);
            w.set_bool(component, "BlockNonZeroExtent", true);
        }
        CHECK(!w.get_bool(player, "bStationary"));

        CHECK(me_bot_point_reachable(w, bot, goal));
        w.set_vec(crate, "Location", on_the_way);
        CHECK(!me_bot_point_reachable(w, bot, goal));
        w.set_vec(crate, "Location", home);
        CHECK(me_bot_point_reachable(w, bot, goal));

        w.set_vec(player, "Location", on_the_way);
        CHECK(me_bot_point_reachable(w, bot, goal));
        w.set_bool(player, "bStationary", true);
        CHECK(!me_bot_point_reachable(w, bot, goal));
        w.set_vec(player, "Location", home);
        CHECK(me_bot_point_reachable(w, bot, goal));
    });
}

// A second question about the same walk takes the sweeps of the first, until something that stops a sweep changes.
TEST(me_sp01_bot_walk_asked_twice) {
    patrol_path_case([](World& w, Object* pawn, Object* bot, Object* player) {
        auto* start = w.linker().find("Edge_Pt2_Spt.TheWorld.PersistentLevel.PathNode_232");
        if (!start) throw std::runtime_error("missing patrol walk start");
        const auto from = w.get_vec(start, "Location");
        const Vec3 goal{from.x + 200.f, from.y, from.z}, middle{from.x + 100.f, from.y, from.z};
        w.set_vec(pawn, "Velocity", {});
        w.set_vec(pawn, "Location", from);
        w.set_bool(bot, "bAdjusting", true);
        const auto home = w.get_vec(player, "Location");
        std::string why;
        auto* crate = w.spawn(w.linker().find_class("TdGame.TdPickup"), nullptr, {}, home, {}, nullptr, &why);
        if (!crate) throw std::runtime_error("no plain blocker: " + why);
        auto* component = w.get_object(crate, "CollisionComponent");
        for (const char* flag : {"bCollideActors", "bBlockActors"}) w.set_bool(crate, flag, true);
        for (const char* flag : {"CollideActors", "BlockActors", "BlockNonZeroExtent"}) w.set_bool(component, flag, true);
        SweepHit floor;
        CHECK(me_trace::movement_hit(w, pawn, from, {from.x, from.y, from.z - 200.f}, {}, 0x2086, floor) && floor.component);
        Object* door = nullptr;
        for (auto* a : w.actors())
            if (!door && a && a->is_a(w.linker().find_class("Engine.InterpActor")) && w.get_bool(a, "bCollideActors") &&
                w.get_bool(a, "bBlockActors")) door = a;
        if (!door || !floor.component) throw std::runtime_error("no door or no floor");

        const MoverMarkScope tick;
        // The answer is always the one of a program that keeps nothing.
        const auto kept = [&] {
            walk_twice_slow = true;
            const bool want = me_bot_point_reachable(w, bot, goal);
            walk_twice_slow = false;
            const auto before = walk_sweeps_kept;
            CHECK_EQ(me_bot_point_reachable(w, bot, goal), want);
            return walk_sweeps_kept - before;
        };
        CHECK_EQ(kept(), 0u);
        const auto all = kept();
        CHECK(all > 3);
        CHECK_EQ(kept(), all);

        w.set_vec(crate, "Location", middle);  // no report: it is no mover
        CHECK_EQ(kept(), 0u);
        CHECK(kept() > 0);
        w.set_vec(crate, "Location", home);
        CHECK_EQ(kept(), 0u);
        CHECK_EQ(kept(), all);

        const auto shut = w.get_vec(door, "Location");
        w.set_vec(door, "Location", middle);
        CHECK_EQ(kept(), 0u);
        w.set_vec(door, "Location", shut);
        CHECK_EQ(kept(), 0u);
        CHECK_EQ(kept(), all);

        // Some volumes let him pass while he falls.
        const auto state = w.get_byte(pawn, "MovementState");
        w.set_byte(pawn, "MovementState", 77);
        CHECK_EQ(kept(), 0u);
        w.set_byte(pawn, "MovementState", state);
        CHECK_EQ(kept(), 0u);
        CHECK_EQ(kept(), all);

        // A native that is not a still one ran. Here it switches off a mesh that he does not meet, then his floor.
        Object* far_off = nullptr;
        for (auto* a : w.actors())
            if (!far_off && a && a->is_a(w.linker().find_class("Engine.StaticMeshActor")) &&
                w.get_object(a, "CollisionComponent") != floor.component) far_off = w.get_object(a, "CollisionComponent");
        CHECK(far_off && w.event(far_off, "SetActorCollision"));
        CHECK_EQ(kept(), 0u);
        CHECK_EQ(kept(), all);
        CHECK(w.event(floor.component, "SetActorCollision"));
        CHECK_EQ(kept(), 0u);
    });
}

TEST(me_sp01_bot_rejects_proscribed_reach_spec) {
    patrol_path_case([](World& w, Object* pawn, Object* bot, Object*) {
        auto* start = pt2(w, 7800);
        auto* goal = pt2(w, 7652);
        auto* spec = pt2(w, 7953);
        CHECK(apt::is_a(spec, "ProscribedReachSpec"));
        CHECK(apt::property(spec, "End").field("Nav").object() == goal);

        const auto links = apt::property(start, "PathList");
        bool linked = false;
        for (int i = 0; i < links.array().num; ++i)
            if (links.element(i).object() == spec) linked = true;
        CHECK(linked);

        // These nodes have different network IDs. Admit the search and
        // satisfy the movement checks so only the spec class bars the link.
        auto set_int = [&](Object* o, const char* name, int32_t value) {
            auto* p = w.prop_of(o, name);
            if (!p || p->pk != PropKind::Int) throw std::runtime_error(name);
            std::memcpy(o->props + p->offset, &value, sizeof value);
        };
        set_int(bot, "PathNetworkMask", 0);
        set_int(spec, "CollisionRadius", 300);
        set_int(spec, "CollisionHeight", 300);
        set_int(spec, "MaxLandingVelocity", 0);
        set_int(spec, "reachFlags", 1);
        set_int(spec, "Distance", 10);
        w.set_bool(pawn, "bCanWalk", true);
        w.set_vec(pawn, "Velocity", {});
        w.set_vec(pawn, "Location", w.get_vec(start, "Location"));
        me_set_bot_anchor(w, pawn, start);
        w.set_object(bot, "MoveGoal", goal);
        w.set_object(bot, "PathLimits", nullptr);
        CHECK(!bot_query<Object*>(w, bot, "FindPathToward", goal));
        CHECK_EQ(apt::property(bot, "RouteCache").array().num, 0);
    });
}

// A mantle over a cover needs bCanMantle (0x00f9fe60). No guard has it, so the link is as good as closed, even to the goal.
TEST(me_sp01_bot_takes_no_mantle_link) {
    patrol_case([](World& w, sp01::Session& s, Object*) {
        CHECK(w.kismet()->activate_input(pt2(w, 8169), 0));
        patrol_ticks(s, 7 + kSetup);
        auto* pawn = w.get_object(pt2(w, 8521), "ObjValue");
        auto* bot = w.get_object(pawn, "Controller");
        auto* mantle = w.linker().find_class("Engine.MantleReachSpec");
        if (!pawn || !bot || !mantle) throw std::runtime_error("missing patrol bot");
        w.set_vec(pawn, "Velocity", {});
        w.set_object(bot, "PathLimits", nullptr);
        int tried = 0, taken = 0;
        for (auto* from = w.get_object(w.world_info(), "NavigationPointList"); from && tried < 20;
             from = w.get_object(from, "nextNavigationPoint")) {
            const auto links = apt::property(from, "PathList");
            for (int i = 0; i < links.array().num && tried < 20; ++i) {
                auto* spec = links.element(i).object();
                auto* to = spec ? apt::property(spec, "End").field("Nav").object() : nullptr;
                if (!to || to == from) continue;
                w.set_vec(pawn, "Location", w.get_vec(from, "Location"));
                me_set_bot_anchor(w, pawn, from);
                w.set_object(bot, "MoveGoal", to);
                const auto direct = [&] {
                    bot_query<Object*>(w, bot, "FindPathToward", to);
                    const auto route = apt::property(bot, "RouteCache");
                    return route.array().num == 1 && route.element(0).object() == to;
                };
                if (!direct()) continue;
                ++tried;
                auto* kind = spec->cls;
                spec->cls = mantle;
                taken += direct();
                spec->cls = kind;
                CHECK(direct());
            }
        }
        std::printf("    links %d taken as a mantle %d\n", tried, taken);
        CHECK(tried > 0);
        CHECK_EQ(taken, 0);
    });
}

// 0x011ec350: a support gunner takes the nearest post that is free, on his network and inside his limits.
TEST(me_sp01_support_gunner_finds_his_post) {
    patrol_path_case([](World& w, Object* pawn, Object* bot, Object*) {
        auto* anchor = pt2(w, 7800);
        auto* kind = w.linker().find_class("TdGame.TdSuppressionSpot");
        CHECK(anchor && kind);
        if (!anchor || !kind) return;
        const auto put = [](World& world, Object* o, const char* name, int32_t v) {
            auto* p = world.prop_of(o, name);
            if (!p || p->pk != PropKind::Int) throw std::runtime_error(name);
            std::memcpy(o->props + p->offset, &v, sizeof v);
        };
        put(w, bot, "PathNetworkMask", -1);
        put(w, anchor, "NetworkID", 7);
        const Vec3 at = w.get_vec(anchor, "Location");
        w.set_vec(pawn, "Location", at);
        me_set_bot_anchor(w, pawn, anchor);
        w.set_object(bot, "PathLimits", nullptr);
        const auto find = [&] {
            Object* found = nullptr;
            CHECK(w.event_parms(bot, "FindSuppressionSpot", {}, [&](Function* fn, const uint8_t* args) {
                std::memcpy(&found, args + fn->return_prop->offset, sizeof found);
            }, true));
            return found;
        };
        CHECK(!find());
        std::vector<Object*> posts;
        const auto post = [&](float away, int32_t network) {
            auto* o = w.new_subobject(kind, anchor->outer);
            w.set_vec(o, "Location", {at.x + away, at.y, at.z});
            put(w, o, "NetworkID", network);
            w.set_object(o, "nextNavigationPoint", w.get_object(w.world_info(), "NavigationPointList"));
            w.set_object(w.world_info(), "NavigationPointList", o);
            posts.push_back(o);
        };
        post(900.f, 7);
        post(300.f, 7);
        post(50.f, 8);
        CHECK(find() == posts[1]);
        w.set_bool(posts[1], "Occupied", true);
        CHECK(find() == posts[0]);
        w.set_bool(posts[0], "Occupied", true);
        CHECK(!find());
        w.set_bool(posts[1], "Occupied", false);
        CHECK(find() == posts[1]);
        w.set_object(w.world_info(), "NavigationPointList", w.get_object(posts[0], "nextNavigationPoint"));
    });
}

TEST(me_sp01_bot_randomized_routes_and_moving_doors) {
    patrol_case([](World& w, sp01::Session& s, Object*) {
        CHECK(w.kismet()->activate_input(pt2(w, 8169), 0));
        patrol_ticks(s, 7 + kSetup);
        auto* pawn = w.get_object(pt2(w, 8521), "ObjValue");
        auto* bot = w.get_object(pawn, "Controller");
        if (!pawn || !bot) throw std::runtime_error("missing patrol bot");
        std::vector<Object*> nodes, movers;
        std::unordered_map<Class*, int> kinds;
        for (auto* p = w.get_object(w.world_info(), "NavigationPointList"); p;
             p = w.get_object(p, "nextNavigationPoint")) {
            nodes.push_back(p);
            ++kinds[p->cls];
        }
        auto* interp = w.linker().find_class("Engine.InterpActor");
        for (auto* a : w.actors())
            if (a && a->is_a(interp)) movers.push_back(a);
        std::printf("    nodes %zu movers %zu:", nodes.size(), movers.size());
        for (auto& k : kinds)
            std::printf(" %s=%d", k.first->path().c_str(), k.second);
        std::printf("\n");
        CHECK(!nodes.empty() && !movers.empty());
        if (nodes.empty() || movers.empty()) return;
        std::mt19937 rng(3);
        auto pick = [&](int n) { return int(rng() % uint32_t(n)); };
        w.set_vec(pawn, "Velocity", {});
        size_t found = 0, reach = 0, near = 0, changed = 0;
        // Another bot on some nodes, links of an earlier route and a pawn
        // that runs: the parts of a link's cost that its neighbours share.
        auto* peer = bot->cls->cdo;
        auto* player = w.get_object(bot, "Enemy");
        auto objects = [&](Object* o, const char* field, std::initializer_list<Object*> values) {
            auto* p = w.prop_of(o, field);
            if (!p || p->pk != PropKind::Array) throw std::runtime_error("missing bot array");
            auto& list = *reinterpret_cast<ScriptArray*>(o->props + p->offset);
            array_resize(list, int(values.size()), sizeof(Object*));
            std::copy(values.begin(), values.end(), static_cast<Object**>(list.data));
        };
        w.set_float(peer, "EnemyDistance2d", 500.f);
        w.set_float(bot, "PopulatedPathsCost", .5f);
        for (auto* n : nodes)
            if (pick(3) == 0) objects(n, "Users", {bot, peer});
        size_t crowded = 0;
        auto snap = [&] {
            std::vector<uint8_t> b;
            auto add = [&](Object* o) { b.insert(b.end(), o->props, o->props + o->props_size); };
            for (auto* n : nodes)
                add(n);
            add(bot);
            add(pawn);
            auto cache = apt::property(bot, "RouteCache");
            for (int i = 0; i < cache.array().num; ++i) {
                auto* o = cache.element(i).object();
                auto* c = reinterpret_cast<uint8_t*>(&o);
                b.insert(b.end(), c, c + sizeof o);
            }
            return b;
        };
        auto cache_prop = w.prop_of(bot, "RouteCache");
        for (int i = 0; i < 1500; ++i) {
            auto* start = nodes[size_t(pick(int(nodes.size())))];
            auto* goal = nodes[size_t(pick(int(nodes.size())))];
            if (pick(3)) { // a near goal gives more successful routes
                for (int t = 0; t < 40; ++t) {
                    auto* g = nodes[size_t(pick(int(nodes.size())))];
                    auto a = w.get_vec(g, "Location"), b = w.get_vec(start, "Location");
                    if (std::fabs(a.x - b.x) + std::fabs(a.y - b.y) < 2500.f) {
                        goal = g;
                        break;
                    }
                }
            }
            const auto from = w.get_vec(start, "Location");
            w.set_vec(pawn, "Location", from);
            me_set_bot_anchor(w, pawn, start);
            w.set_object(bot, "MoveGoal", goal);
            for (int n = pick(6); n-- > 0;) {
                auto* x = nodes[size_t(pick(int(nodes.size())))];
                for (const char* f : {"TransientCost", "FearCost", "ExtraCost"}) {
                    auto* p = w.prop_of(x, f);
                    int32_t v = pick(3000);
                    if (p && p->pk == PropKind::Int) std::memcpy(x->props + p->offset, &v, 4);
                }
                w.set_bool(x, "bTransientEndPoint", pick(6) == 0);
                w.set_bool(x, "bBlocked", pick(8) == 0);
            }
            w.set_bool(bot, "bUseSaferPaths", pick(2));
            const bool avoid = pick(2);
            crowded += avoid;
            w.set_bool(bot, "bAvoidPopulatedPaths", avoid);
            w.set_object(bot, "Enemy", avoid ? pawn : player);
            w.set_float(bot, "EnemyDistance", pick(2) ? 950.f : 400.f);
            w.set_vec(pawn, "Velocity", pick(2) ? Vec3{float(pick(800) - 400), float(pick(800) - 400), 0.f} : Vec3{});
            const auto links = apt::property(nodes[size_t(pick(int(nodes.size())))], "PathList");
            if (links.array().num) objects(bot, "OldPath", {links.element(pick(links.array().num)).object()});
            // A door stands in the way of some searches and not of the next.
            Object* gate = pick(2) ? movers[size_t(pick(int(movers.size())))] : nullptr;
            const auto gate_home = gate ? w.get_vec(gate, "Location") : Vec3{};
            if (gate) w.set_vec(gate, "Location", {from.x + float(pick(400) - 200), from.y + float(pick(400) - 200), from.z});
            // Preserve the live allocation when resetting the route array.
            std::vector<std::vector<uint8_t>> save;
            for (auto* n : nodes)
                save.emplace_back(n->props, n->props + n->props_size);
            const std::vector<uint8_t> bot_start(bot->props, bot->props + bot->props_size);
            const std::vector<uint8_t> pawn_start(pawn->props, pawn->props + pawn->props_size);
            const bool toward = start != goal && pick(2);
            auto call = [&] {
                return toward ? bot_query<Object*>(w, bot, "FindPathToward", goal)
                              : bot_query<Object*>(w, bot, "FindPathTo", w.get_vec(goal, "Location"));
            };
            me_path_slow = true;
            auto* a = call();
            auto sa = snap();
            for (size_t n = 0; n < nodes.size(); ++n)
                std::memcpy(nodes[n]->props, save[n].data(), save[n].size());
            auto& cache = *reinterpret_cast<ScriptArray*>(bot->props + cache_prop->offset);
            const auto storage = cache;
            std::memcpy(bot->props, bot_start.data(), bot_start.size());
            cache = storage; // The search clears this before reading it.
            std::memcpy(pawn->props, pawn_start.data(), pawn_start.size());
            me_path_slow = false;
            auto* b = call();
            auto sb = snap();
            // RouteCache's own header may hold another capacity or address.
            const size_t at = sa.size();
            size_t base = 0;
            for (auto* n : nodes)
                base += n->props_size;
            CHECK(a == b && sa.size() == sb.size());
            if (sa.size() == sb.size()) {
                std::memset(sa.data() + base + cache_prop->offset, 0, sizeof(ScriptArray));
                std::memset(sb.data() + base + cache_prop->offset, 0, sizeof(ScriptArray));
                const bool same = sa == sb;
                CHECK(same);
                if (!same)
                    for (size_t n = 0; n < at; ++n)
                        if (sa[n] != sb[n]) {
                            std::printf("    i %d byte %zu base %zu\n", i, n, base);
                            break;
                        }
            }
            if (gate) w.set_vec(gate, "Location", gate_home);
            w.set_vec(pawn, "Velocity", {});
            found += a != nullptr;
            // Walk probe, doors moved between the calls and put back.
            const auto g = w.get_vec(goal, "Location");
            Vec3 to{from.x + float(pick(1200) - 600), from.y + float(pick(1200) - 600), from.z};
            if (pick(3) == 0) to = g;
            Object* m = movers.empty() ? nullptr : movers[size_t(pick(int(movers.size())))];
            const auto home = m ? w.get_vec(m, "Location") : Vec3{};
            uint8_t before = 2;
            for (int pass = 0; pass < 3; ++pass) {
                if (m && pass == 1) {
                    w.set_vec(m, "Location", {(from.x + to.x) / 2, (from.y + to.y) / 2, from.z});
                    ++near;
                }
                if (m && pass == 2) w.set_vec(m, "Location", home);
                me_path_slow = true;
                const bool x = me_bot_point_reachable(w, bot, to);
                me_path_slow = false;
                const bool y = me_bot_point_reachable(w, bot, to);
                CHECK(x == y);
                reach += x;
                if (pass == 0)
                    before = x;
                else if (pass == 1)
                    changed += before != uint8_t(x);
            }
        }
        CHECK(found && changed);
        std::printf("    paths %zu/1500 crowded %zu reach %zu/4500 moved %zu flipped by a mover %zu\n", found, crowded, reach,
                    near, changed);
    });
}

// GOG 41238, Office_AfterCS at 60 Hz. The corridor touch fires at frame
// 859 and the linked factory runs at 860. Probe the actual cooked brush
// against the recorded cylinder without moving the pawn or firing the event.
TEST(me_flight_office_prepivot_trigger_overlaps_retail_touch) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    vita::Sp01VitaSession game;
    vita::Sp01VitaOptions opt;
    opt.chapter = "SP01b";
    opt.root = data;
    opt.stage = stage;
    opt.audio_checkpoint = "Office_AfterCS";
    std::string why;
    if (!game.boot(opt,why) || !game.start(why) || !game.resume_checkpoint(opt.audio_checkpoint,why))
        throw std::runtime_error(why);
    auto& w = game.story().scene.world;
    Object* event = nullptr;
    for (auto* e : w.kismet()->events())
        if (e && e->path() == "Escape_Off_Spt.TheWorld.PersistentLevel.Main_Sequence.AI_Spawners.SeqEvent_TdTouch_2")
            event = e;
    CHECK(event);
    if (!event) return;
    auto* volume = w.get_object(event,"Originator");
    CHECK(volume);
    if (!volume) return;
    const auto brush = actor_shape(w,volume);
    ActorShape player;
    player.kind = ActorShape::Kind::Cylinder;
    player.location = {8380.75684f,5583.77734f,12381.1504f};
    player.half_extent = {30,30,88};
    CHECK(shapes_overlap(brush,player));
    CHECK(volume_contains_point(w,volume,{8380,5500,12381}));
    CHECK(volume_line_time(w,volume,{8380,5700,12381},{8380,5400,12381}) < 1.f);
}

// The pull-up from the first pipes of the Canals runs without collision and leaves her 21 units deep in an air
// conditioner. She walks on along it. Held there, the chapter ends in its first minute.
TEST(me_campaign_route_and_movement_queries) {
    patrol_case([](World& w, sp01::Session&, Object* player) {
        auto* bot = w.new_subobject(w.linker().find_class("TdGame.TdAI_Pursuit"), player);
        auto* pawn = w.new_subobject(w.linker().find_class("TdGame.TdBotPawn"), bot);
        if (!bot || !pawn) throw std::runtime_error("missing pursuit types");
        w.set_object(bot, "myPawn", pawn);
        auto query = [&](const char* name) { return bot_query<int>(w, bot, name, 0); };
        CHECK_EQ(query("HasSpawned"), 0);
        w.set_object(bot, "MoveGoal", nullptr);
        CHECK_EQ(query("PointsLeftInPath"), 1);
        auto& cache = *reinterpret_cast<ScriptArray*>(bot->props + w.prop_of(bot, "RouteCache")->offset);
        array_resize(cache, 3, sizeof(Object*));
        CHECK_EQ(query("PointsLeftInPath"), 4);
        w.set_object(bot, "MoveGoal", player);
        CHECK_EQ(query("PointsLeftInPath"), 3);
        for (auto move : {1, 45, 2}) {
            w.set_byte(pawn, "MovementState", move);
            w.set_byte(pawn, "CurrentWalkingState", 0);
            CHECK_EQ(query("IsMoving"), int(move == 2));
            w.set_byte(pawn, "CurrentWalkingState", 1);
            CHECK_EQ(query("IsMoving"), 1);
        }
    });
}

TEST(me_campaign_pursuit_reach_from) {
    patrol_path_case([](World& w, Object* pawn, Object* bot, Object*) {
        const auto before = w.get_vec(pawn, "Location");
        const auto radius = w.get_float(w.get_object(pawn, "CylinderComponent"), "CollisionRadius");
        CHECK(radius > 2.f);
        const Vec3 from{100, 100, 100};
        const Vec3 to{300, 100, 100};
        struct Restore {
            CollisionWorld* prev = collision_world();
            ~Restore() { set_collision_world(prev); }
        } restore;
        auto test = [&](float offset) {
            GeometryCollisionWorld scene;
            scene.geometry.add_box({200, from.y + offset, 100}, {5, 1, 5});
            scene.geometry.finalize();
            set_collision_world(&scene);
            bool reachable = false;
            CHECK(w.event_parms(bot, "PointReachableFrom", [&](Function* fn, uint8_t* args) {
                std::memcpy(args + fn->find_prop(names().make("Start"))->offset, &from, sizeof from);
                std::memcpy(args + fn->find_prop(names().make("End"))->offset, &to, sizeof to);
            }, [&](Function* fn, const uint8_t* args) {
                reachable = bool_get(fn->return_prop, args + fn->return_prop->offset);
            }, true));
            set_collision_world(restore.prev);
            return reachable;
        };
        CHECK(test(0.f));
        CHECK(!test(radius));
        CHECK(!test(-radius));
        const auto after = w.get_vec(pawn, "Location");
        CHECK(before.x == after.x && before.y == after.y && before.z == after.z);
    });
}

TEST(me_campaign_bot_walk_and_landing) {
    patrol_path_case([](World& w, Object* pawn, Object* bot, Object*) {
        auto* landing = w.new_subobject(w.linker().find_class("TdGame.TdMove_BotLanding"), pawn);
        auto* first = pt2(w, 7717);
        auto* next = w.new_subobject(w.linker().find_class("TdGame.TdMoveNode"), bot);
        if (!landing || !next) throw std::runtime_error("missing bot landing fixtures");
        w.set_object(landing, "PawnOwner", pawn);
        w.set_vec(pawn, "Location", {});
        w.set_vec(pawn, "VelocityDir2D", {1, 0, 0});
        w.set_vec(bot, "Destination", {100, 0, 0});
        w.set_byte(pawn, "CurrentWalkingState", 0);
        auto& cache = *reinterpret_cast<ScriptArray*>(bot->props + w.prop_of(bot, "RouteCache")->offset);
        array_resize(cache, 2, sizeof(Object*));
        auto** nodes = static_cast<Object**>(cache.data);
        nodes[0] = first;
        nodes[1] = next;
        w.set_vec(first, "Location", {100, 0, 0});
        w.set_vec(next, "Location", {300, 0, 1000});
        w.set_bool(next, "bNeedsVelocityToTrigger", true);
        w.set_bool(next, "bForceWalkToStartNode", false);
        w.set_bool(next, "bIsSpecialMove", false);
        auto walk = [&](int offset) { return bot_query<int>(w, bot, "IsForcedToWalkToNextNode", offset); };
        auto stretch = [&] { return bot_query<float>(w, landing, "CalculateLandingStretch", 0); };
        CHECK(!walk(2));
        CHECK(walk(0));
        CHECK_NEAR(stretch(), 300.f, .01f);
        w.set_bool(next, "bIsSpecialMove", true);
        CHECK_NEAR(stretch(), 250.f, .01f);
        w.set_vec(next, "Location", {300, 0, 0});
        CHECK(!walk(0));
        w.set_bool(next, "bForceWalkToStartNode", true);
        CHECK(walk(0));
        w.set_vec(bot, "Destination", {500, 0, 0});
        CHECK(!walk(0));
        w.set_vec(pawn, "VelocityDir2D", {-1, 0, 0});
        CHECK_NEAR(stretch(), 1.f, .001f);
    });
}

// The PC keeps the adjacent building across a death during the chase. Starting the same checkpoint from
// Continue loads its smaller, authored level set. The checkpoint itself stands on solid ground in both.
TEST(me_convoy_death_keeps_the_building_that_continue_omits) {
    const auto *data = std::getenv("ME_CAMPAIGN_DATA_ROOT"), *stage = std::getenv("ME_STORY_STAGE"), *table = std::getenv("ME_STORY_TABLE");
    if (!data || !stage || !table || !std::filesystem::exists(std::filesystem::path(stage) / "sp08/E2/collision")) {
        amrtest::skip("needs campaign data, ME_STORY_TABLE and chapter 8 in ME_STORY_STAGE");
        return;
    }
    const std::filesystem::path root(stage);
    std::ifstream input(table);
    campaign::add_chapters(input);
    auto* spec = campaign::chapter_for_id("SP08");
    if (!spec) throw std::runtime_error("missing convoy chapter");
    sp01::Levels providers;
    for (size_t i = 0; i < spec->provider_count(); ++i) {
        const auto dir = root / "sp08" / spec->provider_dir(i);
        providers.push_back(std::filesystem::exists(dir / "collision") ? dir.string() : "");
    }
    for (const std::string from : {"kates_convoy", "LandingAfterChase", "Elevator_to_Conv"}) {
        const bool cold = from != "kates_convoy";
        const std::string expected = cold ? from : "LandingAfterChase";
        auto* cp = spec->checkpoint(from);
        if (!cp) throw std::runtime_error("missing checkpoint " + from);
        const auto& levels = spec->zones.at(cp->zone);
        MeRuntime rt;
        sp01::boot(rt, data, (root / "plain").string(), levels, "INT");
        sp01::Session game(rt);
        game.prepare(levels, root.string(), providers);
        auto& w = game.scene.world;
        std::string why = game.start().error;
        if (!why.empty() || !game.resume_checkpoint(from, why)) throw std::runtime_error(why);
        const auto pawn = [&] { return w.get_object(w.local_player()->controller(), "Pawn"); };
        PadSample pad{};
        pad.dt = 1.f / 30;
        const auto wait = [&](int ticks) {
            for (int i = 0; i < ticks; ++i)
                if (!game.tick(pad)) throw std::runtime_error("convoy stopped");
        };
        wait(10);
        if (!cold) {
            // Enter the landing trigger in the world that still has the roof.
            CHECK(actor_checked_far_move(w, pawn(), {-17554, 7984, 4483}));
            wait(30);
            CHECK(game.active_checkpoint() == expected);
            CHECK(w.event(pawn(), "Suicide"));
            wait(125);
        }
        CHECK(game.active_checkpoint() == expected);
        CHECK_NEAR(w.get_vec(pawn(), "Location").z, from == "Elevator_to_Conv" ? 4101.f : 4480.4f, 1.f);
        CHECK_EQ(game.streaming->level_visible("Convoy_Roof-Conv_slc_Building"), !cold);
        const auto floor = game.scene.collision.trace({-16850, 6983, 4400}, {-16850, 6983, 3800}, {30, 30, 91});
        CHECK_EQ(floor.hit, !cold);
        if (!cold) CHECK_NEAR(floor.location.z, 4101.f, 3.f);
    }
}


// The rifle of the convoy lies on the ground, she takes it, and two shots stop the van. The second shot has to harm a blocking
// volume that hangs on a bone of the van and lets everything but a bullet pass.
TEST(me_convoy_stops_at_the_second_hit) {
    const auto *data = std::getenv("ME_CAMPAIGN_DATA_ROOT"), *stage = std::getenv("ME_STORY_STAGE"), *table = std::getenv("ME_STORY_TABLE");
    if (!data || !stage || !table) {
        std::printf("SKIP: needs campaign data, ME_STORY_STAGE and ME_STORY_TABLE\n");
        return;
    }
    const std::filesystem::path root(stage);
    std::ifstream input(table);
    campaign::add_chapters(input);
    auto* spec = campaign::chapter_for_id("SP08");
    auto* cp = spec ? spec->checkpoint("Sniper") : nullptr;
    if (!cp) throw std::runtime_error("missing checkpoint Sniper");
    const auto& levels = spec->zones.at(cp->zone);
    sp01::Levels providers;
    for (size_t i = 0; i < spec->provider_count(); ++i) {
        const auto dir = root / "sp08" / spec->provider_dir(i);
        providers.push_back(std::filesystem::exists(dir / "collision") ? dir.string() : "");
    }
    MeRuntime rt;
    sp01::boot(rt, data, (root / "plain").string(), levels, "INT");
    sp01::Session game(rt);
    game.prepare(levels, root.string(), providers);
    auto& w = game.scene.world;
    std::string why;
    const auto start = game.start();
    if (!start.error.empty() || !game.resume_checkpoint("Sniper", why)) throw std::runtime_error(start.error + why);
    w.kismet()->set_trace(true);
    auto* controller = w.local_player()->controller();
    const auto her = [&] { return w.get_object(controller, "Pawn"); };
    PadSample pad{};
    pad.dt = 1.f / 30;
    const auto wait = [&](int ticks, uint32_t buttons = 0) {
        pad.buttons = buttons;
        for (int i = 0; i < ticks; ++i) if (!game.tick(pad)) throw std::runtime_error("the play stopped");
    };
    wait(60);
    Object *rifle = nullptr, *target = nullptr;
    for (auto* o : w.actors()) {
        if (!o || !w.is_live(o)) continue;
        if (apt::is_a(o, "TdPickup")) rifle = o;
        if (apt::is_a(o, "DynamicBlockingVolume") && o->package && o->package->name() == "Convoy_Chase_Spt") target = o;
    }
    CHECK(rifle && target);
    if (!rifle || !target) return;
    auto at = w.get_vec(rifle, "Location");
    CHECK(actor_checked_far_move(w, her(), {at.x - 60, at.y, at.z + 60}));
    wait(20);
    wait(3, MeTriangle);
    wait(17);
    auto* held = w.get_object(her(), "Weapon");
    CHECK(held && apt::is_a(held, "TdWeapon_Sniper_BarretM95"));
    if (!held) return;
    wait(115);  // the rifle is in her hands
    PlayerCameraPOV open;
    game.player_view(open, why);
    CHECK(!game.hud_telemetry().over.scope);
    wait(3, MeUp);  // the scope: a shot from the hip scatters
    wait(27);
    PlayerCameraPOV scope;
    game.player_view(scope, why);
    CHECK(scope.fov < open.fov * .5f);
    CHECK(game.hud_telemetry().over.scope);
    for (int shot = 0; shot < 3; ++shot)
        for (int i = 0; i < 60; ++i) {
            PlayerCameraPOV eye;
            game.player_view(eye, why);
            const auto place = actor_shape(w, target).location;
            const double x = place.x - eye.location.x, y = place.y - eye.location.y, z = place.z - eye.location.z;
            Rot3 aim{};
            aim.yaw = int(std::atan2(y, x) * 32768 / 3.14159265358979);
            aim.pitch = int(std::atan2(z, std::hypot(x, y)) * 32768 / 3.14159265358979);
            w.set_rot(controller, "Rotation", aim);
            wait(1, i >= 55 && i < 58 ? MeSquare : 0);
        }
    wait(400);
    int hits = 0, crashed = 0, again = 0;
    for (const auto& [tick, line] : w.kismet()->trace_lines()) {
        hits += line.find("event Engine.SeqEvent_TakeDamage") != line.npos;
        crashed += line.find("matinee event \"VO_CRASH\"") != line.npos;
        again += tick > 1 && line.find("event TdGame.SeqEvt_TdCheckpointLoaded") != line.npos;
    }
    std::printf("    hits %d, crash %d, starts again %d\n", hits, crashed, again);
    CHECK(hits >= 1);
    CHECK_EQ(crashed, 1);
    CHECK_EQ(again, 0);
}

namespace {
void pursuit_obstacles(const char* chapter, const char* save, bool jumps, int expected) {
    // Use the same zone and provider list as me_campaign_play. Booting
    // at zone zero and restoring later changes which pursuers are live.
    const auto* data = std::getenv("ME_CAMPAIGN_DATA_ROOT");
    const auto* stage = std::getenv("ME_STORY_STAGE");
    const auto* table = std::getenv("ME_STORY_TABLE");
    if (!data || !stage || !table) {
        std::printf("SKIP: needs campaign data, ME_STORY_STAGE and ME_STORY_TABLE\n");
        return;
    }
    const std::filesystem::path root(stage);
    std::ifstream input(table);
    campaign::add_chapters(input);
    auto* spec = campaign::chapter_for_id(chapter);
    auto* cp = spec ? spec->checkpoint(save) : nullptr;
    if (!cp) throw std::runtime_error(std::string("missing checkpoint ") + save);
    const auto& levels = spec->zones.at(cp->zone);
    sp01::Levels providers;
    for (size_t i = 0; i < spec->zones.size(); ++i) {
        const auto dir = root / NameTable::lower(spec->id) / ("E" + std::to_string(i));
        providers.push_back(std::filesystem::exists(dir / "collision") ? dir.string() : "");
    }
    MeRuntime rt;
    sp01::boot(rt, data, (root / "plain").string(), levels, "INT");
    sp01::Session game(rt);
    game.prepare(levels, root.string(), providers);
    auto& w = game.scene.world;
    const auto start = game.start();
    if (!start.error.empty()) throw std::runtime_error(start.error);
    std::string why;
    if (!game.resume_checkpoint(save, why)) throw std::runtime_error(why);
    struct Crossing {
        Object *pawn, *spec, *goal;
        std::vector<Object*> later;  // the nodes of his route after the goal
        bool started = false, finish = false, fell = false, landed = false;
        bool beside = false;         // the last tick that his place was taken, he stood beside the goal
        int placed = 0;              // that tick
    };
    std::vector<Crossing> crossings;
    auto* pursuit = w.linker().find_class("TdSpContent.TdBotPawn_PursuitCop");
    PadSample pad{};
    pad.dt = 1.f / 30;
    for (int frame = 1; frame <= 600; ++frame) {
        if (!game.tick(pad)) throw std::runtime_error(std::string("play stopped at ") + save);
        for (auto* pawn : w.actors()) {
            if (!pawn || !pawn->is_a(pursuit) || !w.is_live(pawn)) continue;
            auto* bot = w.get_object(pawn, "Controller");
            if (!bot) continue;
            auto* spec = w.get_object(bot, "CurrentPath");
            auto* goal = w.get_object(bot, "MoveTarget");
            auto* anchor = w.get_object(pawn, "Anchor");
            const auto state = w.get_byte(pawn, "MovementState");
            auto* move = apt::property(pawn, "Moves").element(state).object();
            if (spec && goal && apt::is_a(spec, jumps ? "TdReachSpec_Jump" : "TdReachSpec_Wallrun") &&
                (!jumps || w.get_bool(spec, "MustJump")) &&
                std::none_of(crossings.begin(), crossings.end(), [&](const Crossing& c) {
                    return c.pawn == pawn && c.spec == spec;
                })) {
                Crossing c{pawn, spec, goal};
                const auto route = apt::property(bot, "RouteCache");
                bool after = false;
                for (int i = 0; i < route.array().num; ++i) {
                    auto* node = route.element(i).object();
                    if (after && node) c.later.push_back(node);
                    after |= node == goal;
                }
                crossings.push_back(c);
            }
            for (auto& c : crossings) {
                if (c.pawn != pawn || c.landed) continue;
                if (c.spec == spec && goal == c.goal && anchor != c.goal && move &&
                    apt::is_a(move, jumps ? "TdMove_JumpBot_Base" : "TdMove_WallRunBot")) c.started = true;
                if (!c.started) continue;
                if (move && apt::is_a(move, "TdMove_FallingBot")) c.fell = true;
                if (move && apt::is_a(move, jumps ? "TdMove_BotLanding" : "TdMove_GrabPullUpBot"))
                    c.finish = true;
                // The end of a landing can drop two nodes in one tick, the goal of the jump and the next one: the PC asks
                // twice in the same poll (0x00ef8370, 0x00fa7b00), first for the jump (0x011ef480), then for the landing
                // (0x011efca0). His anchor is then a later node of the route, and he goes on to another one. In that same
                // tick 0x01237090 can put a policeman whom she does not see on that later node, hundreds of units away. So
                // his place is taken on the last tick of the landing, and his anchor on that tick or the next one.
                const bool on_foot = w.get_byte(pawn, "Physics") == 1;
                const bool landing = move && apt::is_a(move, "TdMove_BotLanding");
                if (on_foot && (landing || !jumps)) {
                    const auto p = w.get_vec(pawn, "Location"), q = w.get_vec(c.goal, "Location");
                    const auto extent = actor_shape(w, pawn).half_extent;
                    c.beside = std::abs(p.z - q.z) < extent.z && std::hypot(p.x - q.x, p.y - q.y) < 2 * extent.z;
                    c.placed = frame;
                }
                const bool passed_on = jumps && goal != c.goal &&
                                       std::find(c.later.begin(), c.later.end(), anchor) != c.later.end();
                if (c.finish && !c.fell && (anchor == c.goal || passed_on) && on_foot) {
                    c.landed = c.beside && c.placed >= frame - 1;
                }
            }
        }
    }
    int started = 0, passed = 0;
    for (const auto& c : crossings) {
        started += c.started;
        passed += c.landed;
    }
    std::printf("%s paths=%zu started=%d passed=%d\n", save, crossings.size(), started, passed);
    for (const auto& e : w.event_errors()) std::printf("script error: %s (%d)\n", e.first.c_str(), e.second);
    for (const auto& n : w.vm().missing_natives()) std::printf("missing native: %s\n", n.c_str());
    CHECK(started >= expected);
    CHECK(passed >= expected);
    CHECK(w.event_errors().empty());
    CHECK(w.vm().missing_natives().empty());
}
}  // namespace

TEST(me_campaign_pursuit_jumps) {
    // Both cops cross three gaps. The second one lands facing away from his next node: without the turn in the run (move 44,
    // 0x01234440) he takes a wide circle at full speed and falls off the roof before his third jump.
    pursuit_obstacles("SP06", "Pursuit_chase_end", true, 6);
}
TEST(me_campaign_pursuit_wallruns) {
    pursuit_obstacles("SP08", "combat_2", false, 2);
}

// The slide line of the storm drain goes through a wall whose body is one closed box. The mesh turns UseSimpleBoxCollision
// off, so its triangles answer and she passes. The watch of the automatic player counted 124 moves into that box.
TEST(me_campaign_the_watch_knows_which_shape_of_a_mesh_answers) {
    const auto* data = std::getenv("ME_CAMPAIGN_DATA_ROOT");
    const auto* stage = std::getenv("ME_STORY_STAGE");
    const auto* table = std::getenv("ME_STORY_TABLE");
    if (!data || !stage || !table) {
        amrtest::skip("needs campaign data, ME_STORY_STAGE and ME_STORY_TABLE");
        return;
    }
    const std::filesystem::path root(stage);
    std::ifstream input(table);
    campaign::add_chapters(input);
    const auto* spec = campaign::chapter_for_id("SP02");
    const auto* cp = spec ? spec->checkpoint("Gate1_cp4") : nullptr;
    if (!cp) throw std::runtime_error("missing checkpoint Gate1_cp4");
    sp01::Levels providers;
    for (size_t i = 0; i < spec->zones.size(); ++i) {
        const auto dir = root / "sp02" / ("E" + std::to_string(i));
        providers.push_back(std::filesystem::exists(dir / "collision") ? dir.string() : "");
    }
    MeRuntime rt;
    sp01::boot(rt, data, (root / "plain").string(), spec->zones.at(cp->zone), "INT");
    sp01::Session game(rt);
    game.prepare(spec->zones.at(cp->zone), root.string(), providers);
    auto* level = dynamic_cast<LevelCollisionWorld*>(collision_world());
    CHECK(level);
    if (!level) return;
    LineTraceQuery query;
    HullWatch watch(*level);
    Vec3 at{2476, -16217.91f, -4504.98f};
    for (watch.frame = 0; watch.frame < 14; ++watch.frame) {
        const Vec3 move{0, 32.f, -7.2f}, to{at.x, at.y + move.y, at.z + move.z};
        SweepHit hit;
        CHECK(!watch.sweep_cylinder(at, to, 30, 90, &hit, &move, &query));
        at = to;
    }
    CHECK_EQ(watch.count().sweeps, 14L);
    CHECK_EQ(watch.count().sinks + watch.count().held, 0L);
    // It is not blind there: the body of another mesh of that place, one that counts, still tells of a box inside it.
    long told = 0;
    level->each_hull({2000, -18500, -5200}, {3000, -15000, -3200}, &query, [&](const CollisionGeometry::WorldHull& hull) {
        Vec3 middle{0, 0, 0};
        for (const auto& t : hull.triangles)
            for (const Vec3& p : t) middle = {middle.x + p.x, middle.y + p.y, middle.z + p.z};
        const float share = 1.f / float(3 * hull.triangles.size());
        const Vec3 from{middle.x * share, middle.y * share, middle.z * share}, move{3, 0, 0}, to{from.x + 3, from.y, from.z};
        const long before = watch.count().inside + watch.count().sinks + watch.count().held;
        SweepHit hit;
        watch.sweep_cylinder(from, to, 5, 5, &hit, &move, &query);
        told += watch.count().inside + watch.count().sinks + watch.count().held > before;
    });
    std::printf("  told of %ld bodies\n", told);
    CHECK(told > 10);
}

TEST(me_campaign_walks_out_of_the_unit_beside_the_pipes) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_SP02_STAGE");
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_SP02_STAGE"); return; }
    vita::Sp01VitaSession game;
    vita::Sp01VitaOptions opt;
    opt.chapter = "SP02";
    opt.root = data;
    opt.stage = stage;
    opt.audio_checkpoint = "Canals_checkpoint_1";
    std::string why;
    if (!game.boot(opt, why) || !game.start(why)) throw std::runtime_error(why);
    if (!game.resume_checkpoint(opt.audio_checkpoint, why)) throw std::runtime_error(why);
    auto& w = game.story().scene.world;
    bool walked = false;
    const auto walk = [&](float x) {
        // Each walk that gets out ends with a deep fall. resume_checkpoint does
        // nothing for the checkpoint that is active, so she would start the next
        // one in her landing. Go back the way a player does.
        if (walked && !game.story().reload_last_checkpoint()) throw std::runtime_error("no way back");
        walked = true;
        PadSample pad{};
        pad.dt = 1.f / 30;
        const auto run = [&](int frames) {
            for (int frame = 0; frame < frames; ++frame)
                if (!game.tick_pad(pad)) throw std::runtime_error("run stopped");
        };
        run(30);
        auto* player = w.get_object(w.local_player()->controller(), "Pawn");
        CHECK_EQ(int(w.get_byte(player, "MovementState")), 1);
        w.set_vec(player, "Location", {x, -28931.8f, 399.15f});
        w.set_rot(player, "Rotation", {0, -14578, 0});
        w.set_rot(w.local_player()->controller(), "Rotation", {0, -14578, 0});
        pad.ly = 2;
        run(45);
        const auto at = w.get_vec(player, "Location");
        std::printf("    %.1f: %.1f %.1f %.1f\n", x, at.x, at.y, at.z);
        return at.y < -28994.f - 30.f;
    };
    for (const float x : {-20645.f, -20638.8f, -20632.f}) CHECK(walk(x));
#ifdef AMR_TEST_SWITCHES
    // The fault that this test is for: it stops her in the middle of the side.
    test_switch::exit_per_triangle = true;
    const bool out = walk(-20638.8f);
    test_switch::exit_per_triangle = false;
    CHECK(!out);
#endif
}

// Who starts the people of chapter 1. The street of the start and the plaza have them as soon as their level is
// there. The station has nobody until the player touches its triggers, and never everybody at once.
TEST(me_sp01_kismet_ai_flight_crowd_starts) {
    const auto spawned = [](World& w, const char* package, std::vector<int> only) {
        int people = 0;
        auto* type = w.linker().find_class("Engine.SeqAct_CrowdSpawner");
        for (auto* o : w.linker().objects()) {
            if (!o || !o->cls || !o->props || !o->is_a(type) || !o->package || o->package->name() != package) continue;
            const auto path = o->path();
            const int number = std::atoi(path.c_str() + path.rfind('_') + 1);
            if (!only.empty() && std::find(only.begin(), only.end(), number) == only.end()) continue;
            const auto list = apt::property(o, "SpawnedList");
            for (int i = 0; i < list.array().num; ++i) people += w.is_live(list.element(i).object());
        }
        return people;
    };
    const auto spawning = [](World& w, const char* package) {
        int on = 0;
        auto* type = w.linker().find_class("Engine.SeqAct_CrowdSpawner");
        for (auto* o : w.linker().objects())
            if (o && o->cls && o->props && o->is_a(type) && o->package && o->package->name() == package) on += w.get_bool(o, "bSpawningActive");
        return on;
    };
    const auto run = [](World& w, float seconds) { for (int i = 0; i < int(seconds * 60); ++i) w.tick(1.f / 60); };

    const auto cross = [](World& w, Object* player, const char* package, const char* trigger) {
        Object* found = nullptr;
        const std::string end = std::string("PersistentLevel.") + trigger;
        for (auto* o : w.linker().objects()) {
            if (!o || !o->cls || !o->props || !o->package || o->package->name() != package) continue;
            const auto path = o->path();
            if (path.size() > end.size() && !path.compare(path.size() - end.size(), end.size(), end)) found = o;
        }
        CHECK(found);
        if (!found) return;
        const Vec3 back = w.get_vec(player, "Location");
        w.set_vec(player, "Location", actor_shape(w, found).location);
        tick_actor_collision(w, player);
        w.set_vec(player, "Location", back);
        tick_actor_collision(w, player);
    };

    flight_world(7, [&](sp01::Session& session, const GameStartup& game) {
        auto& w = session.scene.world;
        const auto touch = [&](const char* trigger) { cross(w, game.pawn, "Escape_St1_LW", trigger); };
        const auto people = [&](std::vector<int> only) { return spawned(w, "Escape_St1_LW", std::move(only)); };
        run(w, 20);
        CHECK_EQ(live_count(w, "Engine.CrowdAgent"), 0);
        touch("Trigger_1");  // the way to the station: the street, and the two bridges
        run(w, 6);
        CHECK_EQ(people({16}), 10);
        CHECK_EQ(people({17}), 4);
        CHECK_EQ(people({18}), 4);
        CHECK_EQ(people({19}), 2);
        CHECK_EQ(live_count(w, "Engine.CrowdAgent"), 20);
        touch("Trigger_2");  // the street stops, and is empty half a second later
        run(w, 1);
        CHECK_EQ(people({16, 17}), 0);
        CHECK_EQ(people({18, 19}), 6);
        touch("Trigger_4");
        run(w, .1f);
        CHECK_EQ(live_count(w, "Engine.CrowdAgent"), 0);
        touch("Trigger_11");  // the two bridges under the player
        run(w, 3.5f);
        CHECK_EQ(people({23}), 5);
        CHECK_EQ(people({24}), 5);
        CHECK_EQ(live_count(w, "Engine.CrowdAgent"), 10);
        touch("Trigger_5");  // one bridge at once, the other after three seconds
        run(w, .1f);
        CHECK_EQ(people({24}), 0);
        CHECK_EQ(people({23}), 5);
        run(w, 3.5f);
        CHECK_EQ(live_count(w, "Engine.CrowdAgent"), 0);
        touch("Trigger_1");  // each trigger works one time
        run(w, 2);
        CHECK_EQ(live_count(w, "Engine.CrowdAgent"), 0);
    });
    // The PC has the same twelve at the plaza: six in the street, six under the bridge.
    flight_world(8, [&](sp01::Session& session, const GameStartup& game) {
        auto& w = session.scene.world;
        // Health held: the policemen kill a player who stands still in 9 s (rule-blend-inside-a-blend), and the dead touch nothing.
        for (int i = 0; i < 20; ++i) flight_int(game.pawn, "Health", 100), run(w, .5f);
        std::vector<CrowdPerson> all;
        me_crowd_people(w, all);
        int street = 0, below = 0;
        for (const auto& who : all) {
            street += std::fabs(who.at.x + 5480) < 60 && who.at.y > 76000 && who.at.y < 81600 && who.at.z == 224;
            below += who.at.x > -900 && who.at.x < 5200 && std::fabs(who.at.y - 83420) < 120 && who.at.z == -1424;
        }
        CHECK_EQ(all.size(), 12u);
        CHECK_EQ(street, 6);
        CHECK_EQ(below, 6);
        // The fall into the shaft sends Stop and Kill in one frame. 0x00fbde44 looks at Kill only without Stop:
        // nobody new comes, and those who are there stay.
        cross(w, game.pawn, "Escape_Plaza_LW", "Trigger_7");
        run(w, .1f);
        CHECK_EQ(live_count(w, "Engine.CrowdAgent"), 12);
        CHECK_EQ(spawning(w, "Escape_Plaza_LW"), 0);
    });
    flight_world(0, [&](sp01::Session& session, const GameStartup& game) {
        auto& w = session.scene.world;
        run(w, 10);
        const int people = spawned(w, "Escape_Intro_LW", {});
        CHECK(people >= 35 && people <= 37);  // one who reached his goal is replaced a moment later
        CHECK_EQ(spawning(w, "Escape_Intro_LW"), 5);
        cross(w, game.pawn, "Escape_Intro_LW", "Trigger_0");  // the roofs above the street, Stop and Kill again
        run(w, .1f);
        CHECK_EQ(spawned(w, "Escape_Intro_LW", {}), people);
        CHECK_EQ(spawning(w, "Escape_Intro_LW"), 0);
    });
}

// Chapter 1, the station: its people walk along the paths, turn to their way and mix the walk and the run.
// Every spawner is started here by hand, which the game never does: this is the most the walk can meet.
TEST(me_sp01_kismet_ai_flight_station_crowd_walks) {
    flight_world(7, [](sp01::Session& session, const GameStartup&) {
        auto& w = session.scene.world;
        auto* spawner_class = w.linker().find_class("Engine.SeqAct_CrowdSpawner");
        std::vector<Object*> spawners;
        for (auto* o : w.linker().objects())
            if (o && o->cls && o->props && o->is_a(spawner_class) && o->package && o->package->name() == "Escape_St1_LW") spawners.push_back(o);
        CHECK(!spawners.empty());
        for (auto* o : spawners) w.kismet()->activate_input(o, 0);
        std::map<Object*, Vec3> start;
        const auto people = [&] {
            std::vector<Object*> found;
            for (auto* o : spawners) {
                const auto list = apt::property(o, "SpawnedList");
                for (int i = 0; i < list.array().num; ++i)
                    if (auto* agent = list.element(i).object(); agent && w.is_live(agent)) found.push_back(agent);
            }
            return found;
        };
        size_t most = 0, walked = 0, turned = 0;
        crowd_check = {true};  // who is near and which path, with and without what is kept between two ticks
        for (int i = 0; i < 300; ++i) {
            w.tick(1.f / 60);
            const auto now = people();
            most = std::max(most, now.size());
            for (auto* agent : now) start.emplace(agent, w.get_vec(agent, "Location"));
        }
        for (auto* agent : people()) {
            // The others keep away from his box, not from a point.
            auto* component = apt::property(agent, "SkeletalMeshComponent").object();
            const auto* box = animtree_mesh_box(w.linker(), w.get_object(component, "SkeletalMesh"));
            CHECK(box && box->extent.z > 50.f);
            const Vec3 at = w.get_vec(agent, "Location"), from = start[agent], v = w.get_vec(agent, "Velocity");
            walked += std::hypot(at.x - from.x, at.y - from.y) > 50.f;
            const int off = int16_t(w.get_rot(agent, "Rotation").yaw - int(std::atan2(v.y, v.x) * 32768.f / 3.14159265f));
            turned += std::abs(off) < 2000;
            CHECK(at.z == from.z);  // no spawner of the game lays its people on the ground
        }
        std::printf("    most people %zu, walked %zu, turned to their way %zu\n", most, walked, turned);
        std::printf("    asked twice %llu, different %llu\n", (unsigned long long)crowd_check.asked, (unsigned long long)crowd_check.different);
        CHECK(crowd_check.asked > 10000 && !crowd_check.different);
        crowd_check = {};
        CHECK(most == 32 && walked * 10 >= most * 8 && turned * 10 >= most * 8);
    });
}

TEST(me_sp01_kismet_ai_flight_no_crowd_by_default) {
    crowd_on = false;  // no crowd.flag
    flight_world(7, [](sp01::Session& session, const GameStartup&) {
        auto& w = session.scene.world;
        auto* spawner_class = w.linker().find_class("Engine.SeqAct_CrowdSpawner");
        for (auto* o : w.linker().objects())
            if (o && o->cls && o->props && o->is_a(spawner_class)) w.kismet()->activate_input(o, 0);
        for (int i = 0; i < 60; ++i) w.tick(1.f / 60);
        CHECK_EQ(live_count(w, "Engine.CrowdAgent"), 0);
    });
}

// Our own rule: he whom nobody sees walks one tick in four, four times as far. The street under the start of the Flight.
TEST(me_sp01_kismet_ai_flight_crowd_unseen) {
    if (!std::getenv("ME_SP01_DATA") || !std::getenv("ME_CAMPAIGN_PLAIN")) return amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN");
    struct Walk { double way = 0, longest = 0; int moves = 0, alive = 0, busiest = 0; };
    const auto walk = [](World& w, int ticks, bool drawn) {
        Walk out;
        std::vector<CrowdPerson> all;
        std::map<Object*, Vec3> last;
        for (int i = 0; i < ticks; ++i) {
            w.tick(1.f / 60);
            me_crowd_people(w, all);
            int moved = 0;
            for (const auto& who : all) {
                if (const auto it = last.find(who.agent); it != last.end()) {
                    const double way = std::hypot(who.at.x - it->second.x, who.at.y - it->second.y);
                    out.way += way, out.longest = std::max(out.longest, way), moved += way > 0;
                }
                last[who.agent] = who.at;
                if (drawn) me_crowd_seen(w, who.agent);
            }
            out.moves += moved, out.busiest = std::max(out.busiest, moved);
        }
        out.alive = int(all.size());
        return out;
    };
    Walk every, unseen;
    for (const bool slow : {true, false}) {
        crowd_slow = slow;
        flight_world(0, [&](sp01::Session& session, const GameStartup& game) {
            auto& w = session.scene.world;
            PlayerCameraPOV view;
            CHECK(w.local_player() && w.local_player()->camera_pov(&view));
            for (int i = 0; i < 600; ++i) w.tick(1.f / 60);
            (slow ? every : unseen) = walk(w, 600, false);
            if (slow) return;
            // Drawn by any camera: from the next tick on he makes all his steps, and none has the length of four.
            std::vector<CrowdPerson> all;
            me_crowd_people(w, all);
            for (const auto& who : all) me_crowd_seen(w, who.agent);
            const auto seen = walk(w, 120, true);
            std::printf("    seen: longest step %.2f, moves %d of %d\n", seen.longest, seen.moves, 119 * seen.alive);
            CHECK(seen.longest < every.longest * 1.5 && seen.moves > 119 * seen.alive * 9 / 10);
            // Near the player nobody waits, seen or not.
            for (int i = 0; i < 70; ++i) w.tick(1.f / 60);
            const auto near = all.front();
            if (!w.is_live(near.agent)) return;
            int moved = 0;
            for (int i = 0; i < 20; ++i) {
                const Vec3 at = w.get_vec(near.agent, "Location");
                w.set_vec(game.pawn, "Location", {at.x + 500, at.y, at.z + 100});
                w.tick(1.f / 60);
                const Vec3 now = w.get_vec(near.agent, "Location");
                moved += std::hypot(now.x - at.x, now.y - at.y) > 0;
            }
            CHECK(moved >= 18);
        });
    }
    crowd_slow = false;
    std::printf("    every tick: way %.0f, longest %.2f, moves %d, alive %d\n", every.way, every.longest, every.moves, every.alive);
    std::printf("    unseen:     way %.0f, longest %.2f, moves %d, alive %d, busiest tick %d\n", unseen.way, unseen.longest, unseen.moves, unseen.alive, unseen.busiest);
    CHECK(std::abs(unseen.alive - every.alive) <= 2);
    CHECK(unseen.way > every.way * .95 && unseen.way < every.way * 1.05);
    CHECK(unseen.moves < every.moves * .3);
    CHECK(unseen.busiest <= every.alive / 2);
}

// Who walks in which tick belongs to the world alone. Levels that arrive in slices renew the tables beside it at another
// tick than levels that arrive at once, and nobody may walk otherwise for it.
TEST(me_sp01_kismet_ai_flight_crowd_unseen_keeps_nothing_beside_the_world) {
    if (!std::getenv("ME_SP01_DATA") || !std::getenv("ME_CAMPAIGN_PLAIN")) return amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN");
    std::vector<Vec3> places[2];
    int moves[2] = {};
    for (const bool renewed : {false, true}) {
        core_natives_seed(20081111);
        flight_world(0, [&](sp01::Session& session, const GameStartup&) {
            auto& w = session.scene.world;
            std::vector<CrowdPerson> all;
            for (int i = 0; i < 400; ++i) {
                if (renewed && (i == 301 || i == 333 || i == 350)) ++g_class_generation;
                w.tick(1.f / 60);
                if (i < 300) continue;
                me_crowd_people(w, all);
                for (const auto& who : all) {
                    places[renewed].push_back(who.at);
                    moves[renewed] += w.is_live(who.agent) && apt::property(who.agent, "AwareUpdateFrameCount").as<int32_t>(PropKind::Int) == 0;
                }
            }
        });
    }
    size_t different = places[0].size() != places[1].size();
    for (size_t i = 0; i < places[0].size() && i < places[1].size(); ++i)
        different += std::memcmp(&places[0][i], &places[1][i], sizeof(Vec3)) != 0;
    std::printf("    places %zu, different %zu, steps %d and %d\n", places[0].size(), different, moves[0], moves[1]);
    CHECK(!places[0].empty() && !different);
    CHECK(moves[0] == moves[1] && moves[0] * 3 < int(places[0].size()));
}

// The picture of the station and of the plaza, from the middle of its people. ME_CROWD_CHARACTERS is what
// me_cook_characters --crowd wrote. Every spawner is started by hand here too.
TEST(me_sp01_kismet_ai_flight_crowd_drawn) {
    const char* cooked = std::getenv("ME_CROWD_CHARACTERS");
    if (!cooked) return;
    crowd_walk_only = false;
    flight_world(7, [&](sp01::Session& session, const GameStartup&) {
        auto& w = session.scene.world;
        auto* type = w.linker().find_class("Engine.SeqAct_CrowdSpawner");
        for (auto* o : w.linker().objects())
            if (o && o->cls && o->props && o->is_a(type) && o->package && o->package->name() == "Escape_St1_LW") w.kismet()->activate_input(o, 0);
        for (int i = 0; i < 120; ++i) w.tick(1.f / 60);
        vita::MeCrowdDraw street;
        std::string why;
        CHECK(street.load(cooked, why));
        CHECK_EQ(street.meshes().size(), 4u);
        std::vector<CrowdPerson> all;
        me_crowd_people(w, all);
        CHECK(all.size() > 20);
        const size_t trees = animtree_runtime_count(w);
        vita::Camera eye;
        eye.znear = 0.f, eye.zfar = 1000000.f;
        const auto look = [&](Vec3 at, int yaw) {
            vita::camera_set_view(eye, at, {0, yaw, 0}, 90.f, 960.f / 544.f);
            return vita::frustum_from_camera(eye, 960.f / 544.f);
        };
        // Nobody is above the clouds: no pose, no draw, and the walk goes on.
        DrawnPoses bodies;
        street.capture(w, look({0, 0, 500000.f}, 0), vita::LevelView::from(eye, 544.f), bodies);
        CHECK(!street.people() && street.groups().empty());
        CHECK_EQ(animtree_runtime_count(w), trees);

        std::vector<vita::AliceDrawVertex> bank(street.vertex_capacity());
        std::vector<Vec3> before, after;
        size_t most = 0, moved = 0, apart = 0, wrong = 0;
        const Vec3 at = all.front().at;
        for (int frame = 0; frame < 60; ++frame) {
            w.tick(1.f / 60);
            const auto view = look({at.x, at.y, at.z + 60.f}, (frame / 15) * 16384);
            bodies.settle();
            street.capture(w, view, vita::LevelView::from(eye, 544.f), bodies);
            bodies.finish();
            std::fill(bank.begin(), bank.end(), vita::AliceDrawVertex{});
            street.begin_skin(bank.data());
            street.run_lane();
            CHECK_EQ(street.left_out(), 0u);
            most = std::max(most, street.people());
            size_t people = 0, first = 0;
            for (const auto& g : street.groups()) {
                CHECK_EQ(g.first_vertex, first);
                first += g.people * street.meshes()[g.mesh].vertices.size();
                people += g.people;
            }
            CHECK(people == street.people() && first == street.vertices() && first <= bank.size());
            // Every vertex is near somebody, and his clothes stay inside one square of the picture.
            me_crowd_people(w, all);
            for (const auto& g : street.groups()) {
                const auto& mesh = street.meshes()[g.mesh];
                for (size_t p = 0; p < g.people; ++p) {
                    const auto* v = bank.data() + g.first_vertex + p * mesh.vertices.size();
                    float near = 1e9f;
                    for (const auto& who : all) near = std::min(near, std::hypot(who.at.x - v->x, who.at.y - v->y));
                    apart += near > 80.f;
                    float lo[2] = {9, 9}, hi[2] = {-9, -9};
                    for (uint32_t k = 0; k < mesh.sections[0].index_count; ++k) {
                        const auto& c = v[mesh.indices[mesh.sections[0].first_index + k]];
                        const float uv[] = {half_to_float(c.u), half_to_float(c.v)};
                        for (int a : {0, 1}) lo[a] = std::min(lo[a], uv[a]), hi[a] = std::max(hi[a], uv[a]);
                    }
                    // The light level of the game itself leaves its square.
                    if (mesh.level == 0) for (int a : {0, 1}) wrong += std::floor(lo[a] * 4 + .02f) != std::floor(hi[a] * 4 - .02f);
                }
            }
        }
        // The legs of somebody who is seen move against his body.
        for (const auto& who : all) {
            auto* tree = animtree_runtime(w, who.component);
            std::vector<BoneXform> one, two;
            if (!tree || w.get_float(who.agent, "LastRenderTime") < w.time() - .5) continue;
            tree->render_bones(&one);
            w.tick(1.f / 60);
            tree->render_bones(&two);
            for (size_t b = 1; b < one.size() && b < two.size(); ++b)
                if (std::hypot(one[b].pos.x - two[b].pos.x, one[b].pos.y - two[b].pos.y, one[b].pos.z - two[b].pos.z) > .05f) { ++moved; break; }
            if (moved == 3) break;
        }
        std::printf("    most in one picture %zu, vertices %zu, apart %zu, wrong square %zu, moved %zu, memory %zu\n", most, street.vertices(), apart, wrong,
                    moved, street.bytes());
        for (const auto& line : street.undrawn()) std::printf("    %s\n", line.c_str());
        CHECK(most > 5 && !apart && !wrong && moved == 3 && street.undrawn().empty());
    });
}

// The story as the console plays it, from a save. False without the data.
static bool start_story(vita::Sp01VitaSession& game, const char* chapter, const char* save) {
    const auto* data = std::getenv("ME_CAMPAIGN_DATA_ROOT");
    const auto* stage = std::getenv("ME_STORY_STAGE");
    const auto* table = std::getenv("ME_STORY_TABLE");
    if (!data || !stage || !table) {
        std::printf("SKIP: needs campaign data, ME_STORY_STAGE and ME_STORY_TABLE\n");
        return false;
    }
    std::ifstream chapters(table);
    campaign::add_chapters(chapters);
    vita::Sp01VitaOptions opt;
    opt.root = data;
    opt.stage = std::string(stage) + "/" + NameTable::lower(chapter);
    opt.chapter = chapter;
    opt.audio_checkpoint = save;
    std::string why;
    if (!game.boot(opt, why) || !game.start(why) || !game.resume_checkpoint(save, why)) throw std::runtime_error(why);
    return true;
}

// From the save with normal damage. A straight run into the west face of the
// fence cannot reach the switch. The pipe on the lower roof leads around it.
TEST(me_subway_switch_disconnects_the_powered_fence) {
    const auto* stage = std::getenv("ME_STORY_STAGE");
    if (!stage || !std::filesystem::exists(std::filesystem::path(stage) / "sp04/E0/collision")) {
        amrtest::skip("needs chapter 4 in ME_STORY_STAGE");
        return;
    }
    const char* start = "Start_subway_after";
    if (const auto* table = std::getenv("ME_STORY_TABLE")) {
        std::ifstream rows(table);
        campaign::add_chapters(rows);
        const auto* spec = campaign::chapter_for_id("SP04");
        const auto* cp = spec ? spec->checkpoint(start) : nullptr;
        CHECK(cp);
        if (!cp) return;
        const auto scene = "sp04/" + spec->provider_dir(cp->zone) + "/scene/" + spec->persistent + ".vsc";
        if (!std::filesystem::exists(std::filesystem::path(stage) / scene)) {
            amrtest::skip("needs %s in ME_STORY_STAGE", scene.c_str());
            return;
        }
    }
    // Use the same movement settings as the console and me_auto_player.
    struct ConsoleMovement {
        float step = std::exchange(me_fall_step, 1.f / 60);
        bool edge = std::exchange(me_edge_push_stops_grab, false);
        bool holds = std::exchange(fall_holds, false);
        ~ConsoleMovement() {
            me_fall_step = step;
            me_edge_push_stops_grab = edge;
            fall_holds = holds;
        }
    } movement;
    vita::Sp01VitaSession game;
    if (!start_story(game, "SP04", start)) return;
    core_natives_seed(1);
    auto& scene = game.story().scene;
    auto& w = scene.world;
    auto object = [&](int id) { return flight_export(w, "Subway_MoPu_Spt", id); };
    auto approach = [&] {
        return scene.collision.trace({-9600, -11797, 5469}, {-9100, -11797, 5469}, {30, 30, 91});
    };
    const auto live = approach();
    CHECK(live.hit && live.actor == object(48));
    CHECK_NEAR(live.location.x, -9294.f, 1.f);
    const int targets[] = {46, 47, 48, 49, 2625, 2626, 2627, 2628, 2629, 2630};
    for (int id : targets) CHECK(w.get_bool(object(id), "bCollideActors"));

    std::ifstream input(AMR_SOURCE_DIR "/tools/routes/subway-02.route");
    route::Player player(route::read(input), 30, start);
    auto* used = object(2773);
    bool pressed = false;
    for (int frame = 0; frame < 3000 && !player.done(); ++frame) {
        const auto view = vita::observe(game);
        if (view.move == 39 && w.get_bool(used, "bInteract")) pressed = true;
        const auto pad = player.tick(view);
        if (!player.done() && !game.tick_pad(vita::controls(pad))) throw std::runtime_error("subway stopped");
    }
    if (!player.failure.empty()) std::printf("    %s\n", player.failure.c_str());
    CHECK(player.failure.empty() && player.done());
    CHECK(pressed && !player.deaths);
    CHECK(game.story().active_checkpoint() == "subway_inside_renovation");
    for (int id : targets) CHECK(!w.get_bool(object(id), "bCollideActors"));
    // The wire mesh remains. Only its blocking brush and damage volumes switch off.
    const auto off = approach();
    CHECK(off.hit && off.actor != object(48));
    CHECK(off.location.x > live.location.x);
}

// The boss of chapter 4, by the pad alone from the save before the fight. The scene opens one window for the button that changes
// the weapon. With a press in the window she has to walk on: the end of the fight must give the controls back. With `miss` she
// first lets the window pass, dies and starts again.
static void disarm_the_boss(bool miss) {
    vita::Sp01VitaSession game;
    if (!start_story(game, "SP04", "Subway_bossfight")) return;
    auto& w = game.story().scene.world;
    w.kismet()->set_trace(true);
    std::istringstream route("check Subway_bossfight 3\nwait 1\nrun -70 -11966 7168 155 14\nwait 100\ncheck boss_fight_no_cs 4\n");
    const auto steps = route::read(route);
    route::Player player(steps, 30, "Subway_bossfight");
    size_t cursor = 0;
    int deaths = 0, failed = 0, won = 0, last = -1, pressed = 0, reached = 0;
    bool dead = false;
    float walked = 0;
    Vec3 from{};
    for (int frame = 0; frame < 4500 && walked < 100; ++frame) {
        const auto view = vita::observe(game);
        deaths += view.dead && !dead;
        dead = view.dead;
        PadSample pad = vita::controls(route::Pad{});
        if (view.checkpoint != "boss_fight_no_cs") pad = vita::controls(player.tick(view));
        else {
            if (!reached) std::printf("    checkpoint after the fight at tick %d (%.0f %.0f %.0f)\n", frame, view.x, view.y, view.z);
            if (!reached) reached = frame, from = {view.x, view.y, view.z};
            // From here on the stick has to move her. She stands at the edge of the roof and looks over it, so she walks back.
            pad.ly = 255;
            if (view.move == 1) walked = std::hypot(view.x - from.x, view.y - from.y);
        }
        const auto& records = w.kismet()->trace_lines();
        for (; cursor < records.size(); ++cursor) {
            const auto& s = records[cursor].second;
            if (deaths == miss && !pressed && s.find("\"Complete\" -> TdGame.SeqAct_TdEnablePlayerInput") != std::string::npos) {
                pad.buttons |= MeTriangle;
                pressed = frame;
            }
            if (s.find("out TdGame.SeqAct_TdDisarmRopeburn ") == std::string::npos) continue;
            const bool success = s.find("\"Succeeded\"") != std::string::npos;
            CHECK(success == (pressed != 0));  // never the other output too
            if (std::exchange(last, frame) != frame) ++(success ? won : failed);  // one line for each link
        }
        if (!game.tick_pad(pad)) throw std::runtime_error("the game stopped at tick " + std::to_string(frame));
    }
    std::printf("    deaths %d, failed %d, pressed at %d, won %d, walked %.0f\n", deaths, failed, pressed, won, walked);
    CHECK(deaths == miss && failed == miss && pressed && won == 1 && reached);
    CHECK(walked >= 100 && !dead);
    CHECK(w.event_errors().empty());
    CHECK(take_native_export_errors().empty());
}
TEST(me_campaign_disarm_first_try) { disarm_the_boss(false); }
TEST(me_campaign_disarm_retry_from_save) { disarm_the_boss(true); }

// What a level shows some seconds after the start has to be there when its package is closed: the shield of a riot policeman,
// whose class is a text in his template, and a figure that hangs hidden on the helicopter of the last scene.
static void stand_for(const char* chapter, const char* save, int seconds) {
    vita::Sp01VitaSession game;
    if (!start_story(game, chapter, save)) return;
    auto pad = vita::controls(route::Pad{});
    for (int tick = 0; tick < 30 * seconds; ++tick)
        if (!game.tick_pad(pad)) throw std::runtime_error("the game stopped at tick " + std::to_string(tick));
    CHECK(take_native_export_errors().empty());
}
TEST(me_campaign_shield_of_a_riot_policeman_is_kept) { stand_for("SP05", "Mall_Ambush", 20); }
TEST(me_campaign_hidden_figure_of_the_last_scene_is_kept) { stand_for("SP09", "End_game", 20); }

// Fire the original input with the authored target link intact. A handler trace alone misses a broken timer or reload.
TEST(me_campaign_player_fail_returns_to_the_live_checkpoint) {
    const char *data = std::getenv("ME_CAMPAIGN_DATA_ROOT"), *stage = std::getenv("ME_STORY_STAGE"), *table = std::getenv("ME_STORY_TABLE");
    if (!data || !stage || !table) {
        amrtest::skip("requires ME_CAMPAIGN_DATA_ROOT, ME_STORY_STAGE and ME_STORY_TABLE");
        return;
    }
    const std::filesystem::path root(stage);
    std::ifstream input(table);
    campaign::add_chapters(input);
    struct Row { const char *chapter, *save, *level; int first, count; };
    const Row rows[] = {
        {"SP02", "Container", "Stormdrain_Std_Spt", 5005, 1},
        {"SP02", "Waterfall", "Stormdrain_StdE_Spt", 4143, 1},
        {"SP02", "Sluice_Out_RoofUp", "Stormdrain_Roof_spt", 5139, 1},
        {"SP04", "Platform_fight", "Subway_Plat_Spt", 6893, 2},
        {"SP04", "Subway_Tunnels", "Subway_Tunnel_Spt", 4967, 2},
        {"SP04", "Train_Ride", "Subway_Train_Spt", 6508, 1},
        {"SP05", "Sluice_Hw", "Mall_HW_Spt", 7928, 2},
        {"SP06", "Pursuit_chase", "Factory_Pursu_Spt", 8159, 2},
        {"SP07", "Celeste_Chase", "Boat_Chase_Spt", 3154, 1},
        {"SP08", "Sniper", "Convoy_Chase_Spt", 8212, 1},
        {"SP09", "Elevator_shaft", "Scraper_Shaft_Spt", 1836, 3},
        {"SP09", "End_game", "Scraper_Heli_Spt", 6671, 2},
    };
    int tested = 0;
    for (const auto& row : rows) {
        auto* spec = campaign::chapter_for_id(row.chapter);
        auto* cp = spec ? spec->checkpoint(row.save) : nullptr;
        if (!cp) throw std::runtime_error(row.save);
        sp01::Levels providers;
        for (size_t i = 0; i < spec->provider_count(); ++i) {
            const auto dir = root / NameTable::lower(row.chapter) / spec->provider_dir(i);
            providers.push_back(std::filesystem::exists(dir / "collision") ? dir.string() : "");
        }
        if (providers.at(cp->zone).empty()) {
            amrtest::skip("needs %s zone %d", row.chapter, int(cp->zone));
            return;
        }
        const auto& levels = spec->zones.at(cp->zone);
        MeRuntime rt;
        sp01::boot(rt, data, (root / "plain").string(), levels, "INT");
        sp01::Session game(rt);
        game.prepare(levels, root.string(), providers);
        auto& w = game.scene.world;
        std::string why = game.start().error;
        if (!why.empty() || !game.resume_checkpoint(row.save, why)) throw std::runtime_error(why);
        const auto pawn = [&] { return w.get_object(w.local_player()->controller(), "Pawn"); };
        const auto alive = [&] {
            auto* p = pawn();
            return p && w.is_live(p) && apt::property(p, "Health").as<int32_t>(PropKind::Int) > 0;
        };
        PadSample idle{};
        idle.dt = 1.f / 30;
        const auto tick = [&] { if (!game.tick(idle)) throw std::runtime_error(row.level); };
        for (int i = 0; i < 10; ++i) tick();
        for (int index = row.first; index < row.first + row.count; ++index) {
            Object* op = nullptr;
            for (auto* o : w.linker().objects())
                if (o && o->package && o->package->name() == row.level && o->export_index + 1 == index &&
                    apt::is_a(o, "SeqAct_TdPlayerFail")) op = o;
            if (!op) throw std::runtime_error(std::string(row.level) + " missing action " + std::to_string(index));
            const auto save = game.active_checkpoint();
            CHECK(alive());
            auto& k = *w.kismet();
            k.set_trace(true);
            const auto from = k.trace_lines().size();
            CHECK(k.activate_input(op, 0));
            int handlers = 0;
            for (size_t i = from; i < k.trace_lines().size(); ++i)
                handlers += k.trace_lines()[i].second.find(" handler OnTdPlayerFail ") != std::string::npos;
            k.set_trace(false);
            CHECK_EQ(handlers, 1);
            int death = -1, restart = -1;
            for (int frame = 1; frame <= 180; ++frame) {
                tick();
                if (death < 0 && !alive()) death = frame;
                if (death >= 0 && alive()) { restart = frame; break; }
            }
            std::printf("    %s %d handler %d death %d restart %d %s -> %s\n", row.level, index, handlers,
                        death, restart, save.c_str(), game.active_checkpoint().c_str());
            // OnTdPlayerFail sets a 0.2 s timer. At 30 Hz it first expires on tick 7.
            CHECK_EQ(death, 7);
            CHECK_EQ(restart, 11);
            CHECK(!save.empty() && game.active_checkpoint() == save);
            for (int i = 0; i < 10; ++i) tick();
            CHECK(alive());
            CHECK(w.event_errors().empty());
            ++tested;
        }
    }
    CHECK_EQ(tested, 19);
}

TEST(me_boat_weapon_survives_the_departure_of_the_deck) {
    const auto* stage = std::getenv("ME_STORY_STAGE");
    if (!stage || !std::getenv("ME_CAMPAIGN_DATA_ROOT") || !std::getenv("ME_STORY_TABLE") ||
        !std::filesystem::exists(std::filesystem::path(stage) / "sp07/E4/collision")) {
        amrtest::skip("needs campaign data, ME_STORY_TABLE and chapter 7 in ME_STORY_STAGE");
        return;
    }
    vita::Sp01VitaSession game;
    if (!start_story(game, "SP07", "Boat_Sniper_Interior")) return;
    auto& w = game.story().scene.world;
    // Both exports have the same object path. The chase keeps the second package after the deck leaves.
    auto* deck = flight_export(w, "Boat_Deck_Spt", 7024);
    auto* shared = flight_export(w, "Boat_Deck-Chase_Spt", 3071);
    CHECK(deck != shared && deck->path() == shared->path());
    CHECK(deck->package->released() && shared->package->released());
    CHECK(animtree_kept_mesh(w.linker(), deck));
    CHECK(animtree_kept_mesh(w.linker(), shared));
}

TEST(me_boat_opening_carries_the_player_through_the_door) {
    const auto* stage = std::getenv("ME_STORY_STAGE");
    if (!stage || !std::getenv("ME_CAMPAIGN_DATA_ROOT") || !std::getenv("ME_STORY_TABLE") ||
        !std::filesystem::exists(std::filesystem::path(stage) / "sp07/E0/collision")) {
        amrtest::skip("needs campaign data, ME_STORY_TABLE and chapter 7 in ME_STORY_STAGE");
        return;
    }
    vita::Sp01VitaSession game;
    if (!start_story(game, "SP07", "Start")) return;
    auto& w = game.story().scene.world;
    auto* rig = flight_export(w, "Boat_Cont_Spt", 828);
    auto* pawn = w.get_object(w.local_player()->controller(), "Pawn");
    for (int tick = 0; tick < 560; ++tick) {
        if (!game.tick_pad(vita::controls(route::Pad{}))) throw std::runtime_error("opening stopped");
        if (tick == 30 || tick == 150 || tick == 390) {
            const auto p = w.get_vec(pawn, "Location");
            std::printf("    tick %d pawn %.1f %.1f %.1f physics %d\n",tick,p.x,p.y,p.z,w.get_byte(pawn, "Physics"));
            CHECK(w.get_object(pawn, "Base") == rig);
            CHECK(w.get_name(pawn, "BaseBoneName") == names().make("root"));
        }
    }
    CHECK(game.story().active_checkpoint() == "Truck");
    CHECK(w.get_object(pawn, "Base") != rig);
    CHECK(w.get_vec(pawn, "Location").x < 7640);
}
