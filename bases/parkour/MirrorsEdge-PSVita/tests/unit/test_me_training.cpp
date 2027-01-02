#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/actor_collision.h"
#include "core/animtree.h"
#include "core/audio_runtime.h"
#include "core/kismet.h"
#include "core/me_runtime.h"
#include "core/me_world.h"
#include "core/particle_source.h"
#include "core/ue_math.h"
#include "test.h"
#include "vita/me_characters.h"

using namespace amr;

namespace {

struct AudioScope {
    AudioRuntimeOptions previous = audio_options();
    AudioScope() {
        AudioRuntimeOptions options;
        if (const char* banks = std::getenv("ME_AUDIO_BANKS"))
            options.asset_dir = std::string(banks) + "/FRA";
        audio_set_options(options);
    }
    ~AudioScope() { audio_set_options(previous); }
};

void check_partner_cylinder(World& w, Object* player, Object* partner) {
    // PC UCylinderComponent::LineCheck, 0x00d33630. Extent.Y only
    // affects rejection against the bounds. Extent.X adds to the radius.
    const auto p = w.get_vec(partner, "Location");
    ActorLineTrace policy{player, ActorTraceTargets::Blocking};
    policy.flags = 0x22ce;
    CollisionHit hit;
    auto trace = [&](float x0, float y0, float x1, float y1, Vec3 extent) {
        return actor_trace(w, player, {p.x+x0, p.y+y0, p.z}, {p.x+x1, p.y+y1, p.z},
                           extent, true, &hit, &policy);
    };
    // A sweep of Faith meets his second cylinder first, 45 wide instead of 30 (0x012c3800, 75 units measured on the PC).
    auto* wide = w.get_object(partner, "ActorCylinderComponent");
    CHECK(wide && w.get_bool(wide, "BlockNonZeroExtent"));
    CHECK(trace(0, -90, 0, 90, {5, 30, 1}) && hit.actor == partner && hit.component == wide);
    CHECK_NEAR(hit.location.y, p.y - 50.18f, .001f);
    CHECK(trace(0, -90, 0, 90, {30, 5, 1}) && hit.actor == partner && hit.component == wide);
    CHECK_NEAR(hit.location.y, p.y - 75.18f, .001f);
    CHECK(trace(-90, 45, 90, 45, {30, 5, 1}) && hit.component == wide);
    CHECK(!trace(-90, 76, 90, 76, {30, 5, 1}));
    w.set_bool(wide, "BlockNonZeroExtent", false);
    struct Restore {
        World& w;
        Object* wide;
        ~Restore() { w.set_bool(wide, "BlockNonZeroExtent", true); }
    } restore{w, wide};
    // The cylinder he moves with, alone.
    CHECK(trace(0, -90, 0, 90, {5, 30, 1}) && hit.actor == partner);
    CHECK_NEAR(hit.time, .304555565f, .00001f);
    CHECK_NEAR(hit.location.y, p.y - 35.18f, .001f);
    CHECK(trace(0, -90, 0, 90, {30, 5, 1}) && hit.actor == partner);
    CHECK_NEAR(hit.time, .165666670f, .00001f);
    CHECK_NEAR(hit.location.y, p.y - 60.18f, .001f);
    CHECK(!trace(-90, 45, 90, 45, {30, 5, 1}));
    CHECK(trace(15, 0, 11, 0, {10, 10, 1}) && hit.actor == partner);
    CHECK_EQ(hit.time, 0.f);
    CHECK_NEAR(hit.normal.x, 1.f, .0001f);
    CHECK(!trace(15, 0, 22, 0, {10, 10, 1}));

    // On either cap, the uncut interval starts at zero with the
    // initial +Z normal. Just inside, a vertical exit is unobstructed.
    const float h = actor_shape(w, partner).half_extent.z + 1.f;
    auto vertical = [&](float z0, float z1) {
        return actor_trace(w, player, {p.x+10.f, p.y, p.z+z0}, {p.x+10.f, p.y, p.z+z1},
                           {10, 10, 1}, true, &hit, &policy);
    };
    for (float sign : {-1.f, 1.f}) {
        for (float dz : {-5.f, 0.f, 5.f}) {
            CHECK(vertical(sign*h, sign*h + dz) && hit.actor == partner);
            CHECK_EQ(hit.time, 0.f);
            CHECK_EQ(hit.normal.z, 1.f);
        }
        CHECK(!vertical(sign*(h-.25f), sign*(h+1.f)));
        CHECK(vertical(sign*(h+1.f), sign*(h-1.f)) && hit.actor == partner);
        CHECK_NEAR(hit.time, .499f, .00001f);
        CHECK_EQ(hit.normal.z, sign);
    }
}

enum class CombatRun { Full, Obstructed, FirstPunch };

void combat_from_checkpoint(CombatRun run, int hz = 30) {
    const char* data = std::getenv("ME_SIM_PERF_PACK");
    const char* alc = std::getenv("ME_SIM_PERF_ALC");
    if (!data || !alc) return;
    const bool move_partner = run == CombatRun::Obstructed;
    AudioScope audio;
    MeRuntime runtime;
    if (!runtime.boot(data, "FRA", [](const auto&) {}, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("SP00 training boot failed");
    MeWorld session(runtime);
    std::string error;
    if (!session.prepare(alc, error)) throw std::runtime_error(error);
    MeProfile profile = default_me_profile();
    auto& hud = session.enable_hud(MeHudLanguage::FRA);
    hud.bind_profile(&profile);
    hud.set_resume_only(false);
    const auto game = session.start();
    if (!game.error.empty() || !game.pawn)
        throw std::runtime_error("SP00 training start failed " + game.error);
    auto& w = session.world;
    auto* player = game.player_controller;
    auto challenge = [&] { return w.get_byte(game.game, "ActiveMovementChallenge"); };
    auto controller = [&] { return w.get_object(game.game, "AiTutorialController"); };
    auto move = [&] { return w.get_byte(game.pawn, "MovementState"); };
    auto locked = [&] { return w.get_byte(player, "bIgnoreMoveInput") ||
                               w.get_byte(player, "bIgnoreLookInput"); };
    vita::MeCharacters cast;
    bool render = false;
    int frames = 0;
    PlayerCameraPOV view;
    // Durations below are in 30 Hz frames. Observe every simulation tick.
    bool watch_hit = false, watch_exit = false;
    Object* partner = nullptr;
    AnimTreeRuntime* tree = nullptr;
    Object* focus_point = nullptr;
    int lowest_pitch = 0, focus_ticks = 0;
    float closest = 1.e6f, exit_distance = 0.f;
    int start_yaw = 0, exit_turn = 0;
    float focus_error = 0.f;
    Vec3 start_exit{};
    int exit_ticks = 0;
    auto step = [&](int count, uint32_t buttons = 0, uint8_t ly = 128,
                    uint8_t lx = 128, uint8_t rx = 128) {
        PadSample pad{};
        pad.dt = 1.f / hz;
        pad.buttons = buttons;
        pad.ly = ly;
        pad.lx = lx;
        pad.rx = rx;
        for (int i = 0; i < count * hz / 30; ++i) {
            hud.tick((frames + 1) * 1000 / hz - frames * 1000 / hz);
            ++frames;
            if (!session.tick_pad(pad)) throw std::runtime_error("SP00 training unexpectedly paused");
            if (!session.player_view(view, error)) throw std::runtime_error(error);
            if (watch_hit) {
                lowest_pitch = std::min({lowest_pitch, int(int16_t(view.rotation.pitch)),
                                         int(int16_t(w.get_rot(player, "Rotation").pitch))});
                auto* point = w.get_object(player, "CurrentForcedLookAtPoint");
                if (point && w.get_object(point, "Base") == partner &&
                    w.get_name(point, "BaseBoneName") == names().make("Neck")) {
                    focus_point = point;
                    ++focus_ticks;
                    BoneXform neck;
                    if (!tree->bone_transform(names().make("Neck"), 0, &neck.pos, &neck.rot))
                        throw std::runtime_error("missing combat Neck");
                    const auto expected = xform_point(neck, w.get_vec(point, "RelativeLocation"));
                    const auto actual = w.get_vec(point, "Location");
                    focus_error = std::max(focus_error, std::hypot(expected.x-actual.x,
                                           expected.y-actual.y, expected.z-actual.z));
                }
            }
            if (watch_exit && w.get_byte(partner, "MovementState") == 74 &&
                tree->played_animation(w.get_object(partner, "CustomCannedNode3p")) ==
                    names().make("combattutorial_c4_tutorialends")) {
                const auto p = w.get_vec(partner, "Location");
                const auto f = w.get_vec(game.pawn, "Location");
                const int yaw = w.get_rot(partner, "Rotation").yaw;
                if (exit_ticks == 0) {
                    start_exit = p;
                    start_yaw = yaw;
                }
                ++exit_ticks;
                exit_turn = int16_t(yaw - start_yaw);
                closest = std::min(closest, std::hypot(p.x-f.x, p.y-f.y));
                exit_distance = std::hypot(p.x-start_exit.x, p.y-start_exit.y);
            }
            if (render) {
                if (!cast.capture(w)) throw std::runtime_error("SP00 training pose unavailable");
                const auto telemetry = session.hud_telemetry();
                hud.set_enemy_targeted(telemetry.enemy_targeted);
                hud.set_reaction_ratio(telemetry.reaction_active ? telemetry.reaction_ratio : 0.f);
            }
        }
    };
    // Finish the button tutorial first so no pending input action outlives
    // the checkpoint change.
    for (int i = 0; i < 720 && hud.state().prompt.find("[L]") == std::string::npos; ++i) step(1);
    step(20);
    step(5, MeL1);
    step(65);
    step(15, MeL2);
    step(12);
    CHECK(session.press_hud(MeHudKey::Select) == MeHudAction::Objectives);
    CHECK(session.press_hud(MeHudKey::Select) == MeHudAction::Resume);
    step(15);
    CHECK(challenge() == 1);
    if (const char* dir = std::getenv("ME_CHARACTER_DIR")) {
        if (!cast.load(w, dir, error)) throw std::runtime_error(error);
        render = true;
    }

    // The only challenge selection in the test. Every subsequent transition
    // must come from the hit and the authored tutorial graph.
    const int32_t index = 24;
    CHECK(w.event_parms(game.game, "StartMovementChallenge", [&](Function* fn, uint8_t* args) {
        auto* p = fn->find_prop(names().make("Index"));
        if (!p || p->pk != PropKind::Int) throw std::runtime_error("invalid challenge index");
        std::memcpy(args + p->offset, &index, sizeof index);
    }));
    CHECK(w.event(game.game, "ReStartCurrentMovementChallenge"));
    step(31);  // the setup of the partner takes eleven ticks
    auto* ai = controller();
    partner = w.get_object(ai, "Pawn");
    if (!w.is_live(ai) || !w.is_live(partner))
        throw std::runtime_error("SP00 combat factory did not launch");
    CHECK(w.get_object(partner, "Controller") == ai);
    CHECK(w.get_object(ai, "Enemy") == game.pawn);
    CHECK(w.get_float(ai, "EnemyDot") > .9f);
    CHECK(w.get_byte(partner, "MovementState") == 74 && locked());
    auto* node = w.get_object(partner, "CustomCannedNode3p");
    tree = node ? animtree_runtime_for_object(w, node) : nullptr;
    if (!tree) throw std::runtime_error("missing combat demonstration tree");
    CHECK(tree->played_animation(node) == names().make("combattutorial_a1punch"));
    auto* clip = tree->custom_sequence(node);
    if (!clip) throw std::runtime_error("missing combat demonstration sequence");
    auto active_sequence = [&] {
        return w.get_object(tree->custom_sequence(node), "AnimSeq");
    };
    auto* demo = tree->find_sequence(names().make("combattutorial_a1punch"));
    CHECK(demo && active_sequence() == demo);
    // The placed cinematic runner is hidden now. The spawned pawn must
    // occupy its draw slot and supply the pose for its own demonstration.
    auto draw_partner = [&]() {
        CHECK(cast.visible[0]);
        CHECK(std::abs(w.time() - w.get_float(partner, "LastRenderTime")) < .001);
        std::vector<vita::AliceDrawVertex> arms(cast.upper.vertices.size());
        std::vector<vita::AliceDrawVertex> legs(cast.parts[0].vertices.size());
        std::vector<vita::AliceDrawVertex> body(cast.npcs[0].vertices.size());
        auto weapon_buffer = [&](size_t row) {
            const size_t count = row < cast.visible.size() && cast.visible[row] ?
                cast.npcs[cast.instance_meshes[row]].vertices.size() : 0;
            return std::vector<vita::AliceDrawVertex>(count);
        };
        auto held = weapon_buffer(1), other = weapon_buffer(2), dropped = weapon_buffer(3);
        if (!cast.skin(arms.data(), legs.data(), body.data(), held.data(), other.data(), dropped.data()))
            throw std::runtime_error("SP00 combat skinning failed");
        return body;
    };
    // AT_Cop ignores the local root of its canned branch. The bot is
    // already placed and rotated by the move. Applying the offset again
    // brings the skinned body through the first-person camera.
    auto check_snatch_pose = [&] {
        std::vector<BoneXform> pose;
        const auto* skeleton = tree->mesh();
        if (!skeleton || !tree->live_render_bones(&pose) || pose.empty())
            throw std::runtime_error("missing live disarm pose");
        const auto& base = skeleton->bones.front().ref;
        const auto& root = pose.front();
        CHECK_NEAR(root.pos.x, base.pos.x, .01f);
        CHECK_NEAR(root.pos.y, base.pos.y, .01f);
        CHECK_NEAR(root.pos.z, base.pos.z, .01f);
        const auto& q = root.rot;
        const auto& r = base.rot;
        CHECK_NEAR(std::abs(q.x*r.x + q.y*r.y + q.z*r.z + q.w*r.w), 1.f, .0001f);
        if (!render) return;
        const auto body = draw_partner();
        const auto eye = view.location;
        CHECK(std::none_of(body.begin(), body.end(), [&](const auto& v) {
            const float dx = eye.x - v.x, dy = eye.y - v.y, dz = eye.z - v.z;
            return dx*dx + dy*dy + dz*dz < 100.f;
        }));
    };
    std::vector<vita::AliceDrawVertex> initial_pose;
    if (render) initial_pose = draw_partner();
    const float initial = tree->normalized_position(clip);
    step(15, MeSquare);
    CHECK(move() == 1 && locked() && tree->normalized_position(clip) > initial);
    if (render) {
        const auto next = draw_partner();
        bool moving = false;
        for (size_t i = 0; i < next.size(); ++i) {
            const auto& a = initial_pose[i];
            const auto& b = next[i];
            moving |= std::abs(a.x-b.x) + std::abs(a.y-b.y) + std::abs(a.z-b.z) > 1.f;
        }
        CHECK(moving);
    }
    for (int i = 0; i < 330 && locked(); ++i) step(1);
    CHECK(challenge() == 24 && !locked() && w.get_byte(partner, "MovementState") == 1);

    auto punch = [&] {
        // Main_Sequence.SeqAct_AttachToActor_0 follows the A2 crouched idle.
        watch_hit = true;
        step(3, MeSquare);
        CHECK(move() == 17);
        step(105);
        watch_hit = false;
        std::printf("SP00 hit %d Hz pitch=%d focus=%d error=%.3f\n", hz, lowest_pitch, focus_ticks, focus_error);
        CHECK(focus_error < .1f);
        CHECK(focus_ticks > hz);
        CHECK(lowest_pitch > -8192);
        CHECK(challenge() == 25 && !locked());
    };
    if (run == CombatRun::FirstPunch) {
        step(14, 0, 0);
        punch();
        // Detaching with stale skeletal arguments must clear both fields
        // even if the course already released the forced look.
        auto* mesh = w.get_object(partner, "Mesh");
        const Name neck = names().make("Neck");
        if (!w.is_live(focus_point) || !mesh) throw std::runtime_error("missing look attachment");
        CHECK(w.event_parms(focus_point, "SetBase", [&](Function* fn, uint8_t* args) {
            auto* component = fn->find_prop(names().make("SkelComp"));
            auto* bone = fn->find_prop(names().make("AttachName"));
            if (!component || !bone) throw std::runtime_error("missing SetBase arguments");
            put_object(args + component->offset, mesh);
            std::memcpy(args + bone->offset, &neck, sizeof neck);
        }, {}, true));
        CHECK(!w.get_object(focus_point, "Base"));
        CHECK(!apt::property(focus_point, "BaseSkelComponent").object());
        CHECK(w.get_name(focus_point, "BaseBoneName").none());
        CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
        return;
    }

    // A punch from the spawn point is short. Retrying must reuse the bot
    // (A != B) and take the second switch output without replaying the demo.
    step(3, MeSquare);
    CHECK(move() == 17);
    step(24);
    CHECK(challenge() == 24 && move() == 1);
    CHECK(w.event(game.game, "ReStartCurrentMovementChallenge"));
    step(20);
    CHECK(controller() == ai && w.get_object(ai, "Pawn") == partner);
    CHECK(!locked() && w.get_byte(partner, "MovementState") == 1);

    // With no cover to hide behind the partner must return to a real
    // idle between takes, "Stand" on the PC. A missing sequence renders the bind pose.
    auto combat_idle = [&]() {
        auto* idle = tree->find_sequence(names().make("Stand"));
        CHECK(idle);
        Object* selected = nullptr;
        for (auto* leaf : tree->nodes()) {
            if (idle && w.get_object(leaf, "AnimSeq") == idle && tree->node_weight(leaf) > .95f) {
                selected = leaf;
                break;
            }
        }
        CHECK(selected);
        return selected ? tree->normalized_position(selected) : -1.f;
    };
    auto* unarmed = tree->find_sequence(names().make("Stand"));
    const float retry_idle = combat_idle();

    // Normal punch, crouched punch, jump kick and slide kick. The melee
    // animations must actually touch their target for the course to advance.
    step(14, 0, 0);
    CHECK(combat_idle() != retry_idle);
    punch();
    step(8, MeL2, 0);
    step(3, MeL2 | MeSquare, 0);
    CHECK(move() == 63);
    step(5, MeL2);
    step(35);
    CHECK(challenge() == 26 && !locked());
    // A small right drift puts the last hit frame just inside the
    // authored 140-unit range, but outside it before pawn physics.
    step(18, 0, 0, 132);
    step(8, MeL1, 0);
    step(3, MeSquare, 0);
    CHECK(move() == 32);
    step(45);
    CHECK(challenge() == 27 && !locked());
    step(28, 0, 0);
    step(3, MeL2, 0);
    step(3, MeL2 | MeSquare, 0);
    CHECK(move() == 48);
    step(20, MeL2);
    step(90);
    CHECK(challenge() == 30 && locked());
    CHECK(tree->played_animation(node) == names().make("combattutorial_c1_reardisarm"));
    step(205);
    CHECK(challenge() == 30 && !locked() && controller() == ai);
    CHECK(tree->played_animation(node) == names().make("Stand"));
    CHECK(active_sequence() != demo && active_sequence() == tree->find_sequence(names().make("Stand")));
    if (render) {
        // An oblique approach used to trigger a second, incorrect "hit
        // from behind" reset as soon as the rear snatch reached its end.
        // The script rotates the partner before applying the hit.
        CHECK(w.get_float(ai, "EnemyDot") < -.7f);
        step(16, 0, 2, 158, 113);
        const auto initial = w.get_vec(partner, "Location");
        const auto player_start = w.get_vec(game.pawn, "Location");
        if (move_partner) {
            // Obstruct just the player's alignment sweep, with clearance
            // for the original standing cylinder and the partner's leg.
            GeometryCollisionWorld barrier;
            barrier.geometry.add_box({player_start.x + 20, player_start.y, player_start.z + 110},
                                     {3, 30, 5});
            barrier.geometry.finalize();
            {
                struct RestoreCollision {
                    CollisionWorld* saved = collision_world();
                    ~RestoreCollision() { set_collision_world(saved); }
                } restore;
                set_collision_world(&barrier);
                step(1, MeTriangle);
            }
            step(2, MeTriangle);
        } else {
            check_partner_cylinder(w, game.pawn, partner);
            step(3, MeTriangle);
        }
        auto* disarm = apt::property(game.pawn, "Moves").element(18).object();
        auto* disarmed = apt::property(partner, "Moves").element(36).object();
        CHECK(w.get_bool(disarm, "bMoveEnemy") == move_partner);
        if (move_partner) {
            const auto location = w.get_vec(partner, "Location");
            // One tick toward the goal. Then his clip has root motion and its speed replaces the one of the goal (PC 0x012b3056).
            CHECK_NEAR(std::hypot(location.x-initial.x, location.y-initial.y), 300.f / 30.f * .995f * .995f, .01f);
            CHECK_NEAR(location.z, initial.z, .01f);
            CHECK(w.get_bool(disarmed, "bUsePreciseLocation"));
            CHECK_EQ(w.get_byte(disarmed, "PreciseLocationInterpMode"), 1);
            CHECK_NEAR(w.get_float(disarmed, "PreciseLocationSpeed"), 300.f, .01f);
        } else {
            // The oblique trace crosses a corner of the bounding box.
            // The actual cylinders remain more than 80 units apart.
            const auto location = w.get_vec(game.pawn, "Location");
            CHECK_NEAR(std::hypot(location.x-initial.x, location.y-initial.y), hz == 30 ? 125.746f : 125.899f, .02f);
            CHECK_NEAR(location.z, player_start.z, .01f);
        }
        CHECK(move() == 18 && w.get_byte(partner, "MovementState") == 36);
        CHECK(tree->played_animation(node) == names().make("SnatchBack"));
        CHECK(w.get_bool(partner, "bIsUsingRootRotation"));
        // The extra SP00 set overrides the shorter OneHanded_Common clip.
        // Both views of the disarm finish together, and the player's hand
        // must actually move after the initial blend into the action.
        auto* body = w.get_object(game.pawn, "CustomFullBodyNode1p");
        auto* first = body ? animtree_runtime_for_object(w, body) : nullptr;
        auto* back = first ? first->find_sequence(names().make("SnatchBack")) : nullptr;
        if (!back || !back->outer) throw std::runtime_error("missing first-person SnatchBack");
        CHECK(back->outer->name == names().make("AS_BF_SP00_Celeste_Character1p"));
        CHECK_NEAR(w.get_float(back, "SequenceLength"), w.get_float(active_sequence(), "SequenceLength"), .001f);
        CHECK(std::any_of(first->nodes().begin(), first->nodes().end(), [&](auto* n) {
            return w.get_object(n, "AnimSeq") == back && w.get_bool(n, "bPlaying");
        }));
        Vec3 start_hand{};
        float travel = 0;
        int elapsed = 0, first_yaw = 0, his_first_yaw = 0;
        while (elapsed < 150 && move() == 18) {
            if (elapsed == hz / 2) {
                first_yaw = w.get_rot(game.pawn, "Rotation").yaw;
                his_first_yaw = w.get_rot(partner, "Rotation").yaw;
            }
            CHECK(!w.get_object(game.pawn, "Weapon"));
            // The clip carries him somewhere else, so the goal stays open.
            if (move_partner && elapsed < 100 && w.get_byte(partner, "MovementState") == 36)
                CHECK(w.get_bool(disarmed, "bUsePreciseLocation") && !w.get_bool(disarmed, "bReachedPreciseLocation"));
            if (elapsed == 15 || elapsed == 32) check_snatch_pose();
            if (elapsed >= 12 && elapsed < 60) {
                Vec3 hand{};
                CHECK(first->bone_transform(names().make("RightHand"), 1, &hand, nullptr));
                if (elapsed == 12) start_hand = hand;
                travel = std::max(travel, std::abs(hand.x-start_hand.x) + std::abs(hand.y-start_hand.y) +
                                          std::abs(hand.z-start_hand.z));
            }
            step(1);
            ++elapsed;
        }
        CHECK(travel > 10.f);
        CHECK(elapsed < 150 && w.get_byte(partner, "MovementState") != 36);
        auto* pistol = w.get_object(game.pawn, "Weapon");
        if (move_partner) {
            // At this wall he does not face her enough at the end. The exercise has failed and the game takes the pistol back.
            CHECK(w.get_float(ai, "EnemyDot") < .7f);
            CHECK(!w.is_live(pistol) && challenge() == 30);
            CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
            return;
        }
        if (!w.is_live(pistol)) throw std::runtime_error("missing pistol after SnatchBack");
        // PC recording of 25 December 2026, 30 Hz, four runs: where the clip leaves him, forward and right of the way she
        // looked before she turned with him, and how far the two have turned.
        const auto him = w.get_vec(partner, "Location"), her = w.get_vec(game.pawn, "Location");
        const float fx = UeMath::get().cos_u(first_yaw), fy = UeMath::get().sin_u(first_yaw);
        CHECK_NEAR((him.x-her.x) * fx + (him.y-her.y) * fy, 79.94f, .1f);
        CHECK_NEAR((him.y-her.y) * fx - (him.x-her.x) * fy, 41.15f, .1f);
        CHECK(std::abs(int16_t(w.get_rot(game.pawn, "Rotation").yaw - first_yaw) - 4959) <= 11);
        CHECK(std::abs(int16_t(w.get_rot(partner, "Rotation").yaw - his_first_yaw) + 32603) <= 11);
        CHECK(!w.get_object(partner, "Weapon"));
        step(150 - elapsed);
        CHECK(challenge() == 30 && !locked() && move() == 1);
        CHECK(w.get_float(ai, "EnemyDot") > .7f);
        CHECK(w.get_object(game.pawn, "Weapon") == pistol);
        // Invoke the cooked signature against the live sparring partner.
        // Misses preserve both out parameters, pitch assistance only writes distance.
        const auto center = w.get_vec(partner, "Location");
        auto origin = [&](Vec3 offset) {
            return Vec3{center.x - offset.x, center.y - offset.y, center.z - offset.z};
        };
        auto pick = [&](Vec3 offset, Vec3 dir, float range, Object* expected,
                        float expected_aim, float expected_distance,
                        float min_aim = .95f, Class* target_class = nullptr) {
            const auto start = origin(offset);
            auto field = [](Function* fn, const char* key) {
                auto* p = fn->find_prop(names().make(key));
                if (!p) throw std::runtime_error(key);
                return p->offset;
            };
            CHECK(w.event_parms(player, "PickTarget", [&](Function* fn, uint8_t* args) {
                put_object(args + field(fn, "TargetClass"), target_class);
                put_float(args + field(fn, "bestAim"), min_aim);
                put_float(args + field(fn, "bestDist"), -1.f);
                std::memcpy(args + field(fn, "FireDir"), &dir, sizeof dir);
                std::memcpy(args + field(fn, "projStart"), &start, sizeof start);
                put_float(args + field(fn, "MaxRange"), range);
            }, [&](Function* fn, const uint8_t* args) {
                Object* result;
                float aim, distance;
                std::memcpy(&result, args + field(fn, "ReturnValue"), sizeof result);
                std::memcpy(&aim, args + field(fn, "bestAim"), sizeof aim);
                std::memcpy(&distance, args + field(fn, "bestDist"), sizeof distance);
                CHECK(result == expected);
                CHECK_NEAR(aim, expected_aim, .0001f);
                CHECK_NEAR(distance, expected_distance, .001f);
            }, true));
        };
        pick({100,0,0}, {1,0,0}, 200, partner, 1.f, 100.f, .95f, partner->cls);
        pick({100,0,0}, {1,0,0}, 200, nullptr, .95f, -1.f, .95f, game.pawn->cls);
        pick({100,0,0}, {1,0,0}, 200, nullptr, 1.f, -1.f, 1.f);
        pick({100,0,0}, {.9f,0,.43589f}, 200, partner, .95f, 100.f);
        pick({100,0,0}, {.9f,.43589f,0}, 200, nullptr, .95f, -1.f);
        pick({100,0,0}, {.8f,0,.6f}, 200, nullptr, .95f, -1.f);
        // A near-vertical shot has no reliable yaw for pitch assistance.
        pick({80,0,60}, {.00005f,0,1}, 200, nullptr, .75f, -1.f, .75f);
        pick({}, {1,0,0}, 200, nullptr, .95f, -1.f);
        pick({100,0,0}, {-1,0,0}, 200, nullptr, .95f, -1.f);
        pick({100,0,0}, {1,0,0}, 100, nullptr, .95f, -1.f);
        // Verify the obstruction itself as well as the result. A pitch
        // fallback tests the centre first, a direct hit tests the eyes first.
        const Vec3 eyes{center.x, center.y, center.z + w.get_float(partner, "BaseEyeHeight")};
        const Vec3 low_cover{1000,0,-25};
        // A place of the level behind a high cover, wherever he stands.
        const Vec3 high_cover{center.x - 834.9f, center.y + 4633.f, center.z - 4988.1f};
        CHECK(session.collision.trace(origin(low_cover), center).hit);
        CHECK(!session.collision.trace(origin(low_cover), eyes).hit);
        pick(low_cover, {.9f,0,.43589f}, 1200, partner, .95f, std::hypot(low_cover.x, low_cover.z));
        CHECK(!session.collision.trace(origin(high_cover), center).hit);
        CHECK(session.collision.trace(origin(high_cover), eyes).hit);
        const float distance = std::hypot(high_cover.x, high_cover.y, high_cover.z);
        pick(high_cover, {0,1,0}, 3500, partner, high_cover.y / distance, distance);
        // Both rays cross the roof from below.
        CHECK(session.collision.trace(origin({0,0,300}), center).hit);
        CHECK(session.collision.trace(origin({0,0,300}), eyes).hit);
        pick({0,0,300}, {0,0,1}, 400, nullptr, .95f, -1.f);

        auto read_int = [&](Object* actor, const char* key) {
            auto* p = w.prop_of(actor, key);
            if (!p || p->pk != PropKind::Int) throw std::runtime_error(key);
            int32_t count;
            std::memcpy(&count, actor->props + p->offset, sizeof count);
            return count;
        };
        auto* shells = w.get_object(pistol, "ShellEjectEmitter");
        CHECK(w.is_live(shells) && w.get_bool(shells, "bHidden"));
        const auto health = read_int(partner, "Health");
        auto fire = [&](bool hold) {
            const auto before = read_int(pistol, "AmmoCount");
            step(3, MeSquare);
            CHECK(!w.get_bool(shells, "bHidden"));
            // HideShellEject is a delayed script callback. Keep the weapon
            // until it actually fires, including while Square is still down.
            for (int i = 0; i < 120 && !w.get_bool(shells, "bHidden"); ++i)
                step(1, hold ? MeSquare : 0u);
            CHECK(w.get_bool(shells, "bHidden"));
            CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
            step(1);
            CHECK_EQ(read_int(pistol, "AmmoCount"), before - 1);
            CHECK_EQ(read_int(partner, "Health"), health);
            CHECK(challenge() == 30 && !locked() && w.get_object(game.pawn, "Weapon") == pistol);
        };
        // Aim to either side. A second press must reuse the shell emitter
        // and fire once even if held through its entire hide timer.
        step(15, 0, 128, 128, 255);
        fire(false);
        step(30, 0, 128, 128, 0);
        fire(true);
        step(3, MeTriangle);
        step(90);
        CHECK(!w.get_object(game.pawn, "Weapon"));
        CHECK(challenge() == 31 && !locked() && w.get_object(ai, "Enemy") == game.pawn);

        // Wait inside the authored melee window, take the weapon again,
        // then let the tutorial start the reaction-time exercise.
        step(14, 0, 0);
        step(17);
        CHECK(w.get_byte(partner, "MovementState") == 17);
        CHECK(tree->played_animation(node) == names().make("MeleeStart"));
        CHECK(active_sequence() == tree->find_sequence(names().make("MeleeStart")));
        CHECK(hud.state().disarm_window);
        // Both views have 0.1 game seconds to blend from the attack to
        // the disarm. Keep the attack on its own channel at half speed.
        auto take_weapon = [&](float dt) {
            auto* attack = tree->custom_sequence(node);
            const float cursor = w.get_float(attack, "CurrentTime");
            step(1, MeTriangle);
            auto* snatch = tree->custom_sequence(node);
            CHECK(attack && snatch && attack != snatch);
            CHECK(w.get_name(attack, "AnimSeqName") == names().make("MeleeStart"));
            CHECK(w.get_name(snatch, "AnimSeqName") == names().make("SnatchFwd"));
            CHECK_NEAR(tree->node_weight(attack), 1.f - dt / .1f, .001f);
            CHECK_NEAR(tree->node_weight(snatch), dt / .1f, .001f);
            CHECK_NEAR(w.get_float(attack, "CurrentTime") - cursor, .5f * dt, .001f);
            CHECK(!w.get_bool(attack, "bCauseActorAnimEnd"));
            CHECK(w.get_bool(snatch, "bCauseActorAnimEnd"));
            check_snatch_pose();
            step(2, MeTriangle);
        };
        take_weapon(1.f / 30.f);
        CHECK(move() == 18 && tree->played_animation(node) == names().make("SnatchFwd"));
        step(12);
        check_snatch_pose();
        step(15);
        check_snatch_pose();
        step(183);
        CHECK(challenge() == 33 && !locked());
        step(70);
        // The C2 set supplies another Stand on this same tree.
        CHECK(tree->find_sequence(names().make("Stand")) != unarmed);
        const float reaction_idle = combat_idle();
        step(20);
        CHECK(combat_idle() != reaction_idle);
        CHECK(w.get_float(player, "ReactionTimeEnergy") >= 100.f);
        step(14, 0, 0);
        step(3, MeR2);
        // At normal speed the attack would already have connected.
        step(30);
        CHECK(w.get_bool(player, "bReactionTime"));
        CHECK_NEAR(w.get_float(w.world_info(), "TimeDilation"), .25f, .001f);
        CHECK_NEAR(w.get_float(w.world_info(), "DeltaSeconds"), .25f / hz, .0001f);
        CHECK(w.get_byte(partner, "MovementState") == 17);
        CHECK(hud.state().disarm_window && hud.state().reaction_ratio > 0.f);
        take_weapon(1.f / 120.f);
        CHECK(move() == 18 && tree->played_animation(node) == names().make("SnatchFwd"));
        step(12);
        check_snatch_pose();
        step(15);
        check_snatch_pose();
        // Main_Sequence.SeqAct_TdAIPlayAnimation_9 runs for 12 seconds.
        // Its last two seconds turn away and travel across the roof.
        watch_exit = true;
        step(313);
        CHECK(challenge() == 0 && locked());
        CHECK_NEAR(w.get_float(w.world_info(), "TimeDilation"), 1.f, .001f);
        w.kismet()->set_trace(true);
        step(390);
        std::printf("SP00 exit %d Hz ticks=%d closest=%.2f travel=%.2f turn=%d\n",
                    hz, exit_ticks, closest, exit_distance, exit_turn);
        CHECK(exit_ticks > 11 * hz);
        CHECK(closest > 150.f);
        // PC recording of 25 December 2026, 30 Hz: the same clip turns him by 15,780 and takes him 383.81 units in 359 ticks.
        CHECK(std::abs(exit_turn + 15780) <= 2);
        if (hz == 30) CHECK_NEAR(exit_distance, 383.81f, .3f);
        CHECK(exit_distance > 350.f);
        CHECK(w.get_bool(partner, "bHidden") && w.get_byte(partner, "MovementState") == 1);
        CHECK(!locked());
        const auto& events = w.kismet()->trace_lines();
        CHECK(std::any_of(events.begin(), events.end(), [](const auto& event) {
            return event.second.find("activate TdGame.SeqAct_TdTutorialCompleted ") != std::string::npos;
        }));
    }
    CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
}

}  // namespace

TEST(me_training_sp00_first_punch_without_retry) {
    for (int hz : {30, 60}) combat_from_checkpoint(CombatRun::FirstPunch, hz);
}

TEST(me_training_sp00_combat_from_checkpoint) {
    combat_from_checkpoint(CombatRun::Full);
}

TEST(me_training_sp00_obstructed_rear_disarm) {
    combat_from_checkpoint(CombatRun::Obstructed);
}

TEST(me_training_sp00_combat_from_checkpoint_60hz) {
    combat_from_checkpoint(CombatRun::Full, 60);
}

// A timer of the game asks once a second for a native that is not here. The program of the player
// goes on and says it once, a strict one gives up the view.
TEST(me_a_missing_native_ends_only_a_strict_game) {
    const char* data = std::getenv("ME_SIM_PERF_PACK");
    const char* alc = std::getenv("ME_SIM_PERF_ALC");
    if (!data || !alc) { amrtest::skip("ME_SIM_PERF_PACK/ALC unset"); return; }
    for (const bool strict : {true, false}) {
        MeRuntime runtime;
        CHECK(runtime.boot(data, "INT", [](const auto&) {}, MeRuntime::Use::PrepareWorld));
        MeWorld session(runtime);
        std::string error;
        if (!session.prepare(alc, error)) throw std::runtime_error(error);
        const auto game = session.start();
        if (!game.error.empty() || !game.pawn) throw std::runtime_error("start failed " + game.error);
        auto& w = session.world;
        runtime.vm->set_strict(strict);
        CHECK(runtime.vm->register_native("Engine.GameInfo.DoNavFearCostFallOff", nullptr));
        PadSample pad;
        pad.dt = 1.f / 30;
        PlayerCameraPOV view;
        const auto play = [&](int ticks) {
            for (int i = 0; i < ticks; ++i) session.tick_pad(pad);
            return session.player_view(view, error);
        };
        CHECK(play(45));
        CHECK(w.script_errors().empty() && w.take_script_errors().empty());
        w.set_bool(game.game, "bDoFearCostFallOff", true);
        const bool on = play(90);
        CHECK_EQ(on, !strict);
        const auto said = w.take_script_errors();
        CHECK(!said.empty() && said.back() == "native not implemented: Engine.GameInfo.DoNavFearCostFallOff");
        CHECK_EQ(said.size(), size_t(strict ? 2 : 1));
        CHECK_EQ(play(90), !strict);
        CHECK(w.take_script_errors().empty());
        CHECK_EQ(w.script_errors().size(), said.size());
    }
}
