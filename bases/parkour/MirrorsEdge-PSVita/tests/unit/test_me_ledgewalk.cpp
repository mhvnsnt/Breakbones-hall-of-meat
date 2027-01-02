#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>

#include "core/actor_collision.h"
#include "core/kismet.h"
#include "core/me_runtime.h"
#include "core/me_world.h"
#include "core/movement.h"
#include "core/natives_engine.h"
#include "core/props.h"
#include "core/ue_math.h"
#include "test.h"

using namespace amr;

namespace {
Object* ledge_move(World& w, Object* pawn) {
    auto* p = w.prop_of(pawn, "Moves");
    auto* inner = p && p->pk == PropKind::Array ? prop_inner(p) : nullptr;
    if (!inner || inner->pk != PropKind::Object || prop_element_stride(inner) != sizeof(Object*))
        throw std::runtime_error("invalid TdPawn.Moves");
    ScriptArray a;
    std::memcpy(&a, pawn->props + p->offset, sizeof a);
    if (!a.data || a.num <= 30) return nullptr;
    return static_cast<Object**>(a.data)[30];
}

void check_ledgewalk(const char* data, const char* alc, int hz) {
    MeRuntime runtime;
    if (!runtime.boot(data, "INT", [](const auto&) {}, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("SP00 ledge boot failed");
    MeWorld session(runtime);
    std::string why;
    if (!session.prepare(alc, why)) throw std::runtime_error(why);
    auto& w = session.world;
    w.configure_touch_broadphase(TouchBroadphaseMode::On);
    auto& hud = session.enable_hud(MeHudLanguage::INT);
    auto& k = *w.kismet();
    k.set_trace(true);
    const auto g = session.start();
    auto* pc = g.player_controller;
    auto* pawn = g.pawn;
    CHECK(g.error.empty() && g.game && pc && pawn && g.player_input);
    if (!g.error.empty() || !g.game || !pc || !pawn || !g.player_input) return;
    auto* move = ledge_move(w, pawn);
    auto* long_ledge = w.linker().find("Tutorial_p.TheWorld.PersistentLevel.TdLedgeWalkVolume_6");
    auto* short_ledge = w.linker().find("Tutorial_p.TheWorld.PersistentLevel.TdLedgeWalkVolume_8");
    auto* cp = w.linker().find("Tutorial_p.TheWorld.PersistentLevel.TdTutorialCheckpoint_21");
    CHECK(move && long_ledge && short_ledge && cp);
    if (!move || !long_ledge || !short_ledge || !cp) return;

    auto state = [&] { return w.get_byte(pawn, "MovementState"); };
    auto controller = [&] {
        const auto* frame = w.script_state(pc);
        return frame && frame->state ? names().str(frame->state->name) : std::string();
    };
    auto pos = [&] { return w.get_vec(pawn, "Location"); };
    auto active = [&] { return w.get_object(pawn, "ActiveMovementVolume"); };
    auto pending = [&] { return w.get_bool(move, "bPendingLeavingVolume"); };
    auto challenge = [&] { return w.get_byte(g.game, "ActiveMovementChallenge"); };
    int frame = 0;
    auto play = [&](PadSample pad, int ticks = 1) {
        pad.dt = 1.f / hz;
        for (int i = 0; i < ticks; ++i) {
            hud.tick((frame+1)*1000/hz - frame*1000/hz);
            ++frame;
            if (!session.tick_pad(pad)) throw std::runtime_error("lost SP00 gameplay tick");
        }
    };
    PadSample forward, left, right, look, duck, jump;
    forward.ly = 0;
    left.lx = 0;
    right.lx = look.rx = 255;
    duck.buttons = MeL2;
    jump.buttons = MeL1;

    // Finish the intro so its delayed input lock cannot interrupt a run.
    for (int i = 0; i < 30*hz && hud.state().prompt.find("[L]") == std::string::npos; ++i) play({});
    play({}, hz/2);
    play(jump, hz/6);
    play({}, 2*hz);
    play(duck, hz/2);
    play({}, hz/3);
    CHECK(session.press_hud(MeHudKey::Select) == MeHudAction::Objectives);
    CHECK(session.press_hud(MeHudKey::Select) == MeHudAction::Resume);
    play({}, hz/2);
    CHECK(challenge() == 1);

    // Let the game place the pawn at its authored challenge start on every
    // attempt. All movement and camera changes below are Vita pad samples.
    const auto baseline = k.trace_lines().size();
    CHECK(w.event_parms(g.game, "StartMovementChallenge", [&](Function* fn, uint8_t* args) {
        auto* p = fn->find_prop(names().make("Index"));
        if (!p || p->pk != PropKind::Int) throw std::runtime_error("challenge ABI");
        const int32_t index = 34;
        std::memcpy(args + p->offset, &index, sizeof index);
    }));
    auto restart = [&] {
        CHECK(w.event(g.game, "ReStartCurrentMovementChallenge"));
        // ResetPlayer teleports the existing pawn. The previous ledge
        // must be gone even before the next Tick can call PawnUpdate.
        CHECK(!active() && state() == 1);
        const auto reset = pos();
        const auto yaw = w.get_rot(pc, "Rotation").yaw;
        play({}, hz);
        CHECK_NEAR(pos().x, reset.x, .1f);
        CHECK_NEAR(pos().y, reset.y, .1f);
        CHECK_NEAR(int16_t(w.get_rot(pc, "Rotation").yaw - yaw), 0, 1);
        CHECK(w.get_object(pc, "Pawn") == pawn && pawn_movement_info(pawn).on_floor);
        CHECK(challenge() == 34 && state() == 1 && !active());
        CHECK(w.get_object(g.game, "LastCheckPoint") != cp);
    };
    auto approach = [&](Object* volume) {
        const auto bounds = actor_shape(w, volume);
        bool grazed = false;
        for (int i = 0; i < 2*hz && state() != 30; ++i) {
            const auto body = actor_shape(w, pawn);
            if (shapes_overlap(body, bounds) && std::fabs(pos().y-bounds.location.y) > bounds.half_extent.y) {
                CHECK(!active() && state() == 1);
                grazed = true;
            }
            play(forward);
        }
        CHECK(grazed && state() == 30 && active() == volume && w.get_object(move, "Volume") == volume);
        CHECK(controller() == "PlayerLedgeWalking" && w.get_bool(move, "bUsePreciseRotation"));
        auto* node = w.get_object(move, "CurrentCustomAnimNode");
        CHECK(node && w.get_name(node, "AnimSeqName") == names().make("ledgeinto"));
        const auto entry = pos();
        const auto wall = w.get_vec(volume, "WallNormal");
        const float facing[]{wall.x, wall.y, wall.z};
        int32_t angles[3];
        vector_to_rot(facing, angles);
        auto yaw_error = [&] { return std::abs(int16_t(w.get_rot(pawn, "Rotation").yaw - angles[1])); };
        const auto initial = yaw_error();
        play(forward, hz/4);
        CHECK(yaw_error() > 0 && yaw_error() < initial && w.get_bool(move, "bUsePreciseRotation"));
        play(forward, 2*hz/3 - hz/4);
        CHECK(state() == 30 && !pending() && !w.get_bool(move, "bUsePreciseRotation"));
        if (volume == short_ledge) {
            // 0120ABC5 sweeps the correction. The projecting wall at
            // X=-8413.958 stops R30 before it can reach the spline.
            const float contact = -8413.958f + actor_shape(w, pawn).half_extent.x;
            CHECK_NEAR(pos().x, contact + .1f, .1f);
            CHECK(pos().x >= contact);
        } else CHECK_NEAR(pos().x, w.get_vec(volume, "Start").x, .1);
        CHECK_NEAR(pos().y, entry.y, .1);
        CHECK_NEAR(w.get_float(move, "StrafeSpeed"), 0, .01);
        CHECK_NEAR(yaw_error(), 0, 1);
        CHECK(int16_t(w.get_rot(pc, "Rotation").pitch) < 0);
    };
    auto leave = [&](PadSample direction) {
        CHECK(pending() && !active() && state() == 30);
        CHECK_NEAR(w.get_float(move, "Timer"), .2f - 1.f/hz, .001);
        // The tick that set bPendingLeavingVolume consumed the first dt.
        int delay = 1;
        while (state() == 30 && delay < hz) { play(direction); ++delay; }
        // Repeated binary32 subtraction leaves a positive remainder
        // after 6/12 steps. TdMove dispatches only once it reaches <= 0.
        CHECK_EQ(delay, hz/5 + 1);
        CHECK_NEAR(w.get_float(move, "Timer"), 0.f, .00001f);
        CHECK(state() == 1 && controller() == "PlayerWalking");
        play({});
        // OnTimer only selects Walking. NotifyEnteringVolume and
        // StartMove reset the old ledge's fields on the next entry.
        CHECK(!active() && state() == 1);
        CHECK(w.get_object(pawn, "PhysicsVolume") != w.get_object(move, "Volume"));
    };

    // A jump over the entry and a crouched entry cannot start move 30.
    restart();
    play(forward, 11*hz/30);
    auto running_jump = forward;
    running_jump.buttons = MeL1;
    play(running_jump, hz/10);
    CHECK(state() == 11);
    for (int i = 0; i < hz/2; ++i) {
        play(forward);
        CHECK(state() != 30 && !active());
    }
    restart();
    play(duck, 3*hz/10);
    auto low = duck;
    low.ly = 0;
    for (int i = 0; i < 2*hz && !active(); ++i) play(low);
    play(duck, 2*hz/15);
    CHECK(state() == 15 && active() == long_ledge && controller() == "PlayerWalking");
    play({}, hz/2);
    CHECK(state() == 30 && active() == long_ledge);  // latent PawnUpdate after standing

    // Approach off-axis, stop, reverse and re-enter during the leave timer.
    restart();
    auto offset = look;
    offset.rx = 198;
    play(offset, hz/15);
    play({}, hz/6);
    approach(long_ledge);
    const auto aligned = pos();
    auto partial = right;
    partial.lx = 190;  // outside the pad dead zone, below the scripted shimmy threshold
    play(partial, hz/3);
    CHECK(w.get_float(g.player_input, "aStrafe") > 0);
    CHECK_NEAR(w.get_float(move, "StrafeSpeed"), 0, .01);
    CHECK_NEAR(pos().y, aligned.y, .01);
    play(left, hz);
    CHECK_NEAR(w.get_float(move, "StrafeFactor"), -80, .01);
    play({});
    // On StaticMeshActor_150 (-8388,-2969.15,5792), 0120A8D5..0120A919
    // sets the requested tangent. 012B3158 calls 011FAAD0 and 012B3CD8
    // caps transport at TdGame #6552 GroundSpeed * #14224 SpeedModifier.
    CHECK_NEAR(w.get_float(pawn, "GroundSpeed"), 720.f, .001f);
    CHECK_NEAR(w.get_float(move, "SpeedModifier"), .1f, .0001f);
    CHECK_NEAR(pos().y - aligned.y, -72, .1);
    play({}, hz/3);
    CHECK_NEAR(w.get_vec(pawn, "Velocity").y, 0, .01);
    play(right, hz/2);
    CHECK_NEAR(w.get_float(move, "StrafeSpeed"), -80, .01);
    CHECK_NEAR(w.get_float(move, "StrafeFactor"), 80, .01);
    CHECK_NEAR(w.get_vec(pawn, "Velocity").y, 72, .01);
    for (int i = 0; i < hz && !pending(); ++i) play(right);
    CHECK(pending() && !active());
    for (int i = 0; i < hz/2; ++i) {
        play(left);
        CHECK(state() == 30);
    }
    CHECK(active() == long_ledge && !pending());
    play(look, hz/10);
    CHECK(!w.get_bool(move, "bLookAtTargetAngle"));
    play(duck, hz/3);
    CHECK(state() == 30);
    play(jump);
    CHECK(state() == 11 && w.get_byte(pawn, "Physics") == PHYS_Falling);
    CHECK_NEAR(w.get_vec(pawn, "Velocity").x, 300, .1);
    CHECK_NEAR(w.get_vec(pawn, "Velocity").z, 630.f - 1600.f / hz, .1);
    play({}, hz/5);
    CHECK(!active() && w.get_object(pawn, "PhysicsVolume") != long_ledge);
    CHECK(w.get_object(move, "Volume") == long_ledge && controller() == "PlayerWalking");

    // The short brush is reached by turning to face its near endpoint.
    auto enter_short = [&] {
        restart();
        const auto end = w.get_vec(short_ledge, "End");
        const float aim[]{end.x-pos().x, end.y-pos().y, 0};
        int32_t target[3];
        vector_to_rot(aim, target);
        for (int i = 0; i < 2*hz && int16_t(w.get_rot(pc, "Rotation").yaw) < target[1]; ++i) play(look);
        play({}, hz/5);
        approach(short_ledge);
        const auto entry = pos();
        play(right, hz/4);
        CHECK(pos().y > -2653.f && state() == 30 && active() == short_ledge);
        CHECK_NEAR(pos().y - entry.y, 72.f * (hz/4) / hz, .1f);
        CHECK_NEAR(w.get_vec(pawn, "Velocity").y, 72.f, .01f);
    };
    enter_short();
    // Once clear of the projection the pawn aligns with the spline.
    // StaticMeshActor_332 at Y=-2516 extends to within 24 UU of it.
    // Verify the obstruction and kDOP pullback on sustained right input.
    play(right, 3*hz - hz/4);
    CHECK_NEAR(pos().x, w.get_vec(short_ledge, "Start").x, .1);
    // The wall is one flat face cut in two, and the pawn's box meets both halves at the same time to the last bit. Which
    // half is named depends on the order of two equal hits, so either is right. Another wall is not: a ray at the middle
    // of each half must find the same owner, material and plane, and those of the contact.
    const auto& wall = pawn_movement_info(pawn);
    CHECK(wall.last_wall_triangle == 153912 || wall.last_wall_triangle == 153913);
    SweepHit half[2];
    for (int i = 0; i < 2; ++i) {
        const Vec3 middle = i ? Vec3{-8342.667f, -2516.f, 5720.f} : Vec3{-8321.333f, -2516.f, 5848.f};
        CHECK(movement_collision_for(pos())->line_trace({middle.x, middle.y - 10, middle.z}, {middle.x, middle.y + 10, middle.z},
                                                        {0, 0, 0}, &half[i]));
        // A line meets the hull, and the hull names one triangle for the whole face.
        CHECK(half[i].triangle == 153912 || half[i].triangle == 153913);
        CHECK(half[i].actor && half[i].actor == wall.last_wall_actor);
        CHECK(half[i].component && half[i].component == wall.last_wall_component);
        // A ray gives the face's own side, the contact is turned towards the pawn: same line, not always the same sign.
        const auto &n = half[i].normal, &c = wall.last_wall_normal;
        CHECK_NEAR(std::fabs(n.x * c.x + n.y * c.y + n.z * c.z), 1.f, 1e-6f);
        CHECK(n.x == half[0].normal.x && n.y == half[0].normal.y && n.z == half[0].normal.z);
    }
    // It is the hull of an air duct. A hull takes the material of its mesh's body, and this one names none.
    CHECK(wall.last_wall_actor == w.linker().find("Tutorial_p.TheWorld.PersistentLevel.StaticMeshActor_332"));
    CHECK(half[0].source == wall.last_wall_source && half[1].source == wall.last_wall_source);
    CHECK(component_hit_physical_material(w, half[0]) == component_hit_physical_material(w, half[1]));
    CHECK_NEAR(pos().y, -2516.f - 30.f - .1f * 72.f/hz, .01f);
    CHECK(state() == 30 && active() == short_ledge && !pending());
    CHECK(challenge() == 34 && w.get_object(g.game, "LastCheckPoint") != cp);

    // Reverse before the projection ends to leave by the open endpoint.
    enter_short();
    for (int i = 0; i < 3*hz && !pending(); ++i) play(left);
    leave(left);
    CHECK(challenge() == 34 && w.get_object(g.game, "LastCheckPoint") != cp);

    // Approach the same wall from both sides of its normal. Once sliding
    // steadily, the next tick must inherit the actual tangential velocity.
    for (int turn : {4, 3, 2}) {
        restart();
        PadSample turn_left;
        turn_left.rx = 0;
        play(turn_left, turn*hz/30);
        play({}, hz/6);
        if (turn == 3) {
            // Clear the shelf with both feet before approaching the
            // riser from below. A straight run now stays on its top.
            auto drift = forward;
            drift.lx = 104;
            play(drift, hz/3);
            // The nominal cylinder reaches the riser at -8449.56.
            // Keep the approach on the deck until the wall slide settles.
            drift.lx = 126;
            play(drift, hz - hz/3);
            CHECK_NEAR(pos().z, 5760.f + 90.f + 1.f + 2.15f, .01);
            CHECK(pos().x < -8449.56f);
        } else play(forward, hz);
        const auto before = pos();
        play(forward);
        const auto& hit = pawn_movement_info(pawn);
        const auto v = w.get_vec(pawn, "Velocity");
        CHECK(state() == 1 && hit.on_floor && hit.wall_hits && hit.last_wall_actor);
        CHECK_NEAR(hit.last_wall_normal.y, 1, .001);
        CHECK_NEAR(v.x, (pos().x - before.x)*hz, .1);
        CHECK_NEAR(v.y, 0, .1);
        CHECK(turn == 4 ? v.x < 0 : v.x > 0);
        if (turn == 3) {
            const auto body = actor_shape(w, pawn).half_extent;
            LineTraceQuery query;
            query.td_move_extent = true;
            // Locate the riser from this approach, then probe either side
            // of its lip by one 60 Hz tick of tangential travel.
            auto sweep = [&](Vec3 from, Vec3 to) {
                SweepHit out;
                CHECK(session.collision.sweep_cylinder(from, to, body.x, body.z, &out, nullptr, &query));
                return out;
            };
            const auto side = sweep(before, {before.x + 4.f, before.y, before.z});
            CHECK(side.actor && side.normal.x < -.99f);
            // Raw contacts exclude the 1 UU component pullback and
            // 2.15 UU walking clearance (00DBB04D, 012BFD2E).
            const float deck = before.z - (1.f + 2.15f);
            auto drop = [&](float offset, float lift) {
                const float x = side.location.x + offset;
                return sweep({x, before.y, before.z + lift}, {x, before.y, deck - 1.f});
            };
            const auto top = drop(.022f, 37.f);
            CHECK(top.actor == side.actor && top.normal.z > .99f);
            CHECK_NEAR(top.location.z - deck, 32.f, .01);
            // The PC's own function at these places: a box flush with the riser still meets its top.
            CHECK_NEAR(drop(0.f, 37.f).location.z - deck, 32.f, .01);
            CHECK_NEAR(drop(-.022f, 37.f).location.z, deck, .01);
            // Below the lip it starts in the hull and does not move (time 0, up).
            const auto inside = drop(.022f, 4.f);
            CHECK(inside.actor == side.actor && inside.time == 0.f && inside.normal.z > .99f);
            CHECK_NEAR(inside.location.z, before.z + 4.f, .001f);

            // Climb before steering diagonally. A bigger lateral input
            // would hide a stall at the wall with the stick held forward.
            play(forward, hz - 1);
            CHECK_NEAR(pos().z - before.z, 32.f, .01);
            CHECK(pawn_movement_info(pawn).on_floor && w.get_vec(pawn, "Velocity").x > 0.f);
            auto diagonal = forward;
            diagonal.lx = 176;
            for (int i = 0; i < 2*hz && state() == 1; ++i) play(diagonal);
            CHECK(pos().z > before.z && state() == 30 && active() == long_ledge);
        } else if (turn == 2) {
            for (int i = 0; i < 7*hz && state() == 1; ++i) play(forward);
            CHECK(state() == 30 && active() == long_ledge);
        }
    }

    // Complete the actual long traversal. CP21 must be touched in move 30
    // before the scripted release onto the walking checkpoint.
    restart();
    approach(long_ledge);
    int crossed = -1;
    for (int i = 0; i < 10*hz && !pending(); ++i) {
        play(left);
        if (crossed < 0 && w.get_object(g.game, "LastCheckPoint") == cp) {
            crossed = i;
            CHECK(shapes_overlap(actor_shape(w, pawn), actor_shape(w, cp)));
            CHECK(state() == 30 && active() == long_ledge && challenge() == 34);
            CHECK_NEAR(w.get_vec(pawn, "Velocity").y, -72, .01);
        }
    }
    CHECK(crossed > 0);
    leave(left);
    CHECK_EQ(challenge(), 18);
    const auto& lines = k.trace_lines();
    auto event = [&](const std::string& cls, int index, size_t from) {
        size_t first = lines.size();
        for (auto* e : k.events()) {
            if (!e || !e->props || names().str(e->cls->name) != cls || w.get_byte(e, "MovementChallenge") != index)
                continue;
            auto token = " event TdGame." + cls + " " + names().str(e->name) + " ";
            for (size_t i = from; i < first; ++i)
                if (lines[i].second.find(token) != std::string::npos) first = i;
        }
        return first;
    };
    const auto start = event("SeqEvt_TdMovementChallengeStarted", 34, baseline);
    const auto done = event("SeqEvt_TdMovementChallengeCompleted", 34, start+1);
    CHECK(event("SeqEvt_TdMovementChallengeStarted", 18, done+1) < lines.size());
    CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
    std::printf("SP00 LedgeWalk %d Hz CP21 after %d strafe ticks, challenge=%d\n", hz, crossed+1, challenge());
}
}  // namespace

TEST(me_ledgewalk_sp00_pad) {
    const char* data = std::getenv("ME_SP00_DATA");
    const char* alc = std::getenv("ME_SP00_ALC");
    if (!data && !alc) return;
    CHECK(data && alc);
    if (!data || !alc) return;
    for (int hz : {30, 60}) check_ledgewalk(data, alc, hz);
}
