#include <cmath>
#include <cstdlib>
#include <stdexcept>
#include <string>

#include "core/actor_collision.h"
#include "core/me_sp01.h"
#include "test.h"

using namespace amr;

namespace {
// The playtest logs camera samples and movement transitions, not a pad
// recording. Drive the real bindings and compare pawn and eye separately.
struct Rooftop {
    MeWorld& session;
    World& w;
    MeHud& hud;
    GameStartup g;
    int frame = 0;

    int move() const { return w.get_byte(g.pawn, "MovementState"); }
    int track() const { return w.get_byte(g.game, "ActiveMovementChallenge"); }
    int lock() const { return w.get_byte(g.player_controller, "bIgnoreMoveInput"); }
    Vec3 pos() const { return w.get_vec(g.pawn, "Location"); }
    Vec3 eye() const {
        PlayerCameraPOV pov;
        std::string why;
        if (!session.player_view(pov, why)) throw std::runtime_error(why);
        return pov.location;
    }
    void hold(int count, uint32_t buttons = 0, int ly = 128, int lx = 128) {
        PadSample pad;
        pad.dt = 1.f / 30;
        pad.buttons = buttons;
        pad.ly = ly;
        pad.lx = lx;
        for (int i = 0; i < count; ++i) {
            hud.tick(++frame % 3 ? 33 : 34);
            if (!session.tick_pad(pad)) throw std::runtime_error("SP00 gameplay stopped");
        }
    }
    // Reproduce the original session even with the intro now protected.
    // Disable only the two authored handlers the old dispatcher skipped.
    void replay_unlocked_intro() {
        for (const char* action : {"SeqAct_TdDisablePlayerInput_5", "SeqAct_TdEnablePlayerInput_1"}) {
            auto* op = w.linker().find(std::string("Tutorial_p.TheWorld.PersistentLevel.Main_Sequence.") + action);
            if (!op || !w.get_bool(op, "bCallHandler")) throw std::runtime_error("missing SP00 input action");
            w.set_bool(op, "bCallHandler", false);
        }
    }
    void objectives() {
        CHECK(hud.state().prompt.find("[SELECT]") != std::string::npos);
        CHECK(session.press_hud(MeHudKey::Select) == MeHudAction::Objectives);
        CHECK_EQ(track(), 0);
        CHECK(session.press_hud(MeHudKey::Select) == MeHudAction::Resume);
        CHECK(hud.state().menu == MeHudMenu::None);
        hold(24);
        CHECK_EQ(track(), 1);
        CHECK_EQ(lock(), 0);
    }
    void checkpoint() {
        CHECK(session.press_hud(MeHudKey::Start) == MeHudAction::Pause);
        session.press_hud(MeHudKey::Down);
        CHECK(session.press_hud(MeHudKey::Cross) == MeHudAction::LastCheckpoint);
        CHECK(hud.state().menu == MeHudMenu::None);
        hold(30);
        CHECK_EQ(track(), 1);
        CHECK_EQ(move(), 1);
        CHECK_EQ(lock(), 0);
        CHECK_NEAR(pos().x, -3332.3f, 2);
        const auto view = eye();
        CHECK_NEAR(view.x, -3323, 10);
        CHECK_NEAR(view.y, -7915, 5);
        CHECK_NEAR(view.z, 5915, 5);
    }
};

template<class Run>
void on_roof(Run run) {
    const char* data = std::getenv("ME_SIM_PERF_PACK");
    const char* alc = std::getenv("ME_SIM_PERF_ALC");
    if (!data && !alc) return;
    if (!data || !alc) throw std::runtime_error("SP00 requires both ME_SIM_PERF_PACK and ME_SIM_PERF_ALC");
    MeRuntime runtime;
    if (!runtime.boot(data, "FRA", [](const auto&) {}, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("SP00 boot failed");
    MeProfile profile;
    MeWorld session(runtime);
    std::string why;
    if (!session.prepare(alc, why)) throw std::runtime_error(why);
    auto& w = session.world;
    w.configure_touch_broadphase(TouchBroadphaseMode::On);
    auto& hud = session.enable_hud(MeHudLanguage::FRA);
    hud.bind_profile(&profile);
    hud.set_resume_only(false);
    Rooftop roof{session, w, hud, session.start()};
    if (!roof.g.error.empty() || !roof.g.pawn) throw std::runtime_error("SP00 start " + roof.g.error);
    run(roof);
    CHECK(w.event_errors().empty());
    CHECK(w.vm().missing_natives().empty());
}

TEST(test_me_stuck_playtest2_respawn_and_last_checkpoint) {
    on_roof([](Rooftop& r) {
        r.replay_unlocked_intro();
        auto until = [&](int frame, uint32_t buttons = 0, int ly = 128) {
            r.hold(frame - r.frame, buttons, ly);
        };
        // Start the run 17 ticks sooner with the PC sprint ramp. This
        // reaches the recorded airborne sample instead of the takeoff roof.
        until(221);
        until(329, 0, 0);
        until(339, MeL1, 0);
        until(409, 0, 0);
        until(416, MeL1, 0);
        until(431, 0, 0);
        CHECK_EQ(r.move(), 2);
        // Seed the last observed falling sample before the gap. The stick
        // heading between the two jumps was not recorded on the device.
        r.w.set_vec(r.g.pawn, "Location", {-504, -7876, 5974});
        r.w.set_vec(r.g.pawn, "Velocity", {122, 17, -540});
        // A neutral stick now grabs the lower lip. Pull back for 100 ms
        // to miss it and keep the fall coincident with ButtonWalkThrough.
        until(434, 0, 255);
        // The chain of the script runs to its end in the tick of the touch.
        until(451);
        CHECK_EQ(r.track(), 0);
        CHECK_EQ(r.lock(), 0);
        until(452);
        CHECK_EQ(r.track(), 36);
        CHECK_EQ(r.move(), 2);
        CHECK(r.lock());
        until(459);
        CHECK_EQ(r.move(), 72);
        // The fall pose puts EyeJoint behind the pawn. Keep the original
        // path and respawn coordinates separate from the animated view.
        CHECK_NEAR(r.pos().x, -416, 2);
        CHECK_NEAR(r.eye().x, -426, 6);
        until(512);
        CHECK_EQ(r.move(), 1);
        CHECK_NEAR(r.pos().x, -4814, 2);
        // The standing view: 9 units before the pawn, 64 above, as in checkpoint().
        CHECK_NEAR(r.eye().x, -4805, 3);
        CHECK_NEAR(r.eye().z, 5917, 3);
        until(611, 0, 0);
        CHECK(r.lock());
        CHECK(r.hud.state().prompt.find("[L]") != std::string::npos);
        until(619, MeL1);
        until(745);
        until(751, MeL1);
        until(793);
        CHECK(r.hud.state().prompt.find("[R]") != std::string::npos);
        until(807, MeL2);
        CHECK_EQ(r.move(), 15);
        until(833);
        CHECK_EQ(r.move(), 1);
        until(839, MeSquare);
        until(902);
        until(906, MeTriangle);
        until(955);
        until(968, MeL2);
        // Landing inside ButtonWalkThrough used to leave two ignores.
        for (int jump : {1068, 1104, 1148}) {
            until(jump - 1);
            until(jump + 3, MeL1);
            CHECK_EQ(r.move(), 11);
        }
        until(1172);
        CHECK_EQ(r.move(), 1);
        CHECK(r.lock());
        until(1173);
        r.objectives();
        CHECK_EQ(r.frame, 1197);
        until(1290);
        r.checkpoint();
        CHECK_EQ(r.frame, 1320);
        // The first sample latches the new stick direction. Physics
        // consumes it on the next tick.
        r.hold(1, 0, 0);
        CHECK_EQ(r.lock(), 0);
        while (r.frame < 1386) {
            const auto x = r.pos().x;
            r.hold(1, 0, 0);
            CHECK_EQ(r.lock(), 0);
            CHECK(r.pos().x > x);
        }
        CHECK(r.pos().x > -2400);
    });
}

TEST(test_me_stuck_playtest2_slide_crouch_on_trim) {
    on_roof([](Rooftop& r) {
        r.replay_unlocked_intro();
        r.hold(352);
        auto p = r.pos();
        p.y = -7939;
        p.x += 3;
        r.w.set_vec(r.g.pawn, "Location", p);
        r.hold(96, 0, 0);
        r.hold(3);
        CHECK_EQ(r.track(), 0);
        CHECK_EQ(r.lock(), 0);
        r.hold(1);
        CHECK_EQ(r.track(), 36);
        CHECK(r.lock());
        r.hold(28);
        // The PC pawn stops at (-3014.69, -7939.00, 5868.19) from the same run.
        CHECK_NEAR(r.pos().x, -3014.7f, 1);
        CHECK_NEAR(r.pos().z, 5868.2f, .5f);
        CHECK_NEAR(r.eye().x, -3005, 3);
        CHECK_NEAR(r.eye().y, -7939, 3);
        CHECK_NEAR(r.eye().z, 5933.5f, 3);
        r.hold(30);
        r.hold(7, MeL1, 128, 0);
        CHECK_EQ(r.move(), 33);
        r.hold(27);
        r.hold(4, MeL2);
        r.hold(6);
        CHECK(r.hud.state().prompt.find("[L]") != std::string::npos);
        r.hold(4, MeL1);
        CHECK_EQ(r.move(), 11);
        CHECK(r.hud.state().prompt.find("[R]") != std::string::npos);
        auto face = [&](int yaw) {
            r.w.set_rot(r.g.player_controller, "Rotation", {0, yaw, 0});
            r.w.set_rot(r.g.pawn, "Rotation", {0, yaw, 0});
        };
        auto jump = [&](int frame, int lx, int expected) {
            r.hold(frame - 1 - r.frame);
            r.hold(6, MeL1, 128, lx);
            CHECK_EQ(r.move(), expected);
        };
        jump(622, 128, 11);
        jump(661, 255, 33);
        jump(712, 128, 11);
        jump(746, 128, 11);
        r.hold(784 - r.frame);
        face(-16384);
        jump(785, 255, 33);
        r.hold(865 - r.frame);
        // Re-anchor at the last recorded dodge. The preceding yaw samples
        // are sparse. Let the real dodge supply all the slide momentum.
        r.w.set_vec(r.g.pawn, "Location", {-2498, -7949, 5850});
        face(16384);
        jump(866, 255, 33);
        face(32768);
        r.hold(5);
        r.hold(4, MeL2, 0);
        CHECK_EQ(r.move(), 16);
        r.hold(8, MeL2, 0);
        CHECK_EQ(r.move(), 16);
        r.hold(14);
        r.hold(1, MeL1 | MeL2);
        r.hold(7, MeL2);
        CHECK_EQ(r.move(), 15);
        // Keep the original trim contact. A few units sideways changes
        // which triangle is hit. The old log used a standing eye in crouch.
        face(0);
        r.w.set_vec(r.g.pawn, "Location", {-3106.7f, -7949.45f, 5836.5f});
        r.hold(50, MeL2);
        CHECK_EQ(r.move(), 15);
        CHECK_NEAR(r.eye().x, -3097, 3);
        CHECK_NEAR(r.eye().y, -7950, 3);
        CHECK_NEAR(r.pos().z, 5838.65f, .1f);  // the PC rests at 5838.6499 from this pose
        CHECK_NEAR(r.eye().z, 5883, 3);  // CrouchStill, about 46 above the pawn
        CHECK_NEAR(actor_shape(r.w, r.g.pawn).half_extent.z, 61, .1);
        // Check the release before any later action can mask a stuck crouch.
        r.hold(2);
        CHECK_EQ(r.move(), 1);
        CHECK_EQ(r.w.get_byte(r.g.player_controller, "bDuck"), 0);
        r.hold(244, MeL2);
        CHECK_EQ(r.move(), 15);
        r.hold(6, MeSquare | MeL2);
        CHECK_EQ(r.move(), 63);
        r.hold(31, MeL2);
        r.hold(8, MeSquare | MeL2);
        CHECK_EQ(r.move(), 63);
        r.hold(69);
        CHECK_EQ(r.move(), 1);
        r.hold(57, MeL2);
        r.hold(1, MeSquare | MeL1 | MeL2);
        CHECK_EQ(r.frame, 1378);
        r.hold(17, MeTriangle);
        r.hold(30);
        CHECK_EQ(r.move(), 1);
        while (r.frame < 2701) {
            r.hold(1);
            CHECK_EQ(r.move(), 1);
            CHECK_EQ(r.w.get_byte(r.g.player_controller, "bDuck"), 0);
        }
        CHECK_EQ(r.w.get_byte(r.g.player_controller, "bDuck"), 0);
        CHECK_EQ(r.move(), 1);
        CHECK_NEAR(actor_shape(r.w, r.g.pawn).half_extent.z, 90, .1);
        CHECK(r.lock());
        r.objectives();
        const auto start = r.pos();
        r.hold(30, 0, 0);
        CHECK(r.pos().x > start.x + 80);
    });
}

TEST(test_me_stuck_playtest2_roof_stress) {
    on_roof([](Rooftop& r) {
        r.hold(1);
        CHECK(r.w.get_bool(r.g.player_controller, "bCinematicMode"));
        CHECK(r.lock());
        const auto intro = r.pos();
        r.hold(450, MeL1, 0);
        CHECK_EQ(r.move(), 1);
        CHECK_NEAR(r.pos().x, intro.x, 1);
        CHECK(r.w.get_bool(r.g.player_controller, "bCinematicMode"));
        // The intro ends and the first lesson takes the stick in one tick: one chain of the script.
        r.hold(1);
        CHECK(!r.w.get_bool(r.g.player_controller, "bCinematicMode"));
        CHECK_EQ(r.track(), 36);
        CHECK_EQ(r.lock(), 1);
        r.hold(28);
        CHECK_EQ(r.track(), 36);
        // Opening the menu early must not bypass the tutorial lock.
        CHECK(r.session.press_hud(MeHudKey::Select) == MeHudAction::Objectives);
        CHECK(r.session.press_hud(MeHudKey::Circle) == MeHudAction::Resume);
        CHECK_EQ(r.track(), 36);
        CHECK(r.lock());
        r.hold(5, MeL1);
        r.hold(40);
        r.hold(14, MeL2);
        r.hold(10);
        r.objectives();

        // Repeat across the flat start, checkpoint, raised trim and gap
        // approach. Sample after each release so a later input cannot hide
        // an earlier failure to stand or regain control.
        for (int i = 0; i < 3; ++i) {
            r.checkpoint();
            r.hold(5 + i, MeL2);
            CHECK_EQ(r.move(), 15);
            r.hold(3);
            CHECK_EQ(r.move(), 1);
            const auto start = r.pos();
            r.hold(30, 0, 0);
            CHECK(r.pos().x > start.x + 300);
            r.hold(6 + i * 4, MeL2, 0);
            CHECK_EQ(r.move(), 16);
            r.hold(48);
            CHECK_EQ(r.move(), 1);
            CHECK_EQ(r.lock(), 0);
            r.hold(5, MeL1);
            CHECK_EQ(r.move(), 11);
            r.hold(60);
            CHECK_EQ(r.move(), 1);
            CHECK_EQ(r.lock(), 0);
        }

        r.checkpoint();
        // A genuine low overhang (Tutorial_Art.StaticMeshActor_407) still
        // prevents standing. Move the crouched body from it onto the trim
        // that reported a false t=0 hit in the old full-height sweep.
        r.hold(6, MeL2);
        r.w.set_vec(r.g.pawn, "Location", {1200, -8300, 5855});
        r.hold(6);
        CHECK_EQ(r.move(), 15);
        CHECK_EQ(r.w.get_byte(r.g.player_controller, "bDuck"), 0);
        r.w.set_vec(r.g.pawn, "Location", {-3106.7f, -7939, 5836.5f});
        r.hold(2);
        CHECK_EQ(r.move(), 1);
        CHECK_EQ(r.lock(), 0);

        r.checkpoint();
        // At -1050 a full sprint clears the gap. From -1340 the PC game
        // misses every handhold and dies at 30 and 60 Hz: the real respawn.
        for (int i = 0; i < 150 && r.pos().x < -1350; ++i) r.hold(1, 0, 0);
        CHECK(r.pos().x >= -1350 && r.pos().x < -1320);
        r.hold(6, MeL1, 0);
        for (int i = 0; i < 60 && r.move() != 72; ++i) {
            r.hold(1, 0, 0);
            CHECK(r.move() != 3);
        }
        CHECK_EQ(r.move(), 72);
        r.hold(195);
        CHECK_EQ(r.move(), 1);
        CHECK_EQ(r.lock(), 0);
        CHECK_NEAR(r.pos().x, -3332.3f, 3);
        r.hold(30, 0, 0);
        CHECK(r.pos().x > -3000);
    });
}

}  // namespace
