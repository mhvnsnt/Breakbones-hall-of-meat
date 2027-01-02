#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/animtree.h"
#include "core/me_sp01.h"
#include "core/movement.h"
#include "core/props.h"
#include "test.h"

using namespace amr;

namespace {
// Observe the clips contributing to the first-person pose. The movement
// factor alone cannot tell whether the cooked tree still shows a left lean.
struct BalanceView {
    Object* mesh = nullptr;
    std::vector<AnimLeaf> leaves;

    BalanceView(World& w, Object* pawn) {
        auto* p = w.prop_of(pawn, "Mesh1p");
        if (!p || p->pk != PropKind::Component) throw std::runtime_error("missing Mesh1p");
        std::memcpy(&mesh, pawn->props + p->offset, sizeof mesh);
        animtree_set_trace_options(false, 1);
        animtree_set_frame_observer([this](const AnimFrameTrace& trace) {
            if (trace.component == mesh) leaves = trace.leaves;
        });
    }

    ~BalanceView() {
        animtree_set_frame_observer({});
        animtree_set_trace_options(false, 10);
    }

    float weight(const char* name) const {
        for (const auto& leaf : leaves)
            if (leaf.sequence == name) return leaf.weight;
        return 0.f;
    }
};

Object* balance_move(World& w, Object* pawn) {
    auto* p = w.prop_of(pawn, "Moves");
    auto* inner = p && p->pk == PropKind::Array ? prop_inner(p) : nullptr;
    if (!inner || inner->pk != PropKind::Object || prop_element_stride(inner) != sizeof(Object*))
        throw std::runtime_error("invalid TdPawn.Moves");
    ScriptArray a;
    std::memcpy(&a, pawn->props + p->offset, sizeof a);
    if (!a.data || a.num <= 29) throw std::runtime_error("missing TdMove_Balance");
    return static_cast<Object**>(a.data)[29];
}

void play_balance(int hz, bool fall) {
    const char* data = std::getenv("ME_SIM_PERF_PACK");
    const char* alc = std::getenv("ME_SIM_PERF_ALC");
    if (!data && !alc) return;
    if (!data || !alc) throw std::runtime_error("SP00 requires ME_SIM_PERF_PACK and ME_SIM_PERF_ALC");
    MeRuntime runtime;
    if (!runtime.boot(data, "FRA", [](const auto&) {}, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("SP00 boot failed");
    MeProfile profile = default_me_profile();
    MeWorld session(runtime);
    std::string why;
    if (!session.prepare(alc, why)) throw std::runtime_error(why);
    auto& w = session.world;
    w.configure_touch_broadphase(TouchBroadphaseMode::On);
    auto& hud = session.enable_hud(MeHudLanguage::FRA);
    hud.bind_profile(&profile);
    hud.set_resume_only(false);
    const auto game = session.start();
    if (!game.pawn || !game.error.empty()) throw std::runtime_error("SP00 start failed " + game.error);
    auto* pc = game.player_controller;
    auto pawn = [&] { return w.get_object(pc, "Pawn"); };
    auto pos = [&] { return w.get_vec(pawn(), "Location"); };
    auto track = [&] { return w.get_byte(game.game, "ActiveMovementChallenge"); };
    auto state = [&] { return w.get_byte(pawn(), "MovementState"); };
    auto locked = [&] { return w.get_byte(pc, "bIgnoreMoveInput") != 0; };
    int frame = 0;
    auto hold = [&](int count, uint32_t buttons = 0, int ly = 128, int lx = 128, int rx = 128) {
        PadSample pad;
        pad.dt = 1.f / hz;
        pad.buttons = buttons;
        pad.ly = ly;
        pad.lx = lx;
        pad.rx = rx;
        for (int i = 0; i < count; ++i) {
            hud.tick((frame + 1) * 1000 / hz - frame * 1000 / hz);
            ++frame;
            if (!session.tick_pad(pad)) throw std::runtime_error("SP00 playback stopped");
            if (!w.event_errors().empty()) throw std::runtime_error(w.event_errors().begin()->first);
            if (!w.vm().missing_natives().empty()) throw std::runtime_error(*w.vm().missing_natives().begin());
        }
    };
    auto until = [&](const char* goal, int limit, auto reached, int ly = 0, int lx = 128) {
        for (int i = 0; i < limit && !reached(); ++i) hold(1, 0, ly, lx);
        if (!reached()) throw std::runtime_error(std::string("SP00 missed ") + goal + " at " + std::to_string(hz));
    };

    // Let the intro release its input locks. The door is the only fixture
    // restart. Every subsequent move, fall and respawn comes from tick_pad.
    until("intro", hz*40, [&] { return hud.state().prompt.find("[L]") != std::string::npos; }, 128);
    hold(hz*2/3);
    hold(hz/6, MeL1);
    hold(hz*13/6);
    hold(hz/2, MeL2);
    hold(hz*2/5);
    CHECK(session.press_hud(MeHudKey::Select) == MeHudAction::Objectives);
    CHECK(session.press_hud(MeHudKey::Select) == MeHudAction::Resume);
    hold(hz/2);
    CHECK_EQ(track(), 1);
    CHECK(w.event_parms(game.game, "StartMovementChallenge", [](Function* fn, uint8_t* args) {
        auto* p = fn->find_prop(names().make("Index"));
        if (!p || p->pk != PropKind::Int) throw std::runtime_error("invalid challenge index");
        const int32_t door = 9;
        std::memcpy(args + p->offset, &door, sizeof door);
    }));
    CHECK(w.event(game.game, "ReStartCurrentMovementChallenge"));
    hold(hz);
    CHECK_EQ(track(), 9);
    hold(hz*2/3, 0, 0);
    hold(hz*8/30, MeSquare, 0);
    until("beam demo", hz*6, locked);
    until("beam controls", hz*10, [&] { return !locked(); });
    CHECK_EQ(track(), 10);
    until("beam approach", hz*2, [&] { return pos().x <= -5680; }, 0, fall || hz == 30 ? 165 : 155);
    until("balance", hz, [&] { return state() == 29; });
    auto* move = balance_move(w, pawn());
    auto factor = [&] { return w.get_float(move, "BalanceFactor"); };
    auto danger = [&] { return w.get_bool(move, "bIsInDangerMode"); };
    auto fallen = [&] { return w.get_bool(move, "bHasFallen"); };
    auto* beam = w.get_object(move, "Volume");
    CHECK(beam && w.get_object(pawn(), "ActiveMovementVolume") == beam);

    if (fall) {
        // Enter off centre. Catch a lean, then deliberately overcorrect
        // and hold it through the second, independent counter window.
        BalanceView view(w, pawn());
        auto roll = [&] {
            PlayerCameraPOV camera;
            if (!session.player_view(camera, why)) throw std::runtime_error(why);
            return int16_t(camera.rotation.roll);
        };
        hold(hz*2/5, 0, 0);
        CHECK_EQ(state(), 29);
        CHECK(view.weight("walkbalancefwd") > .5f);
        CHECK(!view.weight("walkbalancelosebalanceleft") && !view.weight("walkbalancelosebalanceright"));
        const int first = hz == 30 ? 0 : 255;
        until("first lean", hz, danger, 0, first);
        CHECK_EQ(factor(), first ? 1.f : -1.f);
        CHECK_EQ(w.get_float(move, "CounterTimer"), 0.f);
        CHECK(view.weight(first ? "walkbalancefwdleanright" : "walkbalancefwdleanleft") > .05f);
        hold(hz/3, 0, 0, first);
        CHECK(view.weight(first ? "walkbalancelosebalanceright" : "walkbalancelosebalanceleft") > .5f);
        CHECK(roll() * factor() > 0);
        until("recovery", hz/3, [&] { return !danger(); }, 0, 255 - first);
        CHECK(!fallen() && std::fabs(factor()) <= .9f);
        until("opposite lean", hz, danger, 0, 255 - first);
        CHECK_EQ(factor(), first ? -1.f : 1.f);
        CHECK_EQ(w.get_float(move, "CounterTimer"), 0.f);
        const float window = w.get_float(move, "TimeToCounter");
        hold(hz/2, 0, 0, 255 - first);
        CHECK(!fallen() && roll() * factor() > 0);
        CHECK(view.weight(first ? "walkbalancelosebalanceleft" : "walkbalancelosebalanceright") > .5f);
        until("fall animation", hz*2, fallen, 0, 255 - first);
        const float counter = w.get_float(move, "CounterTimer");
        CHECK(counter > window && counter <= window + 1.f/hz + .00001f);
        CHECK(w.get_bool(pawn(), "bIsUsingRootMotion"));
        const auto start = pos();
        until("GoIntoFalling", hz*2, [&] { return state() == 2; }, 128);
        CHECK_EQ(w.get_byte(pawn(), "Physics"), PHYS_Falling);
        CHECK((pos().y - start.y) * factor() < 0.f);
        until("death", hz*3, [&] { return state() == 72; }, 128);
        // StopMove leaves its spline on the inactive move. Only the pawn's
        // live volume references should be cleared.
        CHECK(!w.get_object(pawn(), "ActiveMovementVolume"));
        CHECK(w.get_object(pawn(), "PhysicsVolume") != beam);
        CHECK(w.get_object(move, "Volume") == beam);
        until("respawn", hz*3, [&] { return state() == 1 && pos().x > -5300; }, 128);
        CHECK_EQ(track(), 10);
        until("retry demo", hz, locked, 128);
        until("retry controls", hz*10, [&] { return !locked(); }, 128);
        until("retry approach", hz*3, [&] { return pos().x <= -5680; }, 0, 143);
        until("retry balance", hz, [&] { return state() == 29; });
        move = balance_move(w, pawn());
        // StartMove seeds the lean from the transverse heading (up to 0.2).
        CHECK(!fallen() && !danger() && std::fabs(factor()) <= .2f);
        CHECK(w.get_object(pawn(), "ActiveMovementVolume") == beam);
        CHECK(w.get_object(move, "Volume") == beam);
    }

    // A ten Hz stick correction with a small bias in either direction.
    const int drift = hz == 30 ? -5 : 5;
    for (int i = 0; i < 60 && state() == 29; ++i) {
        const int lx = std::clamp(128 + drift - int(std::lround(90 * factor())), 0, 255);
        hold(hz/10, 0, 0, lx);
    }
    CHECK(!fallen() && !danger());
    CHECK_EQ(state(), 1);
    CHECK(pos().x < -6800 && pos().z > 4350);
    CHECK(!w.get_object(pawn(), "ActiveMovementVolume"));
    CHECK(w.get_object(pawn(), "PhysicsVolume") != beam);
    CHECK(w.get_object(move, "Volume") == beam);
    until("beam exit", hz, [&] { return pos().x <= -6900; });
    if (fall) return;

    until("wall approach", hz*3, [&] { return pos().x <= -7460; }, 0, 100);
    CHECK_EQ(track(), 11);
    auto* top = w.linker().find("Tutorial_p.TheWorld.PersistentLevel.TdTutorialCheckpoint_24");
    bool jump = false, vertical = false, lip = false;
    for (int i = 0; i < hz*3 && pos().x > -7740; ++i) {
        hold(1, i < hz/2 ? MeL1 : 0, 0);
        if (state() == 11) jump = true;
        if (jump && state() == 6 && w.get_byte(pawn(), "Physics") == 13) vertical = true;
        // 011F4E39 uses TdPhysicsMove's 160-unit down trace. The simple
        // body at 4576 returns a one-unit pullback at 00DBB00E.
        if (vertical && state() == 9 && std::fabs(w.get_vec(pawn(), "MoveLedgeLocation").z - 4577.f) < .1f)
            lip = true;
    }
    CHECK(lip && top && w.get_object(game.game, "LastCheckPoint") == top);
    for (int i = 0; i < hz && int16_t(w.get_rot(pc, "Rotation").yaw) > 16750; ++i) hold(1, 0, 0, 128, 0);
    until("bar challenge", hz*2, [&] { return track() == 35; });
    until("bar demo", hz, locked);
    until("bar controls", hz*25, [&] { return !locked(); }, 128);
    // The trigger also spans the space underneath the ramp.
    until("upper roof", hz, [&] { return pos().y >= -5026; });
    CHECK_EQ(track(), 35);
    CHECK_EQ(state(), 1);
    // StaticMeshActor_271 box at (-7800.10,-5025.94,4720.001).
    // TdGame #6555 H=90. 00DBB04D..7D backs the 37 UU sweep up by 1
    // before 012BFC73..012BFD2E leaves 2.15 above that contact.
    CHECK_NEAR(pos().z, 4720.001f + 90.f + 1.f + 2.15f, .01f);
}
}  // namespace

TEST(me_balance_sp00_door_to_roof) {
    for (int hz : {30, 60}) play_balance(hz, false);
}

TEST(me_balance_sp00_counter_fall_and_retry) {
    for (int hz : {30, 60}) play_balance(hz, true);
}
