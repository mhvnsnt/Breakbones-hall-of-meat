#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/kismet.h"
#include "core/me_matinee.h"
#include "core/me_sp01.h"
#include "core/ue_math.h"
#include "test.h"
#include "vita/me_characters.h"

using namespace amr;

namespace {
float distance(Vec3 a, Vec3 b) {
    const float x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
    return std::sqrt(x*x + y*y + z*z);
}

// Use the same input bindings, menu actions, camera cache and skinning path
// as the game. The initial rooftop and the drop both come from SP00.
struct Course {
    MeWorld& session;
    World& w;
    MeHud& hud;
    GameStartup g;
    const MeMatineeActor& runner;
    int hz;
    int frame = 0;
    vita::MeCharacters cast;
    std::vector<vita::AliceDrawVertex> arms, legs, npc;

    Course(MeWorld& session, MeHud& hud, GameStartup g, int hz)
        : session(session), w(session.world), hud(hud), g(g),
          runner(*w.vm().me_state->matinee_cast->celeste()), hz(hz) {}

    int challenge() const { return w.get_byte(g.game, "ActiveMovementChallenge"); }
    int move() const { return w.get_byte(g.pawn, "MovementState"); }
    Vec3 pawn() const { return w.get_vec(w.get_object(g.player_controller, "Pawn"), "Location"); }
    Object* focus() const { return w.get_object(g.player_controller, "CurrentForcedLookAtPoint"); }
    void check_controls(bool locked) const {
        CHECK(w.get_object(g.player_controller, "Pawn") == g.pawn);
        CHECK(w.get_object(g.player_controller, "ViewTarget") == g.pawn);
        for (const auto* key : {"bIgnoreMoveInput", "bIgnoreLookInput", "bIgnoreButtonInput"})
            CHECK((w.get_byte(g.player_controller, key) != 0) == locked);
        CHECK((focus() != nullptr) == locked);
    }
    bool playing(const char* sequence) const {
        return runner.sequence() && runner.sequence()->name == sequence;
    }
    Vec3 bone(const char* name) const {
        BoneXform transform;
        if (!runner.bone_transform(w, names().make(name), 0, transform))
            throw std::runtime_error(std::string("missing Celeste bone ") + name);
        return transform.pos;
    }
    void check_facing() {
        // On this demonstration the runner moves forward around the bend.
        // Compare facing and travel in the same pre-RotOrigin space. Both
        // skinning and the scripted head target consume this exact pose.
        const auto* seq = runner.sequence();
        CHECK(seq && !seq->tracks.empty());
        if (!seq || seq->tracks.empty()) return;
        const auto& root = seq->tracks.front();
        Vec3 next{};
        Quat rotation{};
        sample_track(root, runner.time() + 1.f / hz, seq->length, false,
                     &next, &rotation, seq->basis(0));
        const auto& current = runner.local_pose().front();
        const auto forward = quat_rotate(current.rot, {0, 0, 1});
        const float dx = next.x - current.pos.x, dz = next.z - current.pos.z;
        const float distance = std::sqrt(dx*dx + dz*dz);
        if (distance > 1.f) {
            ++facing_samples;
            facing_sum += (dx*forward.x + dz*forward.z) / distance;
        }
    }
    int facing_samples = 0;
    float facing_sum = 0.f;

    void hold(int frames, uint32_t buttons = 0, int ly = 128, int rx = 128) {
        PadSample pad{};
        pad.dt = 1.f / hz;
        pad.buttons = buttons;
        pad.ly = ly;
        pad.rx = rx;
        for (int i = 0; i < frames; ++i) {
            hud.tick((frame + 1) * 1000 / hz - frame * 1000 / hz);
            ++frame;
            if (!session.tick_pad(pad)) throw std::runtime_error("SP00 tick stopped");
            if (playing("movementtutorial_route2")) check_facing();
            // After the initial camera turn, check the whole descent and the
            // vault handoff, including the time between pose snapshots.
            if (frame % 4 == 0 && focus() && runner.time() > .25f &&
                (playing("movementtutorial_route1") || playing("movementtutorial_route2")))
                check_view(.90f);
        }
    }
    void run_x(float x) {
        for (int i = 0; i < hz * 12 && pawn().x < x; ++i) hold(1, 0, 0);
        if (pawn().x < x) throw std::runtime_error("SP00 missed X approach " + std::to_string(x));
    }
    void run_y(float y) {
        for (int i = 0; i < hz * 5 && pawn().y < y; ++i) hold(1, 0, 0);
        if (pawn().y < y) throw std::runtime_error("SP00 missed Y approach " + std::to_string(y));
    }
    void jump_to_shelf() {
        // Jump from the planks to the small landing. Walking off the end
        // instead can drop the player below the takeoff at checkpoint 46.
        // The fall from the fence can catch the lip of the planks
        // after a checkpoint restart. Pull up with a fresh press of L.
        for (int i = 0; i < hz * 4 && pawn().y < -6350 && move() != 3; ++i) hold(1, 0, 0);
        CHECK_EQ(move(), 3);
        if (move() == 3) {
            hold(hz * 3 / 2);  // let the hard-catch animation finish
            hold(hz / 4, MeL1, 0);
            CHECK_EQ(move(), 10);
        }
        run_y(-6350);
        hold(hz / 4, MeL1, 0);
        CHECK_EQ(move(), 11);
        run_y(-5445);
        CHECK_EQ(move(), 1);
        CHECK_NEAR(pawn().z, 5132.f, 10.f);
    }
    void downstairs() {
        run_x(2690);
        hold(30);
        hold(22, 0, 128, 255);
        hold(16);
        CHECK_EQ(challenge(), 3);
        // #14776 quantizes the vault range to whole units. At 40 Hz
        // take off one or two strides later so both attempts reach the
        // plank before dropping below the grab height after Move 14.
        run_y(-7668);
        hold(15, MeL1, 0);
        CHECK_EQ(move(), 9);
        hold(45, 0, 0);
        jump_to_shelf();
        const auto* cp = w.get_object(g.game, "LastCheckPoint");
        CHECK(cp && cp->name == names().make_split("TdTutorialCheckpoint_46"));
        CHECK(playing("movementtutorial_stand1"));
        check_controls(false);
        check_visible();
    }
    void checkpoint() {
        CHECK(session.press_hud(MeHudKey::Start) == MeHudAction::Pause);
        session.press_hud(MeHudKey::Down);
        CHECK(session.press_hud(MeHudKey::Cross) == MeHudAction::LastCheckpoint);
        CHECK(hud.state().menu == MeHudMenu::None);
    }
    void load_cast() {
        const auto* dir = std::getenv("ME_CHARACTER_DIR");
        if (!dir) return;
        std::string error;
        if (!cast.load(w, dir, error)) throw std::runtime_error(error);
        arms.resize(cast.upper.vertices.size());
        legs.resize(cast.parts[0].vertices.size());
        npc.resize(cast.npcs[0].vertices.size());
    }
    void check_visible() {
        auto* component = runner.component();
        CHECK(w.actor_render_visible(component->outer));
        CHECK(!w.get_bool(component->outer, "bHidden"));
        CHECK(!w.get_bool(component, "HiddenGame"));
        if (npc.empty()) return;
        if (!cast.capture(w) || !cast.visible[0] || !cast.skin(arms.data(), legs.data(), npc.data()))
            throw std::runtime_error("missing SP00 character snapshot");
        const auto root = bone("root");
        float low = 1.e9f, high = -1.e9f, radius = 0.f;
        for (const auto& v : npc) {
            if (!std::isfinite(v.x + v.y + v.z)) throw std::runtime_error("invalid Celeste vertex");
            low = std::min(low, v.z);
            high = std::max(high, v.z);
            radius = std::max(radius, distance(root, {v.x, v.y, v.z}));
        }
        CHECK(radius < 260.f);
        CHECK(high - low > 100.f);
        CHECK(std::abs(low - root.z) < 70.f);
    }
    void check_view(float minimum = .96f) const {
        PlayerCameraPOV view;
        std::string error;
        if (!session.player_view(view, error)) throw std::runtime_error(error);
        const auto head = bone("Neck");
        float forward[3];
        rot_to_vector(view.rotation.pitch, view.rotation.yaw, forward);
        const float dot = (head.x - view.location.x) * forward[0] + (head.y - view.location.y) * forward[1] +
                          (head.z - view.location.z) * forward[2];
        CHECK(dot > minimum * distance(head, view.location));
        CHECK(!session.collision.trace(view.location, head, {}, g.pawn).hit);
    }
    void check_later_route(int number, const char* event) {
        const auto run = "movementtutorial_route" + std::to_string(number);
        const auto idle = "movementtutorial_stand" + std::to_string(number + 1);
        const auto from = bone("root");
        CHECK(w.kismet()->send_remote(names().make(event), g.pawn));
        hold(hz);
        CHECK(playing(run.c_str()));
        for (int i = 0; i < hz * 30 && !playing(idle.c_str()); ++i) hold(1);
        CHECK(playing(idle.c_str()));
        CHECK(distance(from, bone("root")) > 500.f);
        check_controls(false);
        check_visible();
    }
};

template<typename Run>
void play_course(int hz, Run run) {
    const auto* pack = std::getenv("ME_SIM_PERF_PACK");
    const auto* alc = std::getenv("ME_SIM_PERF_ALC");
    if (!pack && !alc) return;
    if (!pack || !alc) throw std::runtime_error("expected both ME_SIM_PERF_PACK and ME_SIM_PERF_ALC");
    MeRuntime runtime;
    if (!runtime.boot(pack, "FRA", [](const auto&) {}, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("SP00 boot failed");
    MeProfile profile;
    MeWorld session(runtime);
    std::string error;
    if (!session.prepare(alc, error)) throw std::runtime_error(error);
    auto& w = session.world;
    w.configure_touch_broadphase(TouchBroadphaseMode::On);
    auto& hud = session.enable_hud(MeHudLanguage::FRA);
    hud.bind_profile(&profile);
    hud.set_resume_only(false);
    auto g = session.start();
    if (!g.pawn || !g.error.empty()) throw std::runtime_error("SP00 startup " + g.error);
    Course route(session, hud, g, hz);
    route.load_cast();
    route.hold(1);
    CHECK(w.get_bool(route.runner.component()->outer, "bHidden"));
    for (int i = 0; i < hz * 18 && hud.state().prompt.empty(); ++i) route.hold(1);
    CHECK_EQ(route.challenge(), 36);
    CHECK(route.playing("movementtutorial_stand1"));
    route.check_visible();
    run(route);
    CHECK(w.event_errors().empty());
    CHECK(w.vm().missing_natives().empty());
}

// The wall of the wall run is a hull whose top leans by .015. The body runs along the side, 63 units under
// the top, and presses on it. FKConvexElem::LineCheck (00DD26BE) enters the hull through its side only.
TEST(me_sp00_wall_run_presses_on_the_side_of_the_wall) {
    const auto* pack = std::getenv("ME_SIM_PERF_PACK");
    const auto* alc = std::getenv("ME_SIM_PERF_ALC");
    if (!pack || !alc) {
        std::printf("SKIP: needs ME_SIM_PERF_PACK and ME_SIM_PERF_ALC\n");
        return;
    }
    MeRuntime runtime;
    if (!runtime.boot(pack, "FRA", [](const auto&) {}, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("SP00 boot failed");
    MeWorld session(runtime);
    std::string error;
    if (!session.prepare(alc, error)) throw std::runtime_error(error);
    const Vec3 delta{-3.20f, 36.86f, .145f};
    LineTraceQuery query;
    query.simple_box = query.simple_line = query.retail_move_extent = query.td_move_extent = true;
    int walls = 0;
    for (float x = -300; x > -900; x -= 25) {
        // Along the wall, .15 in front of its side.
        const Vec3 at{x, -6110.23f + (x + 477.66f) * .0873f, 4469.618f};
        SweepHit hit;
        if (!session.collision.sweep_cylinder(at, {at.x + delta.x, at.y + delta.y, at.z + delta.z}, 30, 90, &hit,
                                              &delta, &query)) continue;
        ++walls;
        CHECK_NEAR(hit.normal.y, -.996f, .01f);
        CHECK_NEAR(hit.normal.z, 0.f, .05f);
    }
    CHECK(walls > 20);
}

TEST(me_celeste_sp00_drop_and_camera_from_checkpoint) {
    play_course(40, [](Course& r) {
        r.hold(30);
        r.hold(8, MeL1);
        r.hold(100);
        r.hold(20, MeL2);
        r.hold(12);
        CHECK(r.session.press_hud(MeHudKey::Select) == MeHudAction::Objectives);
        CHECK(r.session.press_hud(MeHudKey::Select) == MeHudAction::Resume);
        r.hold(12);
        r.hold(130, 0, 0);
        r.checkpoint();
        r.hold(12);
        CHECK_EQ(r.challenge(), 1);
        r.run_x(-950);
        r.hold(12, MeL1, 0);
        r.run_x(945);
        CHECK_EQ(r.challenge(), 2);
        r.hold(34, MeL2, 0);
        r.hold(34);
        r.downstairs();
        // The last-checkpoint menu restarts this challenge before the rail.
        // Passing the stairs a second time must still trigger the first run.
        r.checkpoint();
        r.hold(30);
        CHECK(r.pawn().x < 2000.f);
        r.downstairs();
        const auto start = r.bone("root");
        r.hold(14, MeL1, 0);
        for (int i = 0; i < 100 && !r.playing("movementtutorial_route1"); ++i) r.hold(1, 0, 0);
        CHECK_EQ(r.challenge(), 5);
        CHECK(r.playing("movementtutorial_route1"));
        r.check_controls(true);
        r.hold(90);
        r.check_visible();
        r.check_view();
        CHECK(distance(start, r.bone("root")) < 250.f);
        const auto anchor = r.pawn();
        CHECK(distance(anchor, start) < 280.f);

        // A held input during the cinematic must leave the demonstration
        // visible. The actor origin alone never moves off the upper roof.
        r.hold(400, 0, 0, 255);
        CHECK(r.playing("movementtutorial_route1"));
        r.check_controls(true);
        CHECK(distance(r.pawn(), anchor) < 2.f);
        r.check_view();
        r.check_visible();
        const auto down = r.bone("root");
        CHECK(down.z < start.z - 600.f);
        CHECK(distance(start, down) > 1600.f);
        CHECK(r.focus() && distance(r.w.get_vec(r.focus(), "Location"), r.bone("Neck")) < 40.f);
        r.hold(160);
        r.check_controls(false);
        CHECK(r.playing("movementtutorial_route1"));
        r.hold(80);
        CHECK(r.playing("movementtutorial_stand2"));
        r.check_visible();
        const auto end = r.bone("root");
        CHECK_NEAR(end.x, 431.7f, 2.f);
        CHECK_NEAR(end.y, -6435.1f, 2.f);
        CHECK_NEAR(end.z, 4224.1f, 2.f);
        r.hold(160);
        CHECK(distance(r.bone("root"), end) < 3.f);
        CHECK(r.playing("movementtutorial_stand2"));

        // Follow her down. The real turn and two jumps exercise all three
        // released input gates and the player's clearance from the puppet.
        r.hold(4, 0, 128, 255);
        r.hold(15);
        r.hold(25, 0, 0);
        r.hold(12, MeL1, 0);
        for (int i = 0; i < 80 && r.pawn().y > -5315.f; ++i) r.hold(1, 0, 0);
        CHECK(r.pawn().z < anchor.z - 300.f);
        r.hold(13, MeL1, 0);
        for (int i = 0; i < 100 && r.pawn().y > -6495.f; ++i) r.hold(1, 0, 0);
        r.hold(60);
        CHECK_EQ(r.challenge(), 6);
        CHECK(r.pawn().z < anchor.z - 700.f);
        r.check_controls(false);
        CHECK(r.playing("movementtutorial_stand2"));
        r.check_visible();

        // The vault itself overlaps the next demonstration. Both input
        // locks must be gone when its four-second event fires.
        r.hold(21, 0, 128, 0);
        r.hold(18);
        for (int i = 0; i < 100 && r.pawn().x > 1090.f; ++i) r.hold(1, 0, 0);
        r.hold(16, MeL1, 0);
        r.hold(45, 0, 0);
        r.hold(70);
        CHECK_EQ(r.challenge(), 8);
        CHECK(r.playing("movementtutorial_route2"));
        r.check_view();
        CHECK(r.bone("root").x < end.x - 700.f);
        r.check_controls(true);
        r.check_visible();
        r.hold(55);
        CHECK(r.playing("movementtutorial_route2"));
        r.check_controls(false);
        r.hold(340);
        CHECK(r.playing("movementtutorial_stand3"));
        CHECK(r.facing_samples > 100);
        CHECK(r.facing_sum > .90f * r.facing_samples);
        CHECK_NEAR(r.bone("root").x, -5161.9f, 3.f);
        r.check_controls(false);
        r.check_visible();

        // Challenge numbers are not sequential. The horizontal wall run
        // leads into SpeedVault (4), with Celeste still waiting ahead.
        r.hold(2, 0, 128, 0);
        r.hold(1, 0, 128, 2);
        r.hold(14);
        // With a full sprint from rest the player can now land on top
        // directly. Build speed more gradually to exercise the grab.
        // Any take-off from about 40 to -225 catches the wall. This one
        // ends under the ledge, the later ones land on top of it.
        r.hold(32, 0, 43);
        for (int i = 0; i < 100 && r.pawn().x > -180.f; ++i) r.hold(1, 0, 0);
        r.hold(36, MeL1, 0);
        const auto* cp = r.w.get_object(r.g.game, "LastCheckPoint");
        CHECK(cp && cp->name == names().make_split("TdTutorialCheckpoint_63"));
        CHECK_EQ(r.move(), 5);
        CHECK(r.w.get_bool(r.g.pawn, "bFoundLedgeExcludesHandMoves"));
        // The run wall excludes hand moves. The new ledge allows a grab,
        // then a separate press of L requests the pull-up.
        for (int i = 0; i < 80 && r.move() != 3; ++i) r.hold(1, 0, 0);
        CHECK_EQ(r.move(), 3);
        CHECK(!r.w.get_bool(r.g.pawn, "bFoundLedgeExcludesHandMoves"));
        r.hold(22);
        r.hold(9, MeL1, 0);
        CHECK_EQ(r.move(), 10);
        for (int i = 0; i < 160 && r.pawn().x > -1690.f; ++i) r.hold(1, 0, 0);
        r.hold(34);
        CHECK_EQ(r.challenge(), 4);
        CHECK(r.playing("movementtutorial_stand3"));
        r.check_controls(false);
        r.check_visible();
        const auto landing = r.pawn();
        CHECK(r.w.event(r.g.game, "ReStartCurrentMovementChallenge"));
        r.hold(85);
        CHECK_EQ(r.challenge(), 4);
        CHECK(distance(landing, r.pawn()) < 500.f);
        CHECK(r.playing("movementtutorial_stand3"));
        r.check_controls(false);
        r.check_visible();

        // Take the speed vault from the restarted checkpoint.
        for (int i = 0; i < 100 && r.pawn().x > -2445.f; ++i) r.hold(1, 0, 0);
        r.hold(12, MeL1, 0);
        CHECK_EQ(r.move(), 9);
        r.hold(50, 0, 0);
        r.hold(35);
        CHECK_EQ(r.challenge(), 9);
        CHECK_EQ(r.move(), 1);
        CHECK(r.playing("movementtutorial_stand3"));
        r.check_controls(false);
        r.check_visible();

        // The rest of the cast coverage exercises the supplied Kismet
        // remote events directly, independently of later player traversal.
        r.check_later_route(3, "ANIM_balance_vwallrun");
        r.check_later_route(4, "ANIM_swing_pipeclimb_transfer_shimmy");
        r.check_later_route(5, "ANIM_ljump_ledgewalk");
        r.check_later_route(6, "ANIM_zipline_softlanding");
        r.check_later_route(7, "ANIM_coil_finish");
    });
}

TEST(me_celeste_sp00_direct_approach_30hz) {
    play_course(30, [](Course& r) {
        r.hold(25);
        r.hold(6, MeL1);
        r.hold(58);
        r.hold(16, MeL2);
        r.hold(12);
        CHECK(r.session.press_hud(MeHudKey::Select) == MeHudAction::Objectives);
        CHECK(r.session.press_hud(MeHudKey::Select) == MeHudAction::Resume);
        r.hold(24);
        r.run_x(-955);
        r.hold(10, MeL1, 0);
        r.run_x(915);
        CHECK_EQ(r.challenge(), 2);
        r.hold(25, MeL2, 0);
        r.hold(25);
        r.run_x(2660);
        r.hold(26);
        r.hold(16, 0, 128, 255);
        r.hold(12);
        CHECK_EQ(r.challenge(), 3);
        // Begin the jump before the rail is in standing vault range.
        // #14776@948 uses the airborne reference Z. From the deck the
        // 9th fall step still leaves 4.868 UU vertically, so 011FD79D
        // consumes the remaining .001465 XY before #14828@1274.
        r.run_y(-7758);
        r.hold(1, MeL1, 0);
        CHECK_EQ(r.move(), 11);
        r.hold(12, MeL1, 0);
        CHECK_EQ(r.move(), 9);
        CHECK_EQ(r.w.get_byte(r.g.pawn, "Physics"), 2);
        r.hold(23, 0, 0);
        r.jump_to_shelf();
        r.hold(11, MeL1, 0);
        r.hold(43, 0, 0);
        r.hold(84);
        CHECK_EQ(r.challenge(), 5);
        r.check_controls(true);
        CHECK(r.playing("movementtutorial_route1"));
        r.check_view();
        r.check_visible();
        // A light restart while watching the demonstration must keep the
        // active run and its release event, even though the view has moved.
        r.checkpoint();
        r.hold(280);
        r.check_controls(true);
        CHECK(r.playing("movementtutorial_route1"));
        r.check_view();
        r.check_visible();
        r.hold(176);
        CHECK(r.playing("movementtutorial_stand2"));
        r.check_controls(false);
        r.check_visible();
        const auto end = r.bone("root");

        // The script's full restart takes the already-shown branch.
        CHECK(r.w.event(r.g.game, "ReStartCurrentMovementChallenge"));
        r.hold(60);
        CHECK_EQ(r.challenge(), 5);
        CHECK(r.playing("movementtutorial_stand2"));
        CHECK(distance(r.bone("root"), end) < 3.f);
        r.check_view();
        r.check_controls(false);
        r.check_visible();
    });
}
}  // namespace
