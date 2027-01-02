#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <map>
#include <string>
#include <vector>

#include "core/actor_collision.h"
#include "core/anim.h"
#include "core/animtree.h"
#include "core/me_matinee.h"
#include "core/me_runtime.h"
#include "core/me_swing.h"
#include "core/me_world.h"
#include "core/movement.h"
#include "core/particle_source.h"
#include "core/props.h"
#include "test.h"

using namespace amr;

TEST(me_swing_arc_and_grip_projection) {
    const Vec3 grip{10, 20, 30};
    for (Vec3 direction : {Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, -1, 0}}) {
        for (float angle : {-2.4f, -1.f, 0.f, .75f, 2.4f}) {
            auto p = me_swing_position(grip, direction, 120.f, angle);
            const float dx = p.x-grip.x, dy = p.y-grip.y, dz = p.z-grip.z;
            CHECK_NEAR(dx*dx + dy*dy + dz*dz, 120*120, .01);
            // Moving along the bar must not change the angle of approach.
            p.x -= 35.f * direction.y;
            p.y += 35.f * direction.x;
            CHECK_NEAR(me_swing_angle(grip, direction, p), angle, .001);
        }
        CHECK_NEAR(me_swing_angle(grip, direction, grip), 0.f, 0.f);
    }
}

TEST(me_swing_pump_damping_and_velocity_limit) {
    for (int hz : {30, 60}) {
        const float dt = 1.f / hz;
        MeSwingArc arc{-1.f, 4.25f};
        arc.advance(dt, 4.25f, 3, true);
        CHECK_EQ(arc.angle, -1.f);
        CHECK_EQ(arc.velocity, 4.25f);
        auto pumped = arc, reverse = arc;
        arc.advance(dt, 4.25f, 0, false);
        pumped.advance(dt, 4.25f, 3, false);
        reverse.advance(dt, 4.25f, 4, false);
        CHECK_NEAR(arc.velocity, (4.25f + std::sin(1.f) * dt * 10.f) * (1.f - dt * .8f), 1.e-5);
        CHECK_NEAR(pumped.velocity - arc.velocity, 3.f * dt, 1.e-5);
        CHECK_EQ(reverse.velocity, arc.velocity);
        for (float sign : {-1.f, 1.f}) {
            MeSwingArc outward{sign, sign * 4.25f};
            outward.advance(dt, 4.25f, 0, false);
            CHECK_NEAR(outward.velocity, sign * 4.25f * std::cos(1.f), 1.e-5);
            CHECK_NEAR(outward.angle, sign + outward.velocity * dt, 1.e-5);
        }
    }
}

TEST(me_swing_precise_transfer) {
    for (int hz : {30, 60}) {
        const float dt = 1.f / hz;
        const auto v = me_swing_transfer_velocity({180, 240, -30}, 600, 0, -1200, dt);
        // Horizontal time is 0.5 s. Z must reach the target under gravity.
        CHECK_NEAR(v.x, 360, .001);
        CHECK_NEAR(v.y, 480, .001);
        CHECK_NEAR(v.z * .5f - .5f * 1200 * .25f, -30, .001);
        const auto end = me_swing_transfer_velocity({1, 0, -20}, 600, -200, -1200, dt);
        CHECK_NEAR(end.x * dt, 1, .001);
        CHECK_NEAR(end.z, -200 - 1200 * dt, .001);
        const auto above = me_swing_transfer_velocity({0, 0, 10}, 600, 0, -1200, dt);
        CHECK_NEAR(above.z, 2 * std::sqrt(12000.f), .001);
    }
}

namespace {
struct TutorialTrial {
    MeWorld& session;
    World& w;
    MeHud& hud;
    GameStartup g;
    Object* bar;
    int hz, frame = 0;

    Object* pawn() const { return w.get_object(g.player_controller, "Pawn"); }
    int move() const { return w.get_byte(pawn(), "MovementState"); }
    Vec3 pos() const { return w.get_vec(pawn(), "Location"); }
    Vec3 velocity() const { return w.get_vec(pawn(), "Velocity"); }
    Object* swing() const {
        auto* p = w.prop_of(pawn(), "Moves");
        ScriptArray a;
        if (!p || p->pk != PropKind::Array) throw std::runtime_error("missing pawn moves");
        std::memcpy(&a, pawn()->props + p->offset, sizeof a);
        if (!a.data || a.num <= 60) throw std::runtime_error("no swing move");
        return static_cast<Object**>(a.data)[60];
    }
    bool checkpoint(const char* name) const {
        const auto* cp = w.get_object(g.game, "LastCheckPoint");
        return cp && cp->name == names().make_split(name);
    }
    // The tutorial clears LastCheckPoint as it changes challenges.
    bool touching(const char* name) const {
        const auto contacts = actor_contacts(w, pawn());
        const auto target = names().make_split(name);
        for (auto* actor : contacts.touching)
            if (actor->name == target) return true;
        return false;
    }
    float gap() const {
        const auto p = pos(), origin = w.get_vec(bar, "Location"), n = w.get_vec(bar, "WallNormal");
        return (origin.x - p.x)*n.x + (origin.y - p.y)*n.y;
    }
    void hold(int frames, uint32_t buttons = 0, int ly = 128, int lx = 128, int rx = 128) {
        PadSample pad;
        pad.dt = 1.f / hz;
        pad.buttons = buttons;
        pad.ly = ly;
        pad.lx = lx;
        pad.rx = rx;
        for (int i = 0; i < frames; ++i) {
            hud.tick((frame + 1) * 1000 / hz - frame * 1000 / hz);
            ++frame;
            if (!session.tick_pad(pad)) throw std::runtime_error("SP00 gameplay stopped");
            if (!w.event_errors().empty()) throw std::runtime_error(w.event_errors().begin()->first);
            if (!w.vm().missing_natives().empty()) throw std::runtime_error(*w.vm().missing_natives().begin());
        }
    }
    void intro() {
        for (int i = 0; i < hz * 40 && hud.state().prompt.find("[L]") == std::string::npos; ++i)
            hold(1);
        CHECK(hud.state().prompt.find("[L]") != std::string::npos);
        hold(hz * 2 / 3);
        hold(hz / 6, MeL1);
        hold(hz * 13 / 6);
        hold(hz / 2, MeL2);
        hold(hz * 2 / 5);
        CHECK(session.press_hud(MeHudKey::Select) == MeHudAction::Objectives);
        CHECK(session.press_hud(MeHudKey::Select) == MeHudAction::Resume);
        hold(hz / 2);
        CHECK_EQ(w.get_byte(g.game, "ActiveMovementChallenge"), 1);
    }
    void restart(int32_t index) {
        // Use the tutorial's own respawn, locks, active checkpoints and hint.
        CHECK(w.event_parms(g.game, "StartMovementChallenge", [&](Function* fn, uint8_t* args) {
            auto* p = fn->find_prop(names().make("Index"));
            if (!p || p->pk != PropKind::Int) throw std::runtime_error("invalid challenge index");
            std::memcpy(args + p->offset, &index, sizeof index);
        }));
        CHECK(w.event(g.game, "ReStartCurrentMovementChallenge"));
    }
    void start() {
        restart(35);
        hold(hz);
        ready();
    }
    void ready() {
        for (int i = 0; i < 20 * hz && w.get_byte(g.player_controller, "bIgnoreMoveInput"); ++i) hold(1);
        hold(hz / 2);
        const int32_t index = 35;
        CHECK_EQ(w.get_byte(g.game, "ActiveMovementChallenge"), index);
        CHECK_EQ(move(), 1);
        CHECK_EQ(w.get_byte(g.player_controller, "bIgnoreMoveInput"), 0);
        auto* spawn = w.linker().find("Tutorial_p.TheWorld.PersistentLevel.TdTutorialStart_18");
        if (!spawn) throw std::runtime_error("missing tutorial start");
        const auto p = w.get_vec(spawn, "Location");
        CHECK_NEAR(pos().x, p.x, 5);
        CHECK_NEAR(pos().y, p.y, 5);

        // Matinee can turn the camera to watch the demonstration. Face
        // down the run-up again with the right stick after input unlocks.
        const int yaw = w.get_rot(spawn, "Rotation").yaw;
        const auto error = [&] { return int16_t(yaw - w.get_rot(pawn(), "Rotation").yaw); };
        for (int i = 0; i < 2 * hz && std::abs(error()) > 45; ++i) {
            const int deflection = std::abs(error()) > 300 ? 92 : 42;
            hold(1, 0, 128, 128, 128 + (error() > 0 ? deflection : -deflection));
        }
        CHECK_NEAR(error(), 0, 45);
    }
    void approach(float distance, int lx = 128, int strafe_frames = 0) {
        hold(strafe_frames ? strafe_frames : hz / 10, 0, 0, lx);
        for (int i = 0; i < hz * 4 && gap() > distance; ++i) hold(1, 0, 0);
        CHECK(gap() <= distance);
        CHECK_EQ(move(), 1);
        hold(hz / 10, MeL1, 0);
        CHECK_EQ(move(), 11);
        for (int i = 0; i < hz && move() != 60; ++i) {
            CHECK(!checkpoint("TdTutorialCheckpoint_134"));
            hold(1, 0, 0);
        }
    }

    void face(int target) {
        auto error = [&] { return int(int16_t(target - w.get_rot(g.player_controller, "Rotation").yaw)); };
        for (int i = 0; i < 2 * hz && std::abs(error()) >= 60; ++i) {
            const int deflection = std::min(123, 40 + std::abs(error()) * hz / 540);
            hold(1, 0, 128, 128, 128 + (error() > 0 ? deflection : -deflection));
        }
        CHECK_NEAR(error(), 0, 60);
    }

    void wall_turn(bool front) {
        const int k = hz / 30;
        restart(17);
        hold(5 * k);
        for (int i = 0; i < 23 * hz && w.get_byte(g.player_controller, "bIgnoreMoveInput"); ++i) hold(1);
        hold(hz);
        CHECK_EQ(w.get_byte(g.game, "ActiveMovementChallenge"), 17);
        CHECK_EQ(move(), 1);
        face(29840);
        for (int i = 0; i < 100 * k && pos().x > -7800.f; ++i) hold(1, 0, 0);
        hold(12 * k);
        face(front ? 16384 : 24000);
        hold(10 * k);
        hold((front ? 11 : 9) * k, 0, 0);
        hold(1, MeL1, 0);
        // The first physics stride can already touch the wall. Even
        // then the climb must come from Jump on this same L press.
        if (front && move() == 6) CHECK_EQ(w.get_byte(pawn(), "OldMovementState"), 11);
        else CHECK_EQ(move(), 11);
        hold((front ? 6 : 13) * k - 1, MeL1, 0);
        CHECK_EQ(move(), front ? 6 : 5);
        const auto yaw = [&] { return w.get_rot(pawn(), "Rotation").yaw; };
        int before = yaw();
        if (front) CHECK_NEAR(w.get_vec(pawn(), "Floor").y, -1.f, .01f);
        hold(k, MeR1, 0);
        if (front) CHECK_EQ(move(), 50);
        bool rotated = false, kicked = false, jumped = false, over = false, grabbed = false;
        int previous = yaw();
        // The climb ends on the near side of the platform, a few steps before the checkpoint.
        const int walk = front ? 0 : 5 * k;
        for (int i = 0; i < 55 * k + walk; ++i) {
            // She vaults onto the platform and keeps her speed. The stick held longer takes her over its far edge.
            const bool there = !front && checkpoint("TdTutorialCheckpoint_45");
            hold(1, i < 16 * k ? MeL1 : 0, i < 43 * k + walk && !there ? 0 : 128);
            if (move() == 50) {
                const auto angle = std::abs(int(int16_t(yaw() - before)));
                rotated |= angle > 7000 && angle < 24000;
                CHECK(std::abs(int(int16_t(yaw() - previous))) < 4800);
                CHECK(std::abs(int(int16_t(yaw() - w.get_rot(g.player_controller, "Rotation").yaw))) < 128);
                kicked |= velocity().y < -390.f && velocity().z > 800.f;
            }
            previous = yaw();
            jumped |= move() == 12 && checkpoint("TdTutorialCheckpoint_82");
            over |= move() == 9;
            grabbed |= move() == 14;
        }
        if (front) {
            // A vertical turn catches the nearer lip. It cannot satisfy
            // the authored wall-run jump condition at checkpoint 82.
            CHECK(rotated && kicked && grabbed);
            CHECK(!jumped && !checkpoint("TdTutorialCheckpoint_45"));
            CHECK_EQ(move(), 3);
            CHECK(std::abs(int(int16_t(yaw() - before))) > 32000);
        } else {
            CHECK(jumped && over);
            CHECK(checkpoint("TdTutorialCheckpoint_45"));
            CHECK_EQ(move(), 1);
            // StaticMeshActor_109 at (-8123.10,-2656.93,5432). TdGame
            // #6555 H=90, 00DBB07D pullback. 012BFD2E leaves her where she is from 1.9 to 2.4 above it.
            CHECK(pos().z >= 5432.f + 90.f + 1.f + 1.9f && pos().z <= 5432.f + 90.f + 1.f + 2.4f);
            // JumpToGrab and LedgeWalk both close the previous scene.
            // Neither action sets bReplaceCurrentMessage.
            CHECK(hud.state().prompt.find("vers le toit") != std::string::npos);
            // Keep the stick on the raised platform and jump at its far
            // wall. Walking into checkpoint 26 starts the following lesson.
            face(-28800);
            hold(10 * k);
            for (int i = 0; i < 2 * hz && pos().x > -8230.f; ++i) hold(1, 0, 0);
            hold(18 * k, MeL1, 0);
            hold(38 * k, 0, 0);
            hold(25 * k);
            CHECK_EQ(w.get_byte(g.game, "ActiveMovementChallenge"), 34);
            CHECK(hud.state().prompt.find("sur une corniche") != std::string::npos);
            CHECK_EQ(move(), 1);
            // StaticMeshActor_153 at (-8521.11,-2842.37,5760), same sweep.
            CHECK_NEAR(pos().z, 5760.f + 90.f + 1.f + 2.15f, .01f);
        }
    }

    // Keep the centre inside the brush on descent, even after the
    // initial strafe. At 685 the 30 Hz arc can clip only the corner.
    static constexpr float takeoff_gap = 645.f;
    bool grab(int lx) {
        approach(takeoff_gap, lx);
        CHECK_EQ(move(), 60);
        if (move() != 60) return false;
        CHECK(checkpoint("TdTutorialCheckpoint_134"));
        CHECK(w.get_object(swing(), "Volume") == bar);
        CHECK(!w.get_object(pawn(), "ActiveMovementVolume"));
        CHECK(w.get_bool(swing(), "bIsInterpolatingInto"));
        CHECK_EQ(w.get_byte(g.player_controller, "bIgnoreLookInput"), 1);
        CHECK_EQ(w.get_byte(pawn(), "Physics"), w.get_byte(swing(), "PawnPhysics"));
        CHECK_NEAR(w.get_float(swing(), "SwingVelocity"), w.get_float(swing(), "MaxSwingVelocity"), .01);
        // StartMove passes its float angle to UE3's integer Clamp(-1.2, -.7).
        // On the lower approach the input truncates to zero.
        const float incoming = me_swing_angle(w.get_vec(swing(), "SwingLocation"),
                                               w.get_vec(swing(), "SwingDirection"), pos());
        CHECK_EQ(w.get_float(swing(), "SwingAngle"), float(std::clamp(int(incoming), -1, 0)));
        // A second jump during entry is too early for HandleMoveAction.
        hold(1, MeL1, 0);
        hold(1);
        CHECK_EQ(move(), 60);
        return move() == 60;
    }

    // The clip of the catch, while it has weight.
    bool catching() {
        auto* clip = w.get_object(swing(), "CurrentCustomAnimNode");
        return clip && w.get_name(clip, "AnimSeqName") == names().make("SwingHardStart") && w.get_bool(clip, "bRelevant");
    }

    // PC: each custom clip tells the move when its weight is gone (012baa50, 0121f600, 00d1dcae), and that event ends a turn.
    // So a turn asked for while the catch still blends out is over with the catch, unless she comes through the bottom before
    // that and starts the clip of the turn. The PC did both on this bar, me_pc_oracle_sp00_bar_turn.
    void turn_during_the_catch() {
        if (!grab(128)) return;
        hold(hz / 3, 0, 0);
        CHECK(catching());
        const auto yaw = w.get_rot(pawn(), "Rotation").yaw;
        const auto initial = w.get_vec(swing(), "SwingDirection");
        hold(1, MeR1);
        bool rotating = false;
        for (int i = 0; i < hz / 5 && w.get_bool(swing(), "bIsTurning"); ++i) {
            hold(1);
            rotating |= w.get_bool(pawn(), "bIsUsingRootRotation");
        }
        CHECK(!rotating && !catching() && !w.get_bool(swing(), "bIsTurning"));
        CHECK_NEAR(w.get_vec(swing(), "SwingDirection").y, -initial.y, .01);
        for (auto* actor : {pawn(), g.player_controller})
            CHECK_NEAR(std::abs(int16_t(w.get_rot(actor, "Rotation").yaw - yaw)), 32768, 2);
    }

    void turn_and_drop() {
        if (!grab(128)) return;
        hold(hz / 2, 0, 0);
        CHECK(!catching());
        CHECK(!w.get_bool(swing(), "bIsInterpolatingInto"));
        CHECK_EQ(w.get_byte(pawn(), "MoveActionHint"), 3);
        const auto yaw = w.get_rot(pawn(), "Rotation").yaw;
        const auto initial = w.get_vec(swing(), "SwingDirection");
        hold(1, MeR1);
        CHECK(w.get_bool(swing(), "bIsTurning"));
        bool rotating = false;
        for (int i = 0; i < 4 * hz && w.get_bool(swing(), "bIsTurning"); ++i) {
            hold(1);
            rotating |= w.get_bool(pawn(), "bIsUsingRootRotation");
        }
        CHECK(rotating && !w.get_bool(pawn(), "bIsUsingRootRotation"));
        CHECK(!w.get_bool(swing(), "bIsTurning"));
        CHECK_NEAR(w.get_vec(swing(), "SwingDirection").y, -initial.y, .01);
        for (auto* actor : {pawn(), g.player_controller})
            CHECK_NEAR(std::abs(int16_t(w.get_rot(actor, "Rotation").yaw - yaw)), 32768, 2);

        // A short strafe leaves the signed SwingStrafe sequence to finish.
        // Test both playback directions and a stationary grip after release.
        hold(hz / 2);
        const auto before = w.get_vec(swing(), "SwingLocation");
        const auto axis = w.get_vec(swing(), "BarDirection");
        for (int lx : {255, 0}) {
            hold(hz / 10, 0, 128, lx);
            CHECK(w.get_bool(swing(), "bIsShimmying"));
            hold(hz * 3 / 2);
            CHECK(!w.get_bool(swing(), "bIsShimmying"));
            const auto now = w.get_vec(swing(), "SwingLocation");
            const float distance = (now.x-before.x)*axis.x + (now.y-before.y)*axis.y;
            if (lx == 255) CHECK(distance > 25 && distance < 45);
            else CHECK_NEAR(distance, 0, 2);
        }
        // Continue toward the nearer end. The grip must stop inside the
        // brush even while held, and the opposite input must still work.
        const auto bounds = actor_shape(w, bar);
        const auto offset = [&] {
            const auto c = w.get_vec(swing(), "SwingLocation");
            return (c.x - bounds.location.x)*axis.x + (c.y - bounds.location.y)*axis.y;
        };
        const float span = std::fabs(axis.x)*bounds.half_extent.x + std::fabs(axis.y)*bounds.half_extent.y;
        const int outward = offset() > 0 ? 255 : 0;
        hold(5 * hz, 0, 128, outward);
        const float edge = std::fabs(offset());
        CHECK(edge <= span && edge > span - 2.f);
        CHECK(!w.get_bool(swing(), "bIsShimmying"));
        hold(hz / 2, 0, 128, outward);
        CHECK_NEAR(std::fabs(offset()), edge, .01);
        hold(hz / 10, 0, 128, 255 - outward);
        CHECK(w.get_bool(swing(), "bIsShimmying"));
        hold(hz * 3 / 2);
        CHECK(std::fabs(offset()) < edge - 25);
        CHECK_EQ(move(), 60);
        CHECK(checkpoint("TdTutorialCheckpoint_134"));
        hold(1, MeL2);
        CHECK_EQ(move(), 2);
        CHECK_EQ(w.get_byte(g.player_controller, "bIgnoreLookInput"), 0);
        CHECK_NEAR(velocity().y, 0, .1);
        hold(hz / 4);
        CHECK_EQ(move(), 2);
        CHECK(velocity().z < 0);
        // A drop fails the challenge. Its own restart must unlock another try.
        for (int i = 0; i < 2 * hz && move() != 1; ++i) hold(1);
        hold(hz);
        ready();
        CHECK(!checkpoint("TdTutorialCheckpoint_134"));
    }

    void climb_to_roof() {
        const auto jump_left = [&] {
            hold(hz / 10, 0, 128, 0);
            hold(hz / 10, MeL1, 128, 0);
            CHECK_EQ(move(), 31);
        };
        // Continue from the actual swing catch, without restarting EMC_Climb.
        hold(3 * hz, 0, 0);
        hold(hz / 2);
        CHECK_EQ(move(), 21);
        CHECK(touching("TdTutorialCheckpoint_89"));
        CHECK(!checkpoint("TdTutorialCheckpoint_127"));
        jump_left();
        bool mounting = false;
        for (int i = 0; i < 2 * hz; ++i) {
            hold(1);
            mounting |= move() == 22;
        }
        CHECK(mounting);
        CHECK_EQ(move(), 21);
        auto* pipe = w.linker().find("Tutorial_p.TheWorld.PersistentLevel.TdLadderVolume_4");
        CHECK(pipe && volume_encompasses(w, pipe, pawn()));
        CHECK(touching("TdTutorialCheckpoint_127"));
        CHECK(checkpoint("TdTutorialCheckpoint_127"));
        CHECK_EQ(w.get_byte(g.game, "ActiveMovementChallenge"), 12);

        // The second transfer reaches the lip. Only the walk onto the
        // roof at checkpoint 17 should advance the tutorial to Turn180.
        jump_left();
        hold(2 * hz);
        CHECK_EQ(move(), 3);
        CHECK_EQ(w.get_byte(g.game, "ActiveMovementChallenge"), 12);
        hold(2 * hz / 3, 0, 0);
        CHECK_EQ(move(), 10);
        CHECK_EQ(w.get_byte(g.game, "ActiveMovementChallenge"), 12);
        hold(2 * hz);
        CHECK_EQ(move(), 1);
        CHECK(touching("TdTutorialCheckpoint_17"));
        CHECK_EQ(w.get_byte(g.game, "ActiveMovementChallenge"), 15);
    }

    void release(int lx, float threshold) {
        if (!grab(lx)) return;
        auto* m = swing();
        for (int i = 0; i < hz && w.get_float(m, "SwingAngle") < threshold; ++i) hold(1, 0, 0);
        CHECK(w.get_float(m, "SwingAngle") >= threshold);
        const auto grip = w.get_vec(m, "SwingLocation"), d = w.get_vec(m, "SwingDirection");
        const auto p = pos();
        const float dx = p.x-grip.x, dy = p.y-grip.y, dz = p.z-grip.z;
        CHECK_NEAR(std::sqrt(dx*dx+dy*dy+dz*dz), w.get_float(m, "SwingPendulumLength"), .05);
        CHECK(dx*d.x+dy*d.y > 0);
        hold(1, MeL1, 0);
        CHECK_EQ(move(), 73);
        CHECK_EQ(w.get_byte(pawn(), "Physics"), PHYS_Falling);
        CHECK_EQ(w.get_byte(g.player_controller, "bIgnoreLookInput"), 0);
        const auto v = velocity();
        const float angle = w.get_float(m, "SwingAngle");
        const float speed = w.get_float(m, "ExitVelocityModifier") *
                            std::cos(angle - w.get_float(m, "SwingAngleTimingOffset"));
        // The release press supplies the first step of flight. The swing
        // script has already installed its timed gravity modifier.
        const float gravity = w.get_float(m, "SwingExitGravityModifier");
        const float control = w.get_float(pawn(), "AccelRate") * w.get_float(pawn(), "AirControl");
        CHECK_NEAR(v.x*d.x+v.y*d.y, speed * std::cos(angle) + 2.f * control / hz, .1);
        CHECK_NEAR(v.z, speed * std::sin(angle) - 1600.f * gravity / hz, .1);
        CHECK_NEAR(w.get_float(pawn(), "GravityModifier"), gravity, .001);
        CHECK_NEAR(w.get_float(pawn(), "GravityModifierTimer"),
                   w.get_float(m, "SwingExitGravityModifierTime") - 1.f / hz, .001);
        CHECK(checkpoint("TdTutorialCheckpoint_134"));
        auto* ladder = w.linker().find("Tutorial_p.TheWorld.PersistentLevel.TdLadderVolume_5");
        if (!ladder) throw std::runtime_error("missing SP00 ladder");
        bool falling = false, reached = false;
        for (int i = 0; i < 2 * hz && !reached; ++i) {
            hold(1, 0, 0);
            falling |= move() == 2;
            reached = volume_encompasses(w, ladder, pawn()) || move() == 21 || move() == 22;
            if (move() == 1) break;
        }
        CHECK(falling && reached);
        CHECK_NEAR(w.get_float(pawn(), "GravityModifier"), 1, .001);
        bool mounting = move() == 22;
        for (int i = 0; i < hz && move() != 21; ++i) {
            hold(1, 0, 0);
            mounting |= move() == 22;
        }
        CHECK(mounting);
        CHECK_EQ(move(), 21);
        // A hard catch locks movement during the hang-start animation.
        // A low catch still has to climb into the last checkpoint.
        for (int i = 0; i < hz && w.get_byte(g.player_controller, "bIgnoreMoveInput"); ++i)
            hold(1, 0, 0);
        CHECK_EQ(w.get_byte(g.player_controller, "bIgnoreMoveInput"), 0);
        const auto start = pos();
        hold(hz / 2, 0, 0);
        CHECK(pos().z > start.z);
        // A low catch hangs below the checkpoint. Keep climbing to
        // reach it without ever leaving the ladder.
        for (int i = 0; i < 2 * hz && w.get_byte(g.game, "ActiveMovementChallenge") != 12; ++i) {
            CHECK_EQ(move(), 21);
            hold(1, 0, 0);
        }
        CHECK_EQ(w.get_byte(g.game, "ActiveMovementChallenge"), 12);
        std::printf("SP00 Swing %d Hz lx=%d grip=%.1f,%.1f angle=%.3f release=%.1f,%.1f,%.1f ladder=%d move=%d challenge=%d\n",
                    hz, lx, grip.x, grip.y, angle, v.x, v.y, v.z, reached, move(),
                    int(w.get_byte(g.game, "ActiveMovementChallenge")));
        climb_to_roof();
    }
};
}  // namespace

template<typename Run>
static void play_tutorial(Run run) {
    const char* data = std::getenv("ME_SP00_DATA");
    const char* alc = std::getenv("ME_SP00_ALC");
    if (!data && !alc) return;
    CHECK(data && alc);
    if (!data || !alc) return;
    for (int hz : {30, 60}) {
        MeRuntime runtime;
        if (!runtime.boot(data, "FRA", [](const auto&) {}, MeRuntime::Use::PrepareWorld))
            throw std::runtime_error("SP00 boot failed");
        MeWorld session(runtime);
        std::string why;
        if (!session.prepare(alc, why)) throw std::runtime_error(why);
        auto& world = session.world;
        world.configure_touch_broadphase(TouchBroadphaseMode::On);
        auto& hud = session.enable_hud(MeHudLanguage::FRA);
        const auto game = session.start();
        if (!game.error.empty() || !game.pawn) throw std::runtime_error("SP00 start failed " + game.error);
        auto* bar = world.linker().find("Tutorial_p.TheWorld.PersistentLevel.TdSwingVolume_2");
        if (!bar) throw std::runtime_error("missing SP00 bar");
        TutorialTrial test{session, world, hud, game, bar, hz};
        test.intro();
        run(test, hz, world);
    }
}

TEST(me_runner_vision_sp00_slide_at_30_and_60) {
    play_tutorial([](TutorialTrial& test, int hz, World& w) {
        auto& vision = w.vm().me_state->runner_vision;
        auto actor = [&](int n) {
            return w.linker().find("Tutorial_p.TheWorld.PersistentLevel.StaticMeshActor_" + std::to_string(n));
        };
        auto slot = [&](int n) {
            auto* o = actor(n);
            const int index = o ? vision.find(o->path()) : -1;
            if (index < 0) throw std::runtime_error("missing SP00 Runner Vision binding");
            return index;
        };
        const int hurdle = slot(320);
        const int duct[] = {slot(485), slot(422), slot(484), slot(414), slot(56), slot(426)};
        auto* addon = w.get_object(actor(484), "TdLOIAddOn");
        CHECK(w.get_bool(test.g.player_controller, "bCanSeeLOI"));
        CHECK(addon && w.get_float(addon, "DistanceSquared") == 0);
        CHECK(vision.strength(hurdle) > 0);
        CHECK_EQ(vision.strength(duct[0]), 0.f);

        // Physical run from the first prompt. Distance alone cannot turn
        // this duct on. Its six pieces use one texture and six actor slots.
        int jump = 0, rise = 0, fall = 0;
        bool jumped = false, slid = false;
        for (int i = 0; i < hz * 12; ++i) {
            const float x = test.pos().x;
            if (!jumped && x >= -940) { jumped = true; jump = hz / 5; }
            uint32_t buttons = 0;
            if (jump) { buttons = MeL1; --jump; }
            else if (x > 842 && x < 1305) buttons = MeL2;
            const float previous = vision.strength(duct[0]);
            test.hold(1, buttons, x < 1680 ? 0 : 128);
            const float value = vision.strength(duct[0]);
            for (int index : duct) CHECK_EQ(vision.strength(index), value);
            CHECK_EQ(w.get_float(addon, "ActualLOILevel"), value);
            if (value > previous) {
                ++rise;
                CHECK_NEAR(value, std::min(1.f, previous + 1.f / hz), .00001);
                CHECK(w.get_bool(addon, "bIsKismetActivated"));
            } else if (value < previous) {
                ++fall;
                CHECK_NEAR(value, std::max(0.f, previous - 4.f / hz), .00001);
                CHECK(!w.get_bool(addon, "bIsKismetActivated"));
            }
            if (test.move() == 16 && x < 1200) {
                slid = true;
                CHECK_NEAR(value, 1.f, .00001);
                CHECK_EQ(vision.strength(hurdle), 0.f);
            }
            if (fall && !value) break;
        }
        CHECK(slid && rise >= hz && rise <= hz + 1);
        CHECK(fall >= hz / 4 && fall <= hz / 4 + 1);
        CHECK_EQ(vision.strength(duct[0]), 0.f);
        CHECK_EQ(w.get_byte(test.g.game, "ActiveMovementChallenge"), 3);

        // A proximity request on one D1 member reaches the whole named
        // group but leaves E1 alone. No Kismet hold on this path.
        auto* member = w.get_object(actor(1593), "TdLOIAddOn");
        const int from = slot(1593), to = slot(1597), separate = slot(175);
        CHECK(member && w.event(member, "ActivateLOI"));
        test.hold(hz / 2);
        CHECK_NEAR(vision.strength(from), .5f, .00001);
        CHECK_EQ(vision.strength(from), vision.strength(to));
        CHECK_EQ(vision.strength(separate), 0.f);
        CHECK(!w.get_bool(member, "bIsKismetActivated"));
        test.hold(hz);
        CHECK_EQ(vision.strength(to), 0.f);
    });
}

TEST(me_parkour_sp00_wall_turn_and_jump_to_grab) {
    for (bool front : {true, false})
        play_tutorial([&](TutorialTrial& test, int, World&) { test.wall_turn(front); });
}

// The place of a joint below the root as the clips of the package put it, for the angle of her body (01213950). Before the bar
// and behind it one clip takes a share that grows with the angle. The rest goes to the clips under the bar, which a
// crossfader holds at fixed shares (00CEE0D0).
struct SwingClips {
    World& w;
    AnimTreeRuntime& tree;
    struct Clip { const AnimSequence* sequence = nullptr; std::vector<std::string> tracks; };
    struct Mix {
        Vec3 pos{};
        Quat rot{0, 0, 0, 0};
        void add(const Vec3& p, const Quat& q, float share) {
            const float s = rot.x * q.x + rot.y * q.y + rot.z * q.z + rot.w * q.w < 0.f ? -share : share;
            rot = {rot.x + s * q.x, rot.y + s * q.y, rot.z + s * q.z, rot.w + s * q.w};
            pos = {pos.x + share * p.x, pos.y + share * p.y, pos.z + share * p.z};
        }
        Quat turn() const {
            const float n = std::sqrt(rot.x * rot.x + rot.y * rot.y + rot.z * rot.z + rot.w * rot.w);
            return {rot.x / n, rot.y / n, rot.z / n, rot.w / n};
        }
    };
    std::map<Object*, Clip> loaded;
    apt::Value limbs;
    const Clip& clip(Object* sequence) {
        auto& c = loaded[sequence];
        if (c.sequence) return c;
        std::string why;
        c.sequence = animtree_cached_sequence(w.linker(), sequence, why);
        if (!c.sequence) throw std::runtime_error("swing clip: " + why);
        const auto bones = apt::property(sequence->outer, "TrackBoneNames");
        for (int i = 0; i < bones.array().num; ++i) c.tracks.push_back(names().str(bones.element(i).as<Name>(PropKind::Name)));
        return c;
    }
    std::vector<std::pair<Object*, float>> shares(float angle) {
        const auto child = [](Object* node, int i) {
            return apt::property(node, "Children").element(i).field("Anim").as<Object*>(PropKind::Object);
        };
        const float turned = std::clamp(angle * 2.f / 3.14159265f, -1.f, 1.f);
        for (auto* node : tree.nodes()) {
            if (node->cls->name != names().make("TdAnimNodeSwing") || tree.node_weight(node) < .999f) continue;
            auto* const mask = child(node, 1);  // takes other bones than those of the limbs from its second clip
            auto* const middle = child(mask, 0);
            if (middle->cls->name != names().make("AnimNodeCrossfader"))
                throw std::runtime_error("the bar has no crossfader");
            limbs = apt::property(mask, "Child2PerBoneWeight");
            const float second = w.get_float(middle, "Child2Weight");
            const std::vector<std::pair<Object*, float>> mix = {{child(node, 0), std::max(turned, 0.f)},
                                                                {child(node, 2), std::max(-turned, 0.f)},
                                                                {child(middle, 0), 1.f - second},
                                                                {child(middle, 1), second}};
            const char* const clips[] = {"swingposefronttop", "swingposebacktop", "swingposefronttop", "swingposebackstraight"};
            for (size_t i = 0; i < mix.size(); ++i)
                if (w.get_name(mix[i].first, "AnimSeqName") != names().make(clips[i]))
                    throw std::runtime_error("the bar plays other clips");
            return mix;
        }
        throw std::runtime_error("the bar has no pose of its own");
    }
    Vec3 place(const char* name, float angle) {
        const auto mix = shares(angle);
        const auto& bones = tree.mesh()->bones;
        Vec3 at{};
        const auto find = [&](const std::string& n) {
            return size_t(std::find_if(bones.begin(), bones.end(), [&](const auto& b) { return b.name == n; }) - bones.begin());
        };
        for (size_t b = find(name); b; b = size_t(bones[b].parent)) {
            if (limbs.element(int(b)).as<float>(PropKind::Float) != 0.f) throw std::runtime_error("a masked bone");
            Mix whole, under;  // the mask makes one pose of the two clips under the bar before the angle mixes it
            for (size_t i = 0; i < mix.size(); ++i) {
                const auto& [node, share] = mix[i];
                const auto& c = clip(w.get_object(node, "AnimSeq"));
                const size_t t = size_t(std::find(c.tracks.begin(), c.tracks.end(), bones[b].name) - c.tracks.begin());
                Vec3 p = bones[b].ref.pos;
                Quat q = bones[b].ref.rot;
                if (t < c.tracks.size())
                    sample_track(c.sequence->tracks[t], w.get_float(node, "CurrentTime"), c.sequence->length,
                                 w.get_bool(node, "bLooping"), &p, &q, c.sequence->basis(1));
                (i < 2 ? whole : under).add(p, q, share);
            }
            whole.add(under.pos, under.turn(), 1.f - mix[0].second - mix[1].second);
            at = quat_rotate(whole.turn(), at);
            at = {at.x + whole.pos.x, at.y + whole.pos.y, at.z + whole.pos.z};
        }
        return at;
    }
};

TEST(me_swing_sp00_first_person_bar_pivot) {
    play_tutorial([](TutorialTrial& test, int hz, World& w) {
        test.start();
        if (!test.grab(128)) return;
        auto* pawn = test.pawn();
        auto* mesh = w.get_object(pawn, "Mesh1p");
        auto* tree = animtree_runtime(w, mesh);
        auto* swing = w.get_object(pawn, "SwingControl1p");
        auto* root = w.get_object(pawn, "RootControl1p");
        if (!tree || !swing || !root) throw std::runtime_error("missing SP00 swing controls");
        CHECK(w.get_object(swing, "NextControl") == root);
        CHECK_NEAR(tree->mesh()->mesh_origin.y, 94.f, .001f);
        const auto joint = [&](const char* name, int space = 0) {
            Vec3 v{};
            if (!tree->bone_transform(names().make(name), space, &v, nullptr)) throw std::runtime_error(name);
            return v;
        };
        SwingClips clips{w, *tree};
        bool forward = false, backward = false;
        for (int i = 0; i < 2 * hz; ++i) {
            test.hold(1, 0, 0);
            CHECK_EQ(test.move(), 60);
            const float a = w.get_float(test.swing(), "SwingAngle");
            const auto t = w.get_vec(swing, "BoneTranslation");
            CHECK_NEAR(t.x, 94.f * std::sin(a), .01f);
            CHECK_NEAR(t.y, 0.f, .001f);
            CHECK_NEAR(t.z, 94.f * (1.f - std::cos(a)), .01f);

            // AT_C1P maps mesh +Y to down and +Z to forward. Undo the
            // 94-unit pivot in actor space, then rotate the authored grip
            // offset (0,-50,-32) in the new bone frame, including entry.
            const float weight = w.get_float(swing, "ControlStrength");
            const float grip_weight = w.get_float(root, "ControlStrength");
            Quat q{};
            CHECK(tree->bone_transform(names().make("root"), 1, nullptr, &q));
            const auto grip_offset = quat_rotate(q, {0, -50, -32});
            const auto p = joint("root", 1);
            CHECK_NEAR(p.x, 0.f, .01f);
            CHECK_NEAR(p.y, -weight * t.z + grip_weight * grip_offset.y, .01f);
            CHECK_NEAR(p.z, weight * t.x + grip_weight * grip_offset.z, .01f);
            if (i < hz / 2) continue;  // Let SwingHardStart finish.
            CHECK_NEAR(weight, 1.f, .001f);
            CHECK_NEAR(grip_weight, 1.f, .001f);
            forward |= a > 1.2f;
            backward |= a < -.6f;

            // TdSwingVolume_2 runs along X. The hand bones are at the
            // wrists, so measure their radius about the bar, not fingertip contact.
            const auto grip = w.get_vec(test.swing(), "SwingLocation");
            const auto radius = [&](Vec3 v) { return std::hypot(v.y - grip.y, v.z - grip.z); };
            const auto left = joint("LeftHand"), right = joint("RightHand"), eye = joint("EyeJoint");
            CHECK(left.x > grip.x + 20.f && right.x < grip.x - 20.f);
            Vec3 from{};
            Quat turn{};
            CHECK(tree->bone_transform(names().make("root"), 1, &from, &turn));
            for (const char* hand : {"LeftHand", "RightHand", "LeftFoot", "RightFoot"}) {
                const auto at = quat_rotate(turn, clips.place(hand, a)), ours = joint(hand, 1);
                const float off = std::hypot(std::hypot(ours.x - from.x - at.x, ours.y - from.y - at.y), ours.z - from.z - at.z);
                if (i % 8 == 0)
                    std::printf("    angle %.2f %s radius %.2f, %.3f from the clip\n", double(a), hand,
                                double(radius(joint(hand))), double(off));
                CHECK(off < .1f);
            }
            CHECK_NEAR(eye.x, grip.x, .1f);
            CHECK_NEAR(radius(eye), 48.f, 1.f);
            PlayerCameraPOV view;
            std::string why;
            if (!test.session.player_view(view, why)) throw std::runtime_error(why);
            CHECK_NEAR(view.location.x, eye.x, .01f);
            CHECK_NEAR(view.location.y, eye.y, .01f);
            CHECK_NEAR(view.location.z, eye.z, .01f);
        }
        CHECK(forward && backward);

        // A quarter turn of Mesh1p maps the actor's forward offset to
        // mesh X. A zero-duration target must snap on this same tick.
        w.set_rot(mesh, "Rotation", {0, 16384, 0});
        w.set_float(swing, "ControlStrength", 0.f);
        tree->tick(0.f);
        CHECK_EQ(w.get_float(swing, "ControlStrength"), 1.f);
        CHECK_NEAR(joint("root", 1).x, w.get_vec(swing, "BoneTranslation").x, .01f);

        // The grip fades independently, even if the next move switches spaces.
        CHECK(tree->set_control_strength(swing, 0.f, 0.f));
        CHECK(tree->set_control_strength(root, 0.f, .1f));
        tree->tick(.05f);
        CHECK_NEAR(w.get_float(root, "ControlStrength"), .5f, .001f);
        const auto half = joint("root", 1);
        CHECK_NEAR(std::hypot(half.y, half.z), .5f * std::hypot(50.f, 32.f), .01f);
        w.set_byte(root, "BoneTranslationSpace", 1);
        tree->tick(.05f);
        CHECK_EQ(w.get_float(root, "ControlStrength"), 0.f);
        CHECK_EQ(w.get_float(root, "BlendTimeToGo"), 0.f);
    });
}

TEST(me_swing_sp00_vita_pad) {
    play_tutorial([](TutorialTrial& test, int hz, World& world) {
        test.start();
        test.turn_during_the_catch();
        test.start();
        test.turn_and_drop();
        test.release(0, .42f);
        test.start();
        test.release(255, .72f);
        test.start();
        // Jump before reaching the run-up. The bar is out of reach.
        test.approach(1100);
        CHECK(test.move() != 60);
        CHECK(!test.checkpoint("TdTutorialCheckpoint_134"));
        test.start();
        // Same takeoff as a successful run, beyond the end of the bar.
        test.approach(TutorialTrial::takeoff_gap, 0, hz * 28 / 30);
        CHECK(test.move() != 60);
        CHECK(!test.checkpoint("TdTutorialCheckpoint_134"));
        CHECK(!world.get_object(test.pawn(), "ActiveMovementVolume"));
    });
}
