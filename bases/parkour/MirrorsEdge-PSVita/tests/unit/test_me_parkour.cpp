#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <map>
#include <string>
#include <tuple>
#include <vector>

#include "core/actor_collision.h"
#include "core/audio_ring.h"
#include "core/audio_runtime.h"
#include "core/kismet.h"
#include "core/me_parkour.h"
#include "core/me_sp01.h"
#include "core/me_zipline.h"
#include "core/particle_source.h"
#include "core/me_trace.h"
#include "core/movement.h"
#include "core/ue_math.h"
#include "me_opening_locks.h"
#include "test.h"

using namespace amr;

namespace {
// Unobstructed flight on the flat SP00 approach. TdGame #14021 sets
// WantedJumpVelocity. 00EF9260 integrates once, 00C1254A stores the
// binary32 world coordinate, then 012C253C..2653 doubles the measured
// velocity and subtracts the old value. Rounding relative height instead
// loses part of every stride at Z ~5853.
struct FlightAxis {
    float position, speed;
    void advance(float acceleration, float dt) {
        const float previous = position;
        position += (speed + acceleration * dt) * dt;
        speed = 2.f * ((position - previous) * (1.f / dt)) - speed;
    }
};

void check_sp00_arc(int hz, int run_ticks, const char* data, const char* alc, int side = 0) {
    MeRuntime runtime;
    if (!runtime.boot(data, "INT", [](const auto& s) { std::puts(s.c_str()); }, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("SP00 jump boot failed");
    MeWorld session(runtime);
    std::string why;
    if (!session.prepare(alc, why)) throw std::runtime_error(why);
    const auto game = session.start();
    me_keep_tutorial_input(session.world);
    auto* pawn = game.pawn;
    CHECK(game.error.empty() && pawn && game.player_input);
    if (!game.error.empty() || !pawn || !game.player_input) return;
    auto& w = session.world;
    PadSample pad{};
    pad.dt = 1.f / hz;
    for (int i = 0; i < hz; ++i) CHECK(session.tick_pad(pad));
    if (run_ticks) {
        pad.ly = 0;
        for (int i = 0; i < run_ticks; ++i) CHECK(session.tick_pad(pad));
    }
    const auto approach = w.get_vec(pawn, "Velocity");
    const auto landings = pawn_movement_info(pawn).landings;
    // ATdPlayerController runs PlayerMove before the pawn is integrated.
    // The press tick contributes a full step of travel and gravity.
    const auto start = w.get_vec(pawn, "Location");
    const Vec3 launch{run_ticks ? approach.x + 100.f : 0.f, 0.f, 630.f};
    pad.buttons = MeL1;
    PlayerCameraPOV view;
    if (!session.player_view(view, why)) throw std::runtime_error(why);
    float last = start.z, peak = 0, max_dz = 0, max_camera_dz = 0;
    bool down = false;
    int landed = 0;
    float distance = 0, travel = 0, vx = launch.x;
    FlightAxis vertical{start.z, launch.z}, lateral{start.y, 0};
    CHECK_NEAR(start.z, 5760.f + 90.f + 3.15f, .002f);
    const float limit = w.get_float(pawn, "AccelRate") * w.get_float(pawn, "AirControl");
    CHECK_NEAR(limit, 153.6f, .01f);
    for (int i = 1; i <= 2 * hz; ++i) {
        if (i * 10 >= hz) {
            pad.buttons = 0;
            pad.ly = 128;
        }
        if (i > 1 && side) {
            pad.ly = 128;
            pad.lx = i * 2 > hz ? 128 : side < 0 ? 0 : 255;
        }
        CHECK(session.tick_pad(pad));
        if (i == 1) {
            CHECK(w.get_byte(pawn, "MovementState") == 11);
            CHECK(w.get_byte(pawn, "Physics") == PHYS_Falling);
            CHECK_NEAR(w.get_vec(pawn, "Location").z - start.z,
                       pad.dt * (630.f - 800.f * pad.dt), .002f);
        }
        const auto acc = w.get_vec(pawn, "Acceleration");
        const auto pos = w.get_vec(pawn, "Location");
        const auto vel = w.get_vec(pawn, "Velocity");
        if (!landed) {
            // The first sample still carries walking acceleration. It is
            // capped. The subsequent lateral sprint samples are below the
            // same limit, and neutral must preserve airborne momentum.
            if (i == 1 && run_ticks) {
                CHECK(acc.x > limit);
                FlightAxis forward{start.x, launch.x};
                forward.advance(limit, pad.dt); // 012C0C96 caps the press sample
                CHECK_NEAR(pos.x, forward.position, .001f);
                CHECK_NEAR(vel.x, forward.speed, .01f);
            }
            if (side) {
                if (i > 1 && i * 2 <= hz) {
                    CHECK(side * acc.y > 0.f && side * acc.y < limit);
                    CHECK_NEAR(acc.x, 0.f, .01f);
                } else CHECK_NEAR(acc.y, 0.f, .01f);
            }
            if (w.get_byte(pawn, "Physics") == PHYS_Falling) {
                vertical.advance(-800.f, pad.dt);
                lateral.advance(acc.y, pad.dt);
                travel += .5f * (vx + vel.x) * pad.dt;
                vx = vel.x;
            } else {
                // The neutral landing stride hits the Z=5760 box (triangles
                // 68815/68816). 00DBB04D backs off one unit along the sweep.
                // 012C1751 refunds the rest to walking, which brakes in XY.
                const float dx = vx * pad.dt, dy = lateral.speed * pad.dt;
                const float dz = (vertical.speed - 800.f * pad.dt) * pad.dt;
                const float length = std::sqrt(dx*dx + dy*dy + dz*dz);
                const float impact = (5850.f - vertical.position) / dz - 1.f / length;
                CHECK(impact > 0 && impact < 1);
                const float remainder = (1.f - impact) * pad.dt;
                travel += dx * impact + vel.x * remainder;
                lateral.position += dy * impact + vel.y * remainder;
                // The first downward probe sees <1.9 after pullback and
                // raises the centre by 2.15 (012C00BD..0119).
                vertical.position += dz * impact;
                vertical.position += 2.15f;
            }
            if (side) {
                CHECK_NEAR(pos.y, lateral.position, .05f);
                if (w.get_byte(pawn, "Physics") == PHYS_Falling)
                    CHECK_NEAR(vel.y, lateral.speed, .05f);
            }
        } else if (vertical.position - 5851.f < 1.9f) {
            // The next probe settles below-band contacts. In-band contacts
            // stay where the first correction left them.
            vertical.position = 5853.15f;
        }
        const float dz = pos.z - last;
        const float camera = view.location.z;
        if (!session.player_view(view, why)) throw std::runtime_error(why);
        max_camera_dz = std::max(max_camera_dz, std::fabs(camera - view.location.z));
        max_dz = std::max(max_dz, std::fabs(dz));
        CHECK(std::fabs(dz) < 40 && std::fabs(camera - view.location.z) < 40);
        CHECK_NEAR(pos.z, vertical.position, .002f);
        if (dz < 0.f) down = true;
        if (landed && i == landed + 1) CHECK_NEAR(dz, vertical.position - last, .002f);
        else if (down) CHECK(dz <= .01f);
        peak = std::max(peak, pos.z - start.z);
        last = pos.z;
        if (std::getenv("ME_PARKOUR_TRACE"))
            std::printf("jump hz=%d run=%d i=%d x=%.3f z=%.3f dz=%.3f camera=%.3f vx=%.2f vz=%.2f\n",
                        hz, run_ticks, i, pos.x, pos.z, dz, view.location.z, vel.x, vel.z);
        if (!landed && w.get_byte(pawn, "Physics") == PHYS_Walking) {
            landed = i;
            distance = pos.x - start.x;
        }
        if (!landed) {
            CHECK(vel.x >= launch.x - .1f);
            CHECK_NEAR(vel.z, vertical.speed, .002f);
            CHECK(!pawn_movement_info(pawn).on_floor);
        }
        if (landed && i >= landed + hz / 4) break;
    }
    CHECK(down);
    if (side) CHECK(side * (lateral.position - start.y) > 40.f);
    CHECK_NEAR(peak, 124.f, .05);
    // Include the remaining forward input in the airborne displacement.
    CHECK_NEAR(distance, travel, .05f);
    CHECK(landed == int(std::ceil(2.f * launch.z * hz / 1600.f)));
    CHECK(w.get_byte(pawn, "MovementState") == 1 && pawn_movement_info(pawn).on_floor);
    CHECK(pawn_movement_info(pawn).landings == landings + 1);
    CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
    std::printf("SP00 jump %d Hz run=%d vx=%.3f distance=%.3f peak=%.3f max dz=%.3f camera=%.3f landing=%d\n",
                hz, run_ticks, launch.x, distance, peak, max_dz, max_camera_dz, landed);
}
}  // namespace

TEST(me_parkour_sp00_component_switched_off_keeps_its_owner) {
    const char* data = std::getenv("ME_SP00_DATA");
    const char* alc = std::getenv("ME_SP00_ALC");
    if (!data && !alc) return;
    CHECK(data && alc);
    if (!data || !alc) return;
    MeRuntime runtime;
    if (!runtime.boot(data, "INT", [](const auto&) {}, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("SP00 collision boot failed");
    MeWorld session(runtime);
    std::string why;
    if (!session.prepare(alc, why)) throw std::runtime_error(why);
    auto* pawn = session.start().pawn;
    auto& w = session.world;
    auto* cls = runtime.linker.find_class("Engine.CylinderComponent");
    CHECK(pawn && cls);
    if (!pawn || !cls) return;
    auto* cylinder = runtime.vm->new_object(cls, pawn, names().make("MotionTestCylinder"));
    w.set_object(cylinder, "Owner", pawn);
    w.set_object(pawn, "CollisionComponent", cylinder);
    CHECK(pawn && cylinder && w.get_object(cylinder, "Owner") == pawn);
    if (!pawn || !cylinder) return;
    auto* fn = runtime.linker.find_function(cylinder->cls, names().make("SetActorCollision"));
    auto native = fn ? w.vm().native_of(fn) : nullptr;
    CHECK(native);
    if (!native) return;
    auto toggle = [&](bool enabled) {
        const uint8_t args[] = {uint8_t(enabled ? EX_True : EX_False), EX_True, EX_EndFunctionParms};
        Frame frame{};
        frame.node = fn;
        frame.object = cylinder;
        frame.code = args;
        frame.code_size = sizeof args;
        native(*runtime.vm, frame, cylinder, nullptr);
        CHECK(w.get_bool(cylinder, "CollideActors") == enabled);
        CHECK(w.get_bool(pawn, "bCollideActors"));  // PC 0x00d32520 writes the component alone
        const auto& candidates = w.motion_candidates();
        CHECK(std::find(candidates.begin(), candidates.end(), pawn) != candidates.end());
    };
    toggle(false);
    toggle(true);
}

TEST(me_parkour_sp00_mesh_offset_recovery) {
    const char* data = std::getenv("ME_SP00_DATA");
    const char* alc = std::getenv("ME_SP00_ALC");
    if (!data || !alc) return;
    for (int hz : {30, 60}) {
        MeRuntime runtime;
        if (!runtime.boot(data, "INT", [](const auto&) {}, MeRuntime::Use::PrepareWorld))
            throw std::runtime_error("SP00 mesh recovery boot failed");
        MeWorld session(runtime);
        std::string why;
        if (!session.prepare(alc, why)) throw std::runtime_error(why);
        auto* pawn = session.start().pawn;
        me_keep_tutorial_input(session.world);
        auto& w = session.world;
        auto* first = apt::property(pawn, "Mesh1p").object();
        auto* third = apt::property(pawn, "Mesh3p").object();
        CHECK(first && third && first != third);
        if (!first || !third || first == third) return;
        PadSample pad{};
        pad.dt = 1.f / hz;
        CHECK(session.tick_pad(pad));
        const float target = w.get_float(pawn, "TargetMeshTranslationZ");
        w.set_vec(first, "Translation", {0.f, 0.f, target - 24.f});
        w.set_vec(third, "Translation", {0.f, 0.f, target + .5f});
        me_offset_mesh_xy(w, pawn, {40.f, -.5f, 0.f}, false);
        CHECK(session.tick_pad(pad));
        CHECK_EQ(w.get_byte(pawn, "MovementState"), 1);
        CHECK_NEAR(w.get_vec(first, "Translation").x, 32.f, .001f);
        CHECK_NEAR(w.get_vec(third, "Translation").y, -.5f, .001f);
        CHECK_NEAR(w.get_vec(first, "Translation").z, target - 24.f + 240.f / hz, .001f);
        CHECK_NEAR(w.get_vec(third, "Translation").z, target, .001f);

        pad.buttons = MeL1;
        CHECK(session.tick_pad(pad));
        CHECK_EQ(w.get_byte(pawn, "MovementState"), 11);
        const auto start = w.get_vec(first, "Translation");
        pad.buttons = 0;
        CHECK(session.tick_pad(pad));
        for (auto* mesh : {first, third}) {
            const auto v = w.get_vec(mesh, "Translation");
            CHECK_NEAR(v.x, start.x - 100.f / hz, .001f);
            CHECK_NEAR(v.y, 0.f, .001f);
        }
        for (int i = 0; i < hz / 3; ++i) CHECK(session.tick_pad(pad));
        for (auto* mesh : {first, third}) {
            const auto v = w.get_vec(mesh, "Translation");
            CHECK_NEAR(v.x, 0.f, .001f);
            CHECK_NEAR(v.y, 0.f, .001f);
            CHECK_NEAR(v.z, w.get_float(pawn, "TargetMeshTranslationZ"), .001f);
        }
    }
}

TEST(me_parkour_sp00_jump_trajectories) {
    const char* data = std::getenv("ME_SP00_DATA");
    const char* alc = std::getenv("ME_SP00_ALC");
    if (!data && !alc) return;
    CHECK(data && alc);
    if (!data || !alc) return;
    for (int hz : {30, 60})
        for (int ticks : {0, hz / 2, 2 * hz}) check_sp00_arc(hz, ticks, data, alc);
}

static void check_coil_boost(const char* data, const char* alc, int hz, bool ceiling) {
    MeRuntime runtime;
    if (!runtime.boot(data, "INT", [](const auto&) {}, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("SP00 coil boot failed");
    MeWorld session(runtime);
    std::string why;
    if (!session.prepare(alc, why)) throw std::runtime_error(why);
    const auto game = session.start();
    me_keep_tutorial_input(session.world);
    auto& w = session.world;
    auto* pawn = game.pawn;
    if (!pawn || !game.error.empty()) throw std::runtime_error("SP00 coil start failed");
    auto* move = apt::property(pawn, "Moves").element(61).object();
    CHECK(move);
    if (!move) return;
    auto pos = [&] { return w.get_vec(pawn, "Location"); };
    auto feet = [&] { return pos().z - actor_shape(w, pawn).half_extent.z; };
    PadSample pad{};
    pad.dt = 1.f / hz;
    auto step = [&](int count, uint32_t buttons) {
        pad.buttons = buttons;
        for (int i = 0; i < count; ++i) CHECK(session.tick_pad(pad));
    };
    step(hz, 0);
    pad.ly = 0;
    step(hz / 2, 0);
    const float ground = feet();
    FlightAxis jump{pos().z, 630.f};
    const float start_z = jump.position;
    for (int i = 0; i < hz / 5; ++i) jump.advance(-800.f, pad.dt);
    step(hz / 5, MeL1);
    CHECK(w.get_byte(pawn, "MovementState") == 11);
    const float rise = 240.f * pad.dt;
    const int count = hz == 30 ? 8 : 15;
    step(1, MeL1 | MeL2);
    CHECK(w.get_byte(pawn, "MovementState") == 61);
    CHECK_NEAR(w.get_float(move, "HeightBoostLeft"), 60.f - rise, .001f);
    if (ceiling) {
        GeometryCollisionWorld barrier;
        const auto start = pos();
        const float gap = 2.f;
        Object* owner = nullptr;
        for (auto* a : w.actors())
            if (!owner && a && w.get_bool(a, "bWorldGeometry") && w.get_bool(a, "bCollideActors") && !w.get_bool(a, "bDeleteMe")) owner = a;
        CHECK(owner);
        barrier.geometry.add_box({start.x, start.y, start.z + actor_shape(w, pawn).half_extent.z + gap + 5},
                                 {90, 90, 5}, owner, nullptr, CollisionSource::Box);
        barrier.geometry.finalize();
        struct Restore {
            CollisionWorld* prev = collision_world();
            ~Restore() { set_collision_world(prev); }
        } restore;
        set_collision_world(&barrier);
        const float vz = w.get_vec(pawn, "Velocity").z;
        me_tick_player_move(w, pawn, pad.dt);
        // MoveActor (00C12050) stops a tenth of the step before the simple body of a mesh (00DBB00E).
        std::printf("    ceiling, %d ticks a second: rose %.3f\n", hz, double(pos().z - start.z));
        CHECK_NEAR(pos().z - start.z, gap - rise * .1f, .002f);
        CHECK_NEAR(w.get_float(move, "HeightBoostLeft"), 60.f - rise * 2, .001f);
        CHECK_NEAR(w.get_vec(pawn, "Velocity").z, vz, .001f);
        return;
    }
    // The final step spends a full tick, even if the remaining rise is smaller.
    for (int i = 1; i <= count + 2; ++i) {
        if (i > 1) step(1, MeL2);
        // 0120BF70 moves upward before physics without changing velocity.
        jump.advance(-800.f, pad.dt);
        const float boost = std::min(i, count) * rise;
        CHECK_NEAR(w.get_float(move, "HeightBoostLeft"), 60.f - boost, .001f);
        CHECK_NEAR(feet() - ground, jump.position - start_z + boost, .002f);
        CHECK_NEAR(w.get_vec(pawn, "Velocity").z, jump.speed, .002f);
    }
    CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
}

TEST(me_parkour_sp00_coil_boost) {
    const auto* data = std::getenv("ME_SP00_DATA");
    const auto* alc = std::getenv("ME_SP00_ALC");
    if (!data && !alc) return;
    CHECK(data && alc);
    if (data && alc)
        for (int hz : {30, 60})
            for (bool ceiling : {false, true}) check_coil_boost(data, alc, hz, ceiling);
}

enum class AirTurnExit { Stand, RollBack, RollOffRoof };

static void check_sp00_air_turn(const char* data, const char* alc, int hz, AirTurnExit exit) {
    MeRuntime runtime;
    if (!runtime.boot(data, "INT", [](const auto&) {}, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("SP00 turn boot failed");
    MeWorld session(runtime);
    std::string why;
    if (!session.prepare(alc, why)) throw std::runtime_error(why);
    const auto game = session.start();
    me_keep_tutorial_input(session.world);
    auto& w = session.world;
    auto* pawn = game.pawn;
    if (!pawn || !game.error.empty()) throw std::runtime_error("SP00 turn start failed");
    auto state = [&] { return w.get_byte(pawn, "MovementState"); };
    auto pos = [&] { return w.get_vec(pawn, "Location"); };
    auto velocity = [&] { return w.get_vec(pawn, "Velocity"); };
    auto yaw = [&] { return w.get_rot(pawn, "Rotation").yaw; };
    auto play = [&](int count, uint32_t buttons = 0, int ly = 128) {
        PadSample pad{};
        pad.buttons = buttons;
        pad.ly = ly;
        pad.dt = 1.f / hz;
        for (int i = 0; i < count; ++i)
            if (!session.tick_pad(pad)) throw std::runtime_error("SP00 lost turn tick");
    };
    play(hz);
    const bool back = exit != AirTurnExit::Stand;
    if (back) {
        // Sprint towards the first ramp. A later departure puts the
        // landing close enough for EvadeRoll to carry us off the roof.
        const float edge = exit == AirTurnExit::RollOffRoof ? -1560.f : -1760.f;
        for (int i = 0; i < hz * 8 && pos().x < edge; ++i) play(1, 0, 0);
    } else play(hz / 4, 0, 0);
    const auto start_yaw = yaw();
    // Turning in air shortens the cylinder from 90 to 61. Compare feet.
    auto feet = [&] { return pos().z - actor_shape(w, pawn).half_extent.z; };
    const float takeoff = feet();
    const auto landings = pawn_movement_info(pawn).landings;
    play(hz / 4, MeL1, 0);
    CHECK(state() == 11);
    play(1, MeR1, 0);
    CHECK(state() == 25);
    bool intermediate = false;
    float peak = feet();
    for (int i = 0; i < hz && state() == 25; ++i) {
        peak = std::max(peak, feet());
        const auto turn = std::abs(int(int16_t(yaw() - start_yaw)));
        intermediate |= turn > 5000 && turn < 27000;
        play(1);
    }
    // A turn in mid-air must keep the original leap's vertical trajectory.
    CHECK_NEAR(peak - takeoff, 124.f, .1f);
    CHECK(intermediate && std::abs(int(int16_t(yaw() - start_yaw))) > 32000);
    CHECK(state() == 26 && w.get_byte(pawn, "Physics") == PHYS_Walking);
    const auto landed = pos();
    play(hz / 4);
    CHECK(state() == 26 && pawn_movement_info(pawn).landings == landings + 1);
    bool rolling = false;
    for (int i = 0; i < hz * 2 && state() == 26; ++i) {
        play(1, 0, back ? 255 : 0);
        rolling |= w.get_bool(pawn, "bIsUsingRootMotion");
    }
    CHECK(rolling == back && pawn_movement_info(pawn).landings == landings + 1);
    CHECK(!w.get_bool(pawn, "bIsUsingRootMotion"));
    if (exit == AirTurnExit::RollOffRoof) {
        CHECK(state() == 2 && w.get_byte(pawn, "Physics") == PHYS_Falling);
        CHECK(velocity().x > 50.f);
        // The interrupted clip must not turn a fall into another landing.
        play(hz);
        CHECK(velocity().z < -650.f && pos().z < landed.z - 200.f);
        CHECK(pawn_movement_info(pawn).landings == landings + 1);
    } else {
        CHECK(state() == 1 && pawn_movement_info(pawn).on_floor);
        if (back) {
            // One root track, with enough travel to climb the sloped
            // surface. A second application would already cross the gap.
            CHECK(pos().x - landed.x > 165.f && pos().x - landed.x < 205.f);
            CHECK(pos().z - landed.z > 40.f);
        } else CHECK_NEAR(pos().x, landed.x, 3.f);
        CHECK(std::abs(int(int16_t(yaw() - w.get_rot(game.player_controller, "Rotation").yaw))) < 128);
        play(hz, 0, 0);
        CHECK(state() == 1 && velocity().x < -350.f);
    }
    CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
}

TEST(me_parkour_sp00_air_turn_and_get_up) {
    const char* data = std::getenv("ME_SP00_DATA");
    const char* alc = std::getenv("ME_SP00_ALC");
    if (!data || !alc) return;
    for (int hz : {30, 60})
        for (auto exit : {AirTurnExit::Stand, AirTurnExit::RollBack, AirTurnExit::RollOffRoof})
            check_sp00_air_turn(data, alc, hz, exit);
}

TEST(me_parkour_sp00_air_control) {
    const char* data = std::getenv("ME_SP00_DATA");
    const char* alc = std::getenv("ME_SP00_ALC");
    if (!data || !alc) return;
    for (int hz : {30, 60})
        for (int side : {-1, 1}) check_sp00_arc(hz, hz / 2, data, alc, side);
}

static void check_sp00_run_input(const char* data, const char* alc, int hz) {
    MeRuntime runtime;
    if (!runtime.boot(data, "INT", [](const auto&) {}, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("SP00 run boot failed");
    MeWorld session(runtime);
    std::string why;
    if (!session.prepare(alc, why)) throw std::runtime_error(why);
    const auto game = session.start();
    me_keep_tutorial_input(session.world);
    auto* pawn = game.pawn;
    auto* pc = game.player_controller;
    if (!game.error.empty() || !pawn || !game.player_input || !pc) throw std::runtime_error("SP00 run start failed");
    auto& w = session.world;
    PadSample pad{};
    pad.dt = 1.f / hz;
    for (int i = 0; i < hz; ++i) CHECK(session.tick_pad(pad));
    w.set_vec(pawn, "Location", {-4813.f, -7900.f, 5850.f});
    w.set_rot(pawn, "Rotation", {});
    w.set_rot(pawn, "DesiredRotation", {});
    w.set_rot(pc, "Rotation", {});
    CHECK(place_pawn_on_floor(w, pawn));
    auto speed = [&] { return w.get_vec(pawn, "Velocity").x; };
    auto hold = [&](int ly, int ticks) {
        pad.ly = ly;
        for (int i = 0; i < ticks; ++i) CHECK(session.tick_pad(pad));
    };
    // Neighbouring pad bytes straddle PlayerWalking's strict 0.7 gate.
    // The press tick contributes to velocity. A single 30 Hz stride
    // evaluates the light curve once, with the speed before the stride.
    hold(32, 2 * hz / 5);
    CHECK_NEAR(w.get_float(game.player_input, "aForward"), .70588f, .0001f);
    CHECK_NEAR(speed(), hz == 30 ? 398.88f : 387.42f, .05f);
    hold(32, 3 * hz / 5);
    // 012C08C5..012C0948 feeds each float displacement back into the
    // next stride. On Tutorial_p.StaticMeshActor_162 (Z 5760), the last
    // 60 Hz stride goes from X -4453.1796875 to -4444.4423828125.
    CHECK_NEAR(speed(), hz == 30 ? 529.20f : 8.7373046875f / pad.dt, .05f);
    hold(128, hz);
    CHECK_NEAR(speed(), 0.f, .01f);
    CHECK_NEAR(w.get_float(pawn, "SpeedSprintEnergy"), 0.f, .01f);
    hold(33, hz);
    CHECK_NEAR(w.get_float(game.player_input, "aForward"), .69669f, .0001f);
    CHECK_NEAR(speed(), hz == 30 ? 281.61f : 281.55f, .05f);

    // A diagonal run must also be steerable and stoppable at both rates.
    pad.lx = 142;
    hold(12, hz);
    CHECK(speed() > 500.f && w.get_vec(pawn, "Velocity").y > 40.f);
    pad.lx = 128;
    hold(255, hz / 2);
    CHECK(speed() < -300.f);
    hold(128, hz);
    CHECK_NEAR(speed(), 0.f, .01f);
    CHECK_NEAR(w.get_vec(pawn, "Velocity").y, 0.f, .01f);

    // A held stick must not be sampled again part way through physics.
    // In particular, starting from rest cannot become a sprint mid-tick.
    int risers = 0;
    for (int i = 0; i < hz / 2; ++i) {
        const auto origin = w.get_vec(pawn, "Location");
        const auto old = w.get_vec(pawn, "Velocity");
        hold(12, 1);
        const auto acc = w.get_vec(pawn, "Acceleration");
        const auto expected = me_walk_velocity(w, pawn, old, acc, {0,0,1},
                                               w.get_float(pawn, "GroundSpeed"), pad.dt, false);
        // TdGame #6555/#21045 has radius 30. The cylinder crosses
        // Tutorial_p.StaticMeshActor_432 at (-3791.335,-7821.907),
        // Z 5759.948..5778.345. StepUp (012B79FE..012B7A35) adds
        // 0.1 * Normal to the rise before consuming the remaining stride.
        const float stride = expected.x * pad.dt;
        const bool step = origin.x + 30.f < -3791.335f && origin.x + stride + 30.f >= -3791.335f;
        risers += step;
        const float dx = w.get_vec(pawn, "Location").x - origin.x;
        CHECK_NEAR(dx, stride - (step ? .1f : 0.f), .002f);
        CHECK_NEAR(speed(), dx * (1.f / pad.dt), .002f);
    }
    CHECK(risers == 1);
    CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
}

TEST(me_parkour_sp00_run_input) {
    const char* data = std::getenv("ME_SP00_DATA");
    const char* alc = std::getenv("ME_SP00_ALC");
    if (!data || !alc) return;
    for (int hz : {30, 60}) check_sp00_run_input(data, alc, hz);
}

enum class LedgeDrop { Catch, DenyHands, DenyHandsOverlap, TooLate, TooFar, LowerTrim };

// Tutorial_p StaticMeshActor_328 spans X [-351,-349]. The next cover
// starts at -347 and 5413 is its underside. 00DBB00E puts the face at
// -352. 011F4D5F..011F4E39 adds Default__TdPawn.LedgeFindDepth (4),
// so the vertical ray at -348 misses both hulls (00DD2176). FindLedgeEx
// returns wall code 1 with the forward hit's Z retained (011F4F98).
static void check_sp00_trim_miss(World& w, Object* pawn, float before_z) {
    CHECK_NEAR(w.get_float(pawn, "LedgeFindDepth"), 4.f, .001f);
    CHECK_EQ(w.get_byte(pawn, "MovementState"), 2);
    const auto wall = w.get_vec(pawn, "MoveLedgeLocation");
    CHECK_NEAR(wall.x, -352.f, .02f);
    CHECK_NEAR(wall.z, before_z + 22.f, .02f);
}

static void check_sp00_falling_ledge(const char* data, const char* alc, int hz, LedgeDrop drop) {
    MeRuntime runtime;
    if (!runtime.boot(data, "INT", [](const auto&) {}, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("SP00 ledge boot failed");
    MeWorld session(runtime);
    std::string why;
    if (!session.prepare(alc, why)) throw std::runtime_error(why);
    const auto game = session.start();
    me_keep_tutorial_input(session.world);
    auto* pawn = game.pawn;
    if (!game.error.empty() || !pawn || !game.player_input) throw std::runtime_error("SP00 ledge start failed");
    auto& w = session.world;
    PadSample pad{};
    pad.dt = 1.f / hz;
    for (int i = 0; i < hz; ++i) CHECK(session.tick_pad(pad));

    // Drop beside the far lip at (-378, -7893, 5800). All upper starts are
    // within the 200-unit hand trace, but with no approach velocity the
    // native reach is only 80. Let the loss of support start Falling.
    Vec3 start{-480.f, -7893.f, 5890.f};
    const bool denied = drop == LedgeDrop::DenyHands || drop == LedgeDrop::DenyHandsOverlap;
    if (drop == LedgeDrop::Catch || denied) start.x = -410.f;
    if (denied) {
        // The original half-second setup assumed a 200 UU descent.
        // At 30 Hz 012C253C gives 199.951172. Keep both sides of the
        // exact 5792 boundary (012053A0, 011F47A0): Z + 22 + 80.
        // Under the denied top both rays start in BlockingVolume_18, Z 5760 to
        // 5800. Its underside is not a ledge (me_parkour_sp00_volume_underside).
        if (hz == 30 && drop == LedgeDrop::DenyHands) {
            FlightAxis half_second{start.z, 0};
            for (int i = 0; i < hz / 2; ++i) half_second.advance(-800.f, pad.dt);
            CHECK_EQ(half_second.position, 5690.048828125f);
            start.z -= half_second.position - 5690.f;
        }
        // Same reachable drop as Catch, but the top component refuses
        // hand plants independently of its owner and the vertical wall.
        SweepHit lip{};
        CHECK(session.collision.line_trace({-361.f, start.y, 5890.f},
                                           {-361.f, start.y, 5750.f}, {}, &lip));
        CHECK(lip.component && !w.get_bool(lip.component, "bDenyHandMoves"));
        w.set_bool(lip.component, "bDenyHandMoves", true);
        CHECK(w.get_bool(lip.component, "bDenyHandMoves"));
    }
    // Place the target just within one horizontal step when the
    // hands have already fallen below it. A stride covers 300 / hz.
    // The simple-body pullback also moves the wall one unit toward the
    // pawn (00DBB00E). Keep the 30 Hz approach just outside the 80-unit
    // eligibility sphere at Z=5762 (011F9C30).
    if (drop == LedgeDrop::TooLate) start.x = hz == 30 ? -438.75f : -434.f;
    // Isolate the last approach to the lower trim. The hulls of the PC hold the box at X = -383
    // (StaticMeshActor_328); -377.25 was inside them.
    if (drop == LedgeDrop::LowerTrim) start = {-383.f, -7893.f, 5359.f};
    w.set_vec(pawn, "Location", start);
    w.set_rot(pawn, "Rotation", {});
    w.set_rot(pawn, "DesiredRotation", {});
    w.set_rot(game.player_controller, "Rotation", {});
    int fall = -1, align = -1, hang = -1, climb = -1, landed = -1;
    FlightAxis descent_arc{start.z, 0};
    bool missed = false;
    for (int i = 0; i < 4 * hz; ++i) {
        // The first step leaves the ground. On the next input tick L
        // must see Falling. A separate edge requests the pull-up later.
        const bool pull = hang >= 0 && i - hang >= hz / 2;
        pad.ly = pull ? 0 : 128;
        pad.buttons = (i == 1 || (pull && i - hang < 2 * hz / 3)) ? MeL1 : 0u;
        const auto before = w.get_vec(pawn, "Location");
        const auto velocity = w.get_vec(pawn, "Velocity");
        CHECK(session.tick_pad(pad));
        const auto state = w.get_byte(pawn, "MovementState");
        CHECK(state != 11);
        const auto pos = w.get_vec(pawn, "Location");
        if (state == 2 && fall < 0) fall = i;
        if (i > 0) descent_arc.advance(-800.f, pad.dt);
        if (drop == LedgeDrop::LowerTrim) {
            CHECK_EQ(state, 2);
            CHECK_EQ(w.get_byte(pawn, "OldMovementState"), 1);
            if (i >= 2) check_sp00_trim_miss(w, pawn, before.z);
            CHECK_NEAR(pos.x, start.x, .02f);
            CHECK_NEAR(pos.z, descent_arc.position, .002f);
            if (pos.z < 5300.f) break;
            continue;
        }
        if (drop == LedgeDrop::DenyHandsOverlap) {
            CHECK_EQ(state, 2);
            if (i == 16) CHECK_EQ(before.z, 5690.048828125f);
            if (i == 17) CHECK_EQ(before.z, 5662.5f);
        }
        if (drop == LedgeDrop::Catch && state == 14) {
            // The final XY step is short enough to align immediately.
            // The PC predicts descent before compensating for gravity.
            const float descent = std::max(velocity.z, (5801.f - 92.8f - before.z) / pad.dt);
            CHECK_NEAR(pos.z, before.z + descent * pad.dt, .02f);
            CHECK_NEAR(w.get_vec(pawn, "Velocity").z, descent - 800.f * pad.dt, .05f);
        } else if (drop != LedgeDrop::Catch) {
            if (state != 2 && state != 14) break;
            // Until the last horizontal step, IntoGrab steers at 300 and
            // keeps the unimpeded falling trajectory, including on failure.
            // The first unsupported walking tick enters Falling. The
            // next tick is the first one to integrate gravity.
            if (drop == LedgeDrop::TooFar)
                CHECK(state == 2 && w.get_byte(pawn, "OldMovementState") == 1);
            CHECK_NEAR(w.get_vec(pawn, "Velocity").z, descent_arc.speed, .002f);
            CHECK_NEAR(pos.z, descent_arc.position, .002f);
            if (drop == LedgeDrop::TooLate && align >= 0 && state == 2) {
                CHECK(w.get_byte(pawn, "OldMovementState") == 14);
                CHECK(before.z < 5801.f - 92.8f - 2.f); // below the alignment tolerance
                // The failed approach still consumes just the remaining XY
                // distance, even when less than one unit remains at 60 Hz.
                // 0x011f3c40 makes her cylinder wider for a wall that is not along an axis, in 32-bit steps (0x011f3f05).
                // At 30 Hz the normal of this wall is one step short of 1, and she stops 0.0086 before the 30 units.
                const auto wall = w.get_vec(pawn, "MoveNormal");
                const float m = std::max(std::fabs(wall.x), std::fabs(wall.y)), square = m * m;
                const double wider = 30. * std::sqrt(1. - std::min(square, 1.f)) * m * .8284270167350769;
                const float target = float(w.get_vec(pawn, "MoveLedgeLocation").x - 30. - wider);
                CHECK_NEAR(pos.x, target, .02f);
                CHECK_NEAR(w.get_vec(pawn, "Velocity").x, (target - before.x) / pad.dt, .05f);
                missed = true;
                break;
            }
        }
        if (state == 14 && align < 0) align = i;
        if (state == 3 && hang < 0) {
            hang = i;
            // 011F4E39 reads a 160-unit ray. Both scaffold meshes use
            // BodySetup (00BE3DDA, 00DBAF79), so 00DBB00E returns 5801.
            // TdGame export 13935@207 subtracts GrabDesiredLedgeOffset.Z.
            CHECK_NEAR(w.get_vec(pawn, "MoveLedgeLocation").z, 5801.f, .1f);
            CHECK_NEAR(pos.z, 5801.f - 92.8f, .1f);
            CHECK_NEAR(w.get_vec(pawn, "Velocity").z, 0.f, .01f);
        }
        if (state == 10 && climb < 0) climb = i;
        if (climb >= 0 && state == 1 && w.get_byte(pawn, "Physics") == PHYS_Walking) {
            landed = i;
            break;
        }
        if (pos.z < 5650.f) break;
    }
    CHECK(fall == 0);
    const auto end = w.get_vec(pawn, "Location");
    if (drop == LedgeDrop::Catch) {
        CHECK(align > fall && hang > align && climb > hang && landed > climb);
        CHECK(end.x > -378.f && end.z >= 5889.f);
        // The script switches back to walking at the end of the pull-up.
        // Give the walking sweep the next tick to acquire floor support.
        pad.buttons = 0;
        pad.ly = 0;
        for (int i = 0; i < hz / 3; ++i) CHECK(session.tick_pad(pad));
        CHECK(w.get_vec(pawn, "Location").x > end.x + 25.f);
        CHECK(w.get_byte(pawn, "MovementState") == 1 && pawn_movement_info(pawn).on_floor);
    } else if (drop == LedgeDrop::LowerTrim) {
        CHECK(end.z < 5300.f && w.get_vec(pawn, "Velocity").z < 0.f);
    } else if (drop == LedgeDrop::TooLate) {
        CHECK(align > fall && missed && hang < 0 && climb < 0 && landed < 0);
    } else {
        CHECK(align < 0 && hang < 0 && climb < 0 && landed < 0);
        CHECK(end.z < 5650.f && w.get_vec(pawn, "Velocity").z < 0);
    }
    CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
}

TEST(me_parkour_sp00_falling_ledge) {
    const char* data = std::getenv("ME_SP00_DATA");
    const char* alc = std::getenv("ME_SP00_ALC");
    if (!data || !alc) return;
    for (int hz : {30, 60})
        for (auto drop : {LedgeDrop::Catch, LedgeDrop::DenyHands, LedgeDrop::TooLate,
                          LedgeDrop::TooFar, LedgeDrop::LowerTrim})
            check_sp00_falling_ledge(data, alc, hz, drop);
    check_sp00_falling_ledge(data, alc, 30, LedgeDrop::DenyHandsOverlap);
}

// PC 41238 at 60 Hz: a fall along the lip at (-410, -7893). From 5710 and higher she holds the roof at
// 5800. Lower, the ray for the top starts in BlockingVolume_18, Z 5760 to 5800, and she falls past.
TEST(me_parkour_sp00_volume_underside) {
    const char* data = std::getenv("ME_SP00_DATA");
    const char* alc = std::getenv("ME_SP00_ALC");
    if (!data || !alc) { amrtest::skip("needs ME_SP00_DATA and ME_SP00_ALC"); return; }
    MeRuntime runtime;
    if (!runtime.boot(data, "INT", [](const auto&) {}, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("SP00 ledge boot failed");
    MeWorld session(runtime);
    std::string why;
    if (!session.prepare(alc, why)) throw std::runtime_error(why);
    const auto game = session.start();
    me_keep_tutorial_input(session.world);
    auto* pawn = game.pawn;
    if (!game.error.empty() || !pawn) throw std::runtime_error("SP00 ledge start failed");
    auto& w = session.world;
    const auto place = [&](Vec3 at) {
        w.set_vec(pawn, "Location", at);
        w.set_vec(pawn, "Velocity", {});
        w.set_float(pawn, "EnterFallingHeight", at.z);
        for (auto* actor : {pawn, game.player_controller}) w.set_rot(actor, "Rotation", {});
        w.set_rot(pawn, "DesiredRotation", {});
    };
    PadSample pad{};
    pad.dt = 1.f / 60;
    for (int i = 0; i < 60; ++i) CHECK(session.tick_pad(pad));
    // The falls first: they do not end in a move to get out of.
    for (float z : {5700.f, 5690.f, 5685.f, 5680.f, 5675.f, 5670.f, 5750.f}) {
        place({-480.f, -7893.f, 5915.f});
        for (int i = 0; i < 40; ++i) CHECK(session.tick_pad(pad));
        place({-410.f, -7893.f, z});
        for (int i = 0; i < 40 && w.get_byte(pawn, "MovementState") != 3; ++i) CHECK(session.tick_pad(pad));
        const auto at = w.get_vec(pawn, "Location");
        CHECK_EQ(int(w.get_byte(pawn, "MovementState")), z > 5705 ? 3 : 2);
        if (z > 5705) CHECK_NEAR(at.z, 5708.2f, .1f);
        else CHECK(at.z < 5500.f);
    }
}

enum class GapPress { EarlyGrab, LastStep, NextStep, LowerTrim, ShortProbe };

static void check_sp00_gap_press(const char* data, const char* alc, int hz, GapPress press) {
    MeRuntime runtime;
    if (!runtime.boot(data, "INT", [](const auto&) {}, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("SP00 gap boot failed");
    MeWorld session(runtime);
    std::string why;
    if (!session.prepare(alc, why)) throw std::runtime_error(why);
    const auto game = session.start();
    me_keep_tutorial_input(session.world);
    auto* pawn = game.pawn;
    if (!game.error.empty() || !pawn || !game.player_input) throw std::runtime_error("SP00 gap start failed");
    auto& w = session.world;
    PadSample pad{};
    pad.dt = 1.f / hz;
    auto step = [&] { CHECK(session.tick_pad(pad)); };
    auto position = [&] { return w.get_vec(pawn, "Location"); };
    auto state = [&] { return w.get_byte(pawn, "MovementState"); };
    for (int i = 0; i < hz; ++i) step();
    const bool early = press == GapPress::EarlyGrab;
    const bool lower = press == GapPress::LowerTrim || press == GapPress::ShortProbe;
    const float y = lower ? -7938.f : early ? -7893.f : -7886.f;
    w.set_vec(pawn, "Location", {-2120.f, y, 5915.f});
    w.set_rot(pawn, "Rotation", {});
    w.set_rot(pawn, "DesiredRotation", {});
    w.set_rot(game.player_controller, "Rotation", {});
    CHECK(place_pawn_on_floor(w, pawn));
    for (int i = 0; i < 4; ++i) step();
    if (lower) {
        // Separate positive control. A two-unit probe samples X=-350 on
        // the actual top of Actor_328 (5409 + 1). Keep the stock run too.
        if (press == GapPress::ShortProbe) w.set_float(pawn, "LedgeFindDepth", 2.f);
        // Below the sprint gate the same L press cannot reach the roof.
        // The next stride enters Vertigo (012BE52E, TdGame #5877).
        // Jump on the last running sample before the zero-delta return.
        pad.ly = 40;
        const float edge = hz == 30 ? -928.f : -924.f;
        for (int i = 0; i < 6 * hz && position().x + w.get_vec(pawn, "Velocity").x * pad.dt < edge; ++i)
            step();
        const float x = position().x;
        const float approach = w.get_vec(pawn, "Velocity").x;
        CHECK_NEAR(x, hz == 30 ? -931.743f : -927.980f, .01f);
        CHECK_NEAR(approach, hz == 30 ? 250.410f : 251.140f, .01f);
        pad.buttons = MeL1;
        step();
        CHECK(state() == 11);
        const float launch = approach + 100.f;
        const float air = 2.f * 153.6f * pad.dt;
        CHECK_NEAR(position().x, x + (launch + .5f * air) * pad.dt, .02f);
        CHECK_NEAR(w.get_vec(pawn, "Velocity").x, launch + air, .05f);
        bool crossed_trim = false;
        for (int i = 1; i < 4 * hz && state() != 3; ++i) {
            pad.buttons = i < 58 * hz / 60 ? MeL1 : 0u;
            const float before_z = position().z;
            step();
            if (press == GapPress::LowerTrim) {
                if (before_z >= 5300.f && before_z <= 5413.f) {
                    check_sp00_trim_miss(w, pawn, before_z);
                    crossed_trim = true;
                }
                if (state() == 72) break;
            }
            // Nor is the underside of the volume in front of that roof.
            CHECK(state() != 14 || w.get_vec(pawn, "MoveLedgeLocation").z < 5700.f);
        }
        if (press == GapPress::LowerTrim) {
            CHECK(crossed_trim && state() == 72);
            CHECK(position().z < 5000.f && w.get_vec(pawn, "Velocity").z < 0.f);
            CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
            return;
        }
        CHECK(state() == 3);
        CHECK_NEAR(w.get_vec(pawn, "MoveLedgeLocation").z, 5410.f, .1f);
        CHECK_NEAR(position().z, 5410.f - 92.8f, .1f);
        pad.ly = 128;
        pad.buttons = 0;
        for (int i = 0; i < hz / 2; ++i) step();
        CHECK(state() == 3);
        const float held_z = position().z;
        // DropDown runs after the hand release. Let its script timer fire.
        for (int i = 0; i < hz / 2; ++i) {
            pad.buttons = i < hz / 6 ? MeL2 : 0u;
            step();
        }
        CHECK(state() == 2 && position().z < held_z && w.get_vec(pawn, "Velocity").z < 0);
        CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
        return;
    }
    pad.ly = 0;
    // Run the same approach and move only the L edge by one pad tick.
    // Full-radius support ends on different sides of the last stride.
    const float last = hz == 30 ? -883.946f : -880.317f;
    const float target = early ? (hz == 30 ? -997.919f : -994.707f) : last;
    for (int i = 0; i < 4 * hz && position().x < target - 1.f; ++i) step();
    CHECK_NEAR(position().x, target, 1.f);
    CHECK(state() == 1 && pawn_movement_info(pawn).on_floor);
    if (press == GapPress::NextStep) {
        step();
        CHECK(state() == 2 && !pawn_movement_info(pawn).on_floor);
        CHECK_NEAR(position().x, hz == 30 ? -864.827f : -870.724f, 1.f);
    }
    const auto origin = position();
    const float speed = w.get_vec(pawn, "Velocity").x;
    pad.buttons = MeL1;
    step();
    pad.buttons = 0;
    const auto takeoff = position();
    if (press == GapPress::NextStep) {
        CHECK(state() == 2 && !pawn_movement_info(pawn).on_floor);
        CHECK(w.get_vec(pawn, "Velocity").z <= 0);
        for (int i = 0; i < hz / 3; ++i) {
            step();
            CHECK(state() != 11);
        }
        CHECK(position().z < takeoff.z - 70.f);
    } else {
        CHECK(state() == 11);
        CHECK_NEAR(takeoff.x, origin.x + (speed + 100.f + 153.6f * pad.dt) * pad.dt, .02f);
        CHECK_NEAR(takeoff.z, origin.z + (630.f - 800.f * pad.dt) * pad.dt, .02f);
        FlightAxis jump{origin.z, 630.f};
        jump.advance(-800.f, pad.dt);
        CHECK_NEAR(w.get_vec(pawn, "Velocity").z, jump.speed, .002f);
        int hang = -1;
        bool pulled = false;
        for (int i = 0; i < 5 * hz && state() != 1; ++i) {
            if (state() == 3 && hang < 0) {
                hang = i;
                CHECK_NEAR(w.get_vec(pawn, "MoveLedgeLocation").z, 5801.f, .1f);
            }
            pad.buttons = hang >= 0 && i - hang == hz / 2 ? MeL1 : 0u;
            step();
            pulled |= state() == 10;
        }
        CHECK((hang >= 0) == early && pulled == early);
        const auto landed = position();
        CHECK(state() == 1 && landed.x > -378.f && landed.z >= 5889.f);
        for (int i = 0; i < hz / 2; ++i) step();
        CHECK(state() == 1 && pawn_movement_info(pawn).on_floor && position().x > landed.x + 80.f);
    }
    CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
}

TEST(me_parkour_sp00_gap_press) {
    const char* data = std::getenv("ME_SP00_DATA");
    const char* alc = std::getenv("ME_SP00_ALC");
    if (!data || !alc) return;
    for (int hz : {30, 60})
        for (auto press : {GapPress::EarlyGrab, GapPress::LastStep, GapPress::NextStep,
                           GapPress::LowerTrim, GapPress::ShortProbe})
            check_sp00_gap_press(data, alc, hz, press);
}

static void check_sp00_roof_run(const char* data, const char* alc, int hz, float edge) {
    MeRuntime runtime;
    if (!runtime.boot(data, "INT", [](const auto& s) { std::puts(s.c_str()); }, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("SP00 roof boot failed");
    MeWorld session(runtime);
    std::string why;
    if (!session.prepare(alc, why)) throw std::runtime_error(why);
    const auto game = session.start();
    me_keep_tutorial_input(session.world);
    auto* pawn = game.pawn;
    CHECK(game.error.empty() && pawn && game.player_input);
    if (!game.error.empty() || !pawn || !game.player_input) return;
    auto& w = session.world;
    PadSample pad{};
    pad.dt = 1.f / hz;
    for (int i = 0; i < hz; ++i) CHECK(session.tick_pad(pad));
    // Approach the sloping takeoff along the line of the owner's Vita run.
    Vec3 pos{-4813.65f, -7925.8f, 5850.f};
    w.set_vec(pawn, "Location", pos);
    pad.ly = 0;
    // The press starts flight at the current position.
    const float press = edge;
    for (int i = 0; i < 7 * hz && pos.x < press; ++i) {
        CHECK(session.tick_pad(pad));
        const auto next = w.get_vec(pawn, "Location");
        if (pos.x > -1800) {
            CHECK(next.x - pos.x > 540.f / hz);
            CHECK(std::fabs(next.z - pos.z) <= 35.1f);
        }
        pos = next;
    }
    CHECK(pos.x >= press && pos.x < press + 25);
    const auto takeoff = pos;
    const float launch_speed = w.get_vec(pawn, "Velocity").x + 100.f;
    CHECK(launch_speed > w.get_float(pawn, "GroundSpeed"));
    CHECK(takeoff.x >= edge - 5 && takeoff.x < edge + 25);
    bool landed = false;
    for (int i = 0; i < 2 * hz; ++i) {
        pad.buttons = i == 0 ? MeL1 : 0;
        CHECK(session.tick_pad(pad));
        if (!i) CHECK(w.get_byte(pawn, "MovementState") == 11);
        const auto next = w.get_vec(pawn, "Location");
        CHECK(std::fabs(next.z - pos.z) < 40);
        // Above GroundSpeed with the player pawn's 0.025 control the
        // first acceleration sample is limited to one unit per s².
        if (i == 0) CHECK_NEAR(w.get_vec(pawn, "Velocity").x, launch_speed + 2.f * pad.dt, .01f);
        if (i + 1 == 3 * hz / 10) CHECK(next.x - takeoff.x > 200);
        pos = next;
        if (w.get_byte(pawn, "Physics") == PHYS_Walking) {
            landed = true;
            break;
        }
    }
    CHECK(landed && pos.x > -400 && pos.x - takeoff.x > 570 && pos.z >= 5880);
    CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
    if (hz != 30 || edge != -1040) return;
    // Keep the pawn between the two duct supports (the tutorial's vent).
    auto* vent = w.linker().find("Tutorial_p.TheWorld.PersistentLevel.TdTutorialStart_3");
    CHECK(vent && w.is_live(vent));
    if (!vent || !w.is_live(vent)) return;
    pos = w.get_vec(vent, "Location");
    // 00C123E2..FE uses the full TdGame #6555/#21045 radius in both
    // axes (00B9384F..64). At Y=-7758 the old R/sqrt(2) box missed
    // the support at -7733.281. Preserve its near-side clearance.
    const float old_line = pos.y - 14.f;
    pos.y = old_line - (30.f - 30.f * .70710678f);
    LineTraceQuery query;
    query.td_move_extent = true;
    CHECK_EQ(movement_sweep_radius(30.f, &query), 30.f);
    auto duct_hit = [&](float y, SweepHit& hit) {
        return session.collision.sweep_cylinder({950.f, y, 5824.15f}, {1300.f, y, 5824.15f},
                                                30.f, 61.f, &hit, nullptr, &query);
    };
    SweepHit support{};
    CHECK(duct_hit(old_line, support));
    CHECK(support.actor && support.actor->path() == "Tutorial_p.TheWorld.PersistentLevel.StaticMeshActor_422");
    CHECK_NEAR(support.location.x, 1027.123f, .001f);  // the PC's 1026.123, before its unit of distance
    CHECK(!duct_hit(pos.y, support));
    const auto rot = w.get_rot(vent, "Rotation");
    w.set_vec(pawn, "Location", pos);
    w.set_vec(pawn, "Velocity", {});
    w.set_vec(pawn, "Acceleration", {});
    w.set_rot(pawn, "Rotation", rot);
    w.set_rot(pawn, "DesiredRotation", rot);
    w.set_rot(game.player_controller, "Rotation", rot);
    CHECK(place_pawn_on_floor(w, pawn));
    bool sliding = false;
    for (int i = -3; i < 100; ++i) {
        // Continue walking on release. The PC sprint curve reaches the
        // vent at ~570 u/s and leaves the slide just past its far edge.
        pad.ly = i >= 0 && i < 82 ? 0 : 128;
        pad.buttons = i >= 42 && i < 67 ? MeL2 : 0;
        CHECK(session.tick_pad(pad));
        sliding |= w.get_byte(pawn, "MovementState") == 16;
    }
    CHECK(sliding && w.get_vec(pawn, "Location").x > 1300);
    CHECK(w.get_byte(pawn, "MovementState") == 1 && pawn_movement_info(pawn).on_floor);
    CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
}

TEST(me_parkour_sp00_roof_run) {
    const char* data = std::getenv("ME_SP00_DATA");
    const char* alc = std::getenv("ME_SP00_ALC");
    if (!data || !alc) return;
    // A full sprint travels about 646 units in the air. Launch on the
    // ramp near its lip to clear the first gap, including the trim.
    for (int hz : {30, 60})
        for (float edge : {-1040.f, -1000.f}) check_sp00_roof_run(data, alc, hz, edge);
}

// Replay the authored tutorial approaches with the same button timings in
// seconds at both rates. The move manager must enter and leave each move.
static void check_sp00_traversal(const char* data, const char* alc, int hz, int target) {
    MeRuntime runtime;
    if (!runtime.boot(data, "INT", [](const auto&) {}, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("SP00 traversal boot failed");
    MeWorld session(runtime);
    std::string why;
    if (!session.prepare(alc, why)) throw std::runtime_error(why);
    const auto game = session.start();
    me_keep_tutorial_input(session.world);
    auto& w = session.world;
    auto* pawn = game.pawn;
    CHECK(game.error.empty() && pawn && game.player_input);
    if (!game.error.empty() || !pawn || !game.player_input) return;
    PadSample pad{};
    pad.dt = 1.f / hz;
    for (int i = 0; i < hz; ++i) CHECK(session.tick_pad(pad));
    const bool zip = target == 28, wall = target == 5;
    const std::string level = "Tutorial_p.TheWorld.PersistentLevel.";
    auto* start = w.linker().find(level + (zip ? "TdZiplineVolume_0" :
                                          wall ? "TdTutorialStart_11" : "TdTutorialStart_8"));
    if (!start || !w.is_live(start)) throw std::runtime_error("missing SP00 approach");
    auto pos = w.get_vec(start, "Location");
    auto rot = w.get_rot(start, "Rotation");
    if (zip) {
        const auto spline = apt::property(start, "SplineLocations");
        const auto points = spline.array();
        if (points.num < 7) throw std::runtime_error("short SP00 zipline");
        const auto* path = static_cast<const Vec3*>(points.data);
        // Fixed PC control at vertex 5. The pre-physics chord and the
        // subsequent flying step have distinct velocity vectors.
        auto step = me_zipline_step(path, points.num, 5, path[5], {600,200,-80}, 1.f/30, -800, 300, 400);
        CHECK(step.on_cable);
        CHECK_NEAR(step.velocity.x, 592.19147f, .05);
        CHECK_NEAR(step.velocity.y, 215.59676f, .05);
        CHECK_NEAR(step.velocity.z, -98.86299f, .05);
        // Both speeds in the air, high above the cable where nothing is in the way.
        const auto flown = [&](Vec3 velocity, Vec3 acceleration, float dt) {
            const auto at = w.get_vec(pawn, "Location");
            const auto physics = w.get_byte(pawn, "Physics");
            const float limit = w.get_float(pawn, "AirSpeed");
            w.set_vec(pawn, "Location", {path[5].x, path[5].y, path[5].z + 3000});
            w.set_byte(pawn, "Physics", 4);
            w.set_float(pawn, "AirSpeed", 2400);
            w.set_vec(pawn, "Velocity", velocity);
            w.set_vec(pawn, "Acceleration", acceleration);
            me_fly(w, pawn, dt);
            const auto v = w.get_vec(pawn, "Velocity");
            w.set_vec(pawn, "Location", at);
            w.set_byte(pawn, "Physics", physics);
            w.set_float(pawn, "AirSpeed", limit);
            w.set_vec(pawn, "Velocity", {});
            w.set_vec(pawn, "Acceleration", {});
            return v;
        };
        const auto flight = flown(step.velocity, step.acceleration, 1.f/30);
        CHECK_NEAR(flight.x, 601.31830f, .05);
        CHECK_NEAR(flight.y, 218.92088f, .05);
        CHECK_NEAR(flight.z, -100.38573f, .05);
        // The first flight out of IntoZipLine has the speed that the mount gave.
        CHECK_NEAR(flown({-600, -50, -120}, {}, 1.f/30).x, -596.70154f, .05f);
        CHECK_NEAR(flown({-600, -50, -120}, {}, 1.f/60).x, -598.35034f, .05f);
        pos = w.get_vec(start, "Start");
        const auto end = w.get_vec(start, "End");
        rot.yaw = ue_round(std::atan2(end.y - pos.y, end.x - pos.x) * (32768.f / 3.14159265f));
        pos.x += 125 * UeMath::get().cos_u(rot.yaw);
        pos.y += 125 * UeMath::get().sin_u(rot.yaw);
        auto floor = session.collision.trace({pos.x, pos.y, pos.z - 20}, {pos.x, pos.y, pos.z - 700});
        CHECK(floor.hit);
        pos.z = floor.location.z + actor_shape(w, pawn).half_extent.z + 4;
    }
    w.set_vec(pawn, "Location", pos);
    w.set_rot(pawn, "Rotation", rot);
    w.set_rot(pawn, "DesiredRotation", rot);
    w.set_rot(game.player_controller, "Rotation", rot);
    CHECK(place_pawn_on_floor(w, pawn));
    // At 1.6 s the vault approach reaches x = -2366. The earlier 1.4 s
    // takeoff reaches the rail only while descending, below vault height.
    // WallRun.CanDoMove (#15418) becomes eligible on sample 104
    // at 30 Hz. Launch one stride earlier to enter move 5 airborne.
    const int press = zip ? 12 : wall ? (hz == 30 ? 102 : 103) : 96;
    const int release = press + (zip ? 14 : wall ? 32 : 15);
    int frames = 0;
    bool released = false, tent = false;
    for (int i = -4; i < (zip ? 460 : 300); i += 60 / hz) {
        pad.ly = i >= 0 && i < release ? 0 : wall && i >= 178 && i < 194 ? 255 : 128;
        // The soft landing is reachable about 3.0-3.7 s into the ride.
        // Count from attachment to the cable, independently of the run-up.
        const bool drop = zip && !released && frames >= 33 * hz / 10;
        const float drop_z = w.get_vec(pawn, "Location").z;
        pad.buttons = i >= press && i < release ? MeL1 : drop ? MeL2 : 0;
        CHECK(session.tick_pad(pad));
        const auto state = w.get_byte(pawn, "MovementState");
        if (state == target) ++frames;
        if (zip && state == 28 && frames == hz) {
            auto* ride = apt::property(pawn, "Moves").element(28).object();
            const auto aim = w.get_vec(ride, "CurrentLookAtPoint");
            const auto p = w.get_vec(pawn, "Location");
            CHECK(aim.x > p.x + 450 && aim.y > p.y + 150);
            CHECK(aim.z < p.z && aim.z > p.z - 120);
        }
        if (drop) {
            released = true;
            CHECK_EQ(state, 2);
            CHECK_NEAR(w.get_float(pawn, "EnterFallingHeight"), drop_z - 80.f, .1f);
        }
        if (released && state == 20) {
            const auto p = w.get_vec(pawn, "Location");
            tent |= p.x > -5005.f && p.x < -3995.f && p.y > -4100.f && p.y < -3360.f &&
                    std::fabs(p.z - 4342.f) < 4.f;
        }
    }
    const auto end = w.get_vec(pawn, "Location");
    CHECK(frames >= (zip ? hz : hz / 6));
    if (zip) CHECK(released && tent);
    CHECK(zip ? end.x - pos.x > 2000 && pos.z - end.z > 1500 : pos.x - end.x > 1000);
    CHECK(w.get_byte(pawn, "MovementState") == 1 && pawn_movement_info(pawn).on_floor);
    CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
}

TEST(me_parkour_sp00_traversal) {
    const char* data = std::getenv("ME_SP00_DATA");
    const char* alc = std::getenv("ME_SP00_ALC");
    if (!data || !alc) return;
    for (int hz : {30, 60})
        for (int target : {9, 5, 28}) check_sp00_traversal(data, alc, hz, target);
}

// The run along a wall asks for the hint in the first 30 units after a jump: with a side TdMove_WallRun looks for a wall beside
// her, else ahead of her. She has just jumped, the long wall of the training on her left, and moves where the stick points. The
// script is asked for each place of the stick on its edge, 0 to 45 degrees to the wall: with the hint of the port, with the one
// of the PC, which forward_hint.flag gives, and with the word keep_ours in that file. docs/engine/rule-forward-hint-of-the-stick.md.
TEST(me_parkour_sp00_forward_hint_and_a_wall_beside_her) {
    const char* data = std::getenv("ME_SP00_DATA");
    const char* alc = std::getenv("ME_SP00_ALC");
    if (!data || !alc) return amrtest::skip("needs ME_SP00_DATA and ME_SP00_ALC");
    struct Switches {
        ~Switches() { me_forward_hint = me_forward_hint_keep_ours = false; }
    } off_again;
    enum { Ours, Pc, Keep };
    struct Answer { int facing, off, hint; bool runs; };
    std::vector<Answer> answers[3];
    for (const int rule : {Ours, Pc, Keep}) {
        me_forward_hint = me_forward_hint_keep_ours = rule == Keep;
        MeRuntime runtime;
        if (!runtime.boot(data, "INT", [](const auto&) {}, MeRuntime::Use::PrepareWorld)) throw std::runtime_error("SP00 boot failed");
        MeWorld session(runtime);
        std::string why;
        if (!session.prepare(alc, why)) throw std::runtime_error(why);
        const auto game = session.start();
        me_keep_tutorial_input(session.world);
        auto& w = session.world;
        auto* pawn = game.pawn;
        CHECK(pawn != nullptr);
        if (!pawn) return;
        for (int i = 0; i < 30; ++i) CHECK(session.tick_pad(PadSample{}));
        auto* player = w.local_player();
        auto* run = apt::property(pawn, "Moves").element(5).object();
        constexpr float degree = 3.14159265f / 180;
        const auto push = [&](int off) {
            const int lx = 128 - int(std::lround(128 * std::sin(off * degree))), ly = 128 - int(std::lround(128 * std::cos(off * degree)));
            w.set_bool(game.player_controller, "bLeftThumbStickPassedDeadZone", true);  // the stick was let go before
            player->begin_frame();
            for (const auto& [key, place, inverted] : {std::tuple{"aBaseY", ly, true}, std::tuple{"aStrafe", lx, false}}) {
                const auto axis = pad_binding_axis(uint8_t(place), inverted, .3f);
                if (rule == Pc) player->set_axis(key, float(PadBindingAxis{axis.raw, .3f, 1.f}));  // cut on its own, as the bindings do
                else player->set_axis(key, axis);
            }
            w.event_parms(player->player_input(), "PreProcessInput", [](Function* fn, uint8_t* args) {
                const float dt = 1.f / 30;
                std::memcpy(args + fn->find_prop(names().make("DeltaTime"))->offset, &dt, sizeof dt);
            });
            return int(w.get_byte(pawn, "MoveActionHint"));
        };
        // facing: her angle to the wall. off: the one of the stick, and of her way, to where she faces.
        const auto runs_on_wall = [&](float gap, int facing, int off) {
            const float way = (185 - facing - off) * degree, x = -600;
            const Vec3 at{x, -6110.23f + (x + 477.66f) * .0873f - gap, 4469.618f - 60};
            for (auto* actor : {pawn, game.player_controller}) w.set_rot(actor, "Rotation", {0, (185 - facing) * 65536 / 360, 0});
            w.set_byte(pawn, "Physics", 2);
            w.set_vec(pawn, "Location", at);
            w.set_vec(pawn, "Velocity", {600 * std::cos(way), 600 * std::sin(way), 300});
            w.set_vec(pawn, "LastJumpLocation", {at.x, at.y, at.z - 20});
            uint32_t can = 0;
            w.event_parms(run, "CanDoMove", [](Function*, uint8_t*) {}, [&](Function* fn, const uint8_t* parms) {
                std::memcpy(&can, parms + fn->find_prop(names().make("ReturnValue"))->offset, sizeof can);
            });
            return can != 0;
        };
        for (int facing = 0; facing <= 60; facing += 10)
            for (int off = 0; off <= 45; ++off) {
                const int hint = push(off);
                for (float gap = 0; gap <= 50; gap += 10) answers[rule].push_back({facing, off, hint, runs_on_wall(gap, facing, off)});
            }
    }
    int runs[3]{}, lost = 0, won = 0, other = 0, kept = 0, forward = 0;
    std::map<int, std::array<int, 3>> rows;
    for (size_t i = 0; i < answers[Ours].size(); ++i) {
        const auto &ours = answers[Ours][i], &pc = answers[Pc][i], &keep = answers[Keep][i];
        for (const int rule : {Ours, Pc, Keep}) runs[rule] += answers[rule][i].runs, rows[ours.facing][rule] += answers[rule][i].runs;
        lost += ours.runs && !pc.runs;
        won += pc.runs && !ours.runs;
        other += ours.runs != pc.runs && !(ours.hint == 1 && pc.hint == 3);
        kept += keep.runs == ours.runs;
        forward += keep.hint == pc.hint;
    }
    for (const auto& [facing, n] : rows)
        std::printf("    facing %2d degrees to the wall: runs on it %3d times with our hint, %3d with the one of the PC, %3d with keep_ours\n", facing, n[Ours], n[Pc], n[Keep]);
    std::printf("    %zu asked: ours %d, the PC %d, keep_ours %d. The PC loses %d and wins %d\n", answers[Ours].size(), runs[Ours], runs[Pc], runs[Keep], lost, won);
    CHECK(lost > 0);
    CHECK_EQ(other, 0);
    CHECK_EQ(won, 0);
    CHECK_EQ(kept, int(answers[Ours].size()));
    CHECK_EQ(forward, int(answers[Ours].size()));  // and her other moves still get "forward"
}

static void check_sp00_curb(const char* data, const char* alc, int hz) {
    MeRuntime runtime;
    if (!runtime.boot(data, "INT", [](const auto&) {}, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("SP00 curb boot failed");
    MeWorld session(runtime);
    std::string why;
    if (!session.prepare(alc, why)) throw std::runtime_error(why);
    const auto game = session.start();
    me_keep_tutorial_input(session.world);
    auto& w = session.world;
    auto* pawn = game.pawn;
    CHECK(game.error.empty() && pawn && game.player_input);
    if (!game.error.empty() || !pawn || !game.player_input) return;
    PadSample pad{};
    pad.dt = 1.f / hz;
    for (int i = 0; i < hz; ++i) CHECK(session.tick_pad(pad));
    for (Vec3 start : {Vec3{-3323, -7915, 5915}, Vec3{-3097, -7949.5f, 5930}, Vec3{-3028, -7938.5f, 5926}}) {
        // Walk, crouch from rest, then build speed before holding slide.
        for (int target : {1, 15, 16}) {
            w.set_vec(pawn, "Location", {start.x - (target == 16 ? 200.f : 0.f), start.y, start.z});
            w.set_vec(pawn, "Velocity", {});
            w.set_vec(pawn, "Acceleration", {});
            w.set_rot(pawn, "Rotation", {});
            w.set_rot(pawn, "DesiredRotation", {});
            w.set_rot(game.player_controller, "Rotation", {});
            CHECK(place_pawn_on_floor(w, pawn));
            bool observed = false;
            for (int i = -3; i < hz * 4 / 3; ++i) {
                pad.ly = i >= 0 && i < hz * 7 / 6 ? 0 : 128;
                pad.buttons = ((target == 15 && i < hz) || (target == 16 && i >= hz / 2 && i < hz)) ? MeL2 : 0;
                CHECK(session.tick_pad(pad));
                if (i >= 0) observed |= w.get_byte(pawn, "MovementState") == target;
            }
            CHECK(observed);
            CHECK(w.get_vec(pawn, "Location").x > start.x + 75);
            CHECK(w.get_byte(pawn, "MovementState") == 1 && pawn_movement_info(pawn).on_floor);
        }
    }
    CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
}

TEST(me_parkour_sp00_curb) {
    const char* data = std::getenv("ME_SP00_DATA");
    const char* alc = std::getenv("ME_SP00_ALC");
    if (!data || !alc) return;
    for (int hz : {30, 60}) check_sp00_curb(data, alc, hz);
}

TEST(me_parkour_projects_in_3d_and_returns_segment_units) {
    const Vec3 samples[]{{0,0,0}, {0,0,8}, {6,0,8}, {12,0,8}};
    Vec3 p{2,0,3};
    CHECK(me_closest_spline_point(samples, 4, p, p) == .375f);
    CHECK(p.x == 0 && p.z == 3);
    CHECK(me_closest_spline_point(samples, 4, {3,1,8}, p) == 1.5f);
    CHECK(p.x == 3 && p.y == 0 && p.z == 8);
    // GOG 0x012a9740: past an end the parameter stops there, the point does not.
    CHECK(me_closest_spline_point(samples, 4, {18,0,8}, p) == 3);
    CHECK(p.x == 18 && p.z == 8);
    // From a hint the search only goes on while the samples come nearer: a curve that returns above itself keeps its side.
    const Vec3 hairpin[]{{0,0,0}, {10,0,0}, {20,0,0}, {30,0,0}, {20,0,4}, {10,0,4}, {0,0,4}};
    CHECK(me_closest_spline_point(hairpin, 7, {12,0,3}, p) == 4.8f);
    CHECK(me_closest_spline_point(hairpin, 7, {12,0,3}, p, 1) == 1.2f);
    CHECK(p.x == 12 && p.z == 0);
    CHECK(me_closest_spline_point(nullptr, 0, {}, p) < 0);
}

TEST(me_parkour_zipline_chords_and_release) {
    // At 30 Hz a 600 uu/s rider skips both short segments. The
    // perpendicular correction consumes twelve units of the radius.
    const Vec3 line[]{{0,0,0}, {3,0,0}, {9,0,0}, {100,0,0}};
    const auto step = me_zipline_step(line, 4, 0, {0,12,0}, {600,0,0}, 1.f/30, -800, 300, 400);
    CHECK(step.on_cable);
    CHECK_NEAR(step.velocity.x, 480.f, .01f);
    CHECK_NEAR(step.velocity.y, -360.f, .01f);
    CHECK_NEAR(step.acceleration.x, 320.f, .01f);
    CHECK(!me_zipline_step(line, 4, 2.99f, {99,0,0}, {}, 1.f/30, -800, 300, 400).on_cable);
    CHECK(!me_zipline_step(nullptr, 0, 0, {}, {}, 1.f/30, -800, 300, 400).on_cable);
}

static void precise_springboard(int hz) {
    const char* data = std::getenv("ME_SP00_DATA");
    const char* alc = std::getenv("ME_SP00_ALC");
    if (!data || !alc) return;
    MeRuntime runtime;
    if (!runtime.boot(data, "INT", [](const auto&) {}, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("SP00 springboard boot failed");
    MeWorld session(runtime);
    std::string why;
    if (!session.prepare(alc, why)) throw std::runtime_error(why);
    const auto game = session.start();
    auto& w = session.world;
    Object* pawn = game.pawn;
    if (!game.error.empty() || !pawn) throw std::runtime_error("SP00 start failed");
    auto* move = apt::property(pawn, "Moves").element(7).object();
    if (!apt::is_a(move, "TdMove_SpringBoard")) throw std::runtime_error("missing springboard");
    // Prologue approaches sampled before the springboard movement. Run the
    // real move script with the same two foot plants and approach speed.
    const bool fast = hz == 60;
    const Vec3 entry = fast ? Vec3{6547.82764f, -2914.45581f, 5877.6001f}
                            : Vec3{6546.85840f, -2975.30127f, 5877.6001f};
    const Vec3 approach = fast ? Vec3{6485.99707f, -2914.02905f, 5877.6001f}
                               : Vec3{6480.67139f, -2954.89063f, 5877.6001f};
    const Vec3 mid{6366.f, fast ? -2913.20068f : -2919.52832f, 5916.f};
    const Vec3 end{6254.f, fast ? -2912.42749f : -2884.98999f, 6023.f};
    w.set_byte(pawn, "MovementState", 7);
    w.set_byte(pawn, "Physics", 4);
    w.set_bool(pawn, "bCollideWorld", false);
    w.set_vec(pawn, "Location", entry);
    w.set_vec(pawn, "Velocity", {});
    w.set_vec(move, "IntermediateFootPlantLedgeLocation", mid);
    w.set_vec(move, "SpringBoardFootPlantLedgeLocation", end);
    w.set_byte(move, "PreciseLocationInterpMode", 1);
    w.set_bool(move, "bUsePreciseLocation", true);
    w.set_bool(move, "bReachedPreciseLocation", false);
    w.set_vec(move, "PreciseLocation", approach);
    w.set_float(move, "PreciseLocationSpeed", fast ? 675.600037f : 519.600037f);

    // A callback that arms the next leg still carries the old velocity.
    // On the last callback the script changes physics and launches instead.
    const int first = fast ? 6 : 4, second = fast ? 19 : 11, last = fast ? 36 : 20;
    for (int i = 0; i <= last; ++i) {
        const auto before = w.get_vec(pawn, "Location");
        me_tick_player_move(w, pawn, 1.f / hz);
        const auto pos = w.get_vec(pawn, "Location");
        const auto x = pos.x - before.x, y = pos.y - before.y, z = pos.z - before.z;
        const float distance = std::sqrt(x*x + y*y + z*z);
        const int state = apt::property(move, "SpringBoardState").as<int32_t>(PropKind::Int);
        CHECK_EQ(state, i < first ? 0 : i < second ? 1 : 2);
        CHECK_EQ(w.get_byte(pawn, "Physics"), i == last ? 2 : 4);
        CHECK(w.get_bool(move, "bUsePreciseLocation") == (i < last));
        CHECK(!w.get_bool(move, "bReachedPreciseLocation"));
        if (i == 0) CHECK_NEAR(distance, fast ? 11.23185f : 17.23340f, .002f);
        if (i == first) CHECK_NEAR(distance, fast ? 5.64517f : 17.14733f, .002f);
        if (i == second) CHECK_NEAR(distance, fast ? 9.95129f : 10.21882f, .002f);
        if (i == last) {
            CHECK_NEAR(distance, 0.f, .001f);
            CHECK_NEAR(pos.z, fast ? 6022.98926f : 6022.9541f, .002f);
            CHECK_NEAR(w.get_vec(pawn, "Velocity").z, 950.f, .01f);
        }
    }
    CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
}

TEST(me_parkour_precise_springboard) {
    for (int hz : {30, 60}) precise_springboard(hz);
}

TEST(me_parkour_vault_respects_script_speed_and_lands_on_target) {
    const auto first = me_vault_velocity({-60, 0, 80}, 250, 0, -800, .1f, false);
    CHECK(first.x == -150 && first.y == 0 && first.z == 200);
    const auto last = me_vault_velocity({0, 3, 4}, 250, 0, -800, .1f, false);
    CHECK(last.x == 0 && last.y == 30 && last.z == 40);
    const auto down = me_vault_velocity({60, 80, -20}, 500, 0, -800, .1f, true);
    CHECK(down.x == 300 && down.y == 400 && down.z < 0 && down.z > -200);
    const float dt = 1.f / 30;
    CHECK_NEAR(me_vault_velocity({100,0,-10}, 300, -125, -800, dt, true).z, -106.f, .001f);
    CHECK_NEAR(me_vault_velocity({5,0,-10}, 300, -1000, -800, dt, true).z, 400.f, .001f);
    CHECK_NEAR(me_vault_velocity({0,0,60}, 300, 0, -800, dt, true).z, 640.f, .001f);
    CHECK_NEAR(me_vault_velocity({0,0,-60}, 300, -100, -800, dt, true).z, -100.f - 800*dt, .001f);
    const auto paused = me_vault_velocity({1, 0, 1}, 250, 0, -800, 0, true);
    CHECK(paused.x == 0 && paused.z == 0);
}

TEST(me_parkour_routes_edges_not_repeats_and_pauses_on_release) {
    MeParkourInput input;
    std::vector<std::string> events;
    auto send = [&](const char* action) { events.emplace_back(action); };
    input.update(MeL1, send);
    input.update(MeL1, send);
    input.update(MeL2, send);
    input.update(MeStart, send);
    CHECK(events == std::vector<std::string>({"Jump", "StopJump", "Crouch", "StopCrouch"}));
    input.update(0, send);
    CHECK(events.size() == 5 && events.back() == "PauseGame");
}

TEST(me_parkour_flush_releases_every_key_once_and_waits_for_a_new_press) {
    MeParkourInput input;
    std::vector<std::string> events;
    auto send = [&](const char* action) { events.emplace_back(action); };
    input.update(MeL1 | MeL2, send);
    events.clear();
    input.flush(send);
    CHECK(events == std::vector<std::string>({"StopJump", "StopCrouch"}));
    events.clear();
    input.flush(send);
    input.update(MeL1 | MeL2, send);
    input.update(MeL2, send);
    CHECK(events.empty());
    input.update(MeL1 | MeL2, send);
    CHECK(events == std::vector<std::string>({"Jump"}));
    events.clear();
    input.update(0, send);
    CHECK(events == std::vector<std::string>({"StopJump"}));
    events.clear();
    input.update(MeL2, send);
    CHECK(events == std::vector<std::string>({"Crouch"}));
}

TEST(me_parkour_flush_inside_a_command_leaves_no_key_behind) {
    MeParkourInput input;
    std::vector<std::string> events;
    std::function<void(const char*)> send = [&](const char* action) {
        events.emplace_back(action);
        if (events.size() == 1) input.flush(send);
    };
    input.update(MeL1 | MeL2, send);
    input.update(0, send);
    CHECK(events == std::vector<std::string>({"Jump", "StopJump", "Crouch", "StopCrouch"}));
}

TEST(me_parkour_controller_types_follow_the_bindings) {
    std::map<std::string, std::string> file{
        {"XboxTypeS_LeftShoulder", "GBA_Jump"}, {"XboxTypeS_LeftTrigger", "GBA_Crouch"},
        {"XboxTypeS_RightShoulder", "GBA_LookBehind"}, {"XboxTypeS_RightTrigger", "GBA_Fire"},
        {"XboxTypeS_LeftX", "GBA_Strafe_Gamepad"}, {"XboxTypeS_RightX", "GBA_Turn_Gamepad"}};
    auto command = [&](const char* key, std::string& out) {
        const auto at = file.find(key);
        if (at == file.end()) return false;
        out = at->second;
        return true;
    };
    // What a press and a release of each button send. Start acts on the release.
    const std::vector<std::pair<uint32_t, std::vector<std::string>>> usual{
        {MeCross, {"UsePress", "UseRelease"}}, {MeSquare, {"AttackPress", "AttackRelease"}},
        {MeCircle, {"LookAtPress", "LookAtRelease"}}, {MeTriangle, {"PressedSwitchWeapon"}},
        {MeL1, {"Jump", "StopJump"}}, {MeR1, {"LookBehind"}}, {MeL2, {"Crouch", "StopCrouch"}},
        {MeR2, {"AttemptReactionTime"}}, {MeStart, {"PauseGame"}}, {MeUp, {"ZoomWeapon"}}};
    MeParkourInput input;
    auto check = [&](bool swapped) {
        for (const auto& [button, expected] : usual) {
            const uint32_t pressed = !swapped ? button : button == MeL1 ? MeL2 : button == MeL2 ? MeL1 : button;
            std::vector<std::string> sent;
            auto send = [&](const char* action) { sent.emplace_back(action); };
            input.update(input.actions(pressed), send);
            input.update(input.actions(0), send);
            CHECK(sent == expected);
        }
    };
    check(false);
    for (int type = 0; type < 4; ++type) {  // A, B the sticks, C the shoulders, D both; each as the script writes it
        auto bindings = file;
        if (type & 1) std::swap(bindings["XboxTypeS_LeftX"], bindings["XboxTypeS_RightX"]);
        if (type & 2) {
            std::swap(bindings["XboxTypeS_LeftShoulder"], bindings["XboxTypeS_RightShoulder"]);
            std::swap(bindings["XboxTypeS_LeftTrigger"], bindings["XboxTypeS_RightTrigger"]);
        }
        std::swap(file, bindings);
        input.bind(command);
        std::swap(file, bindings);
        CHECK_EQ(input.sticks_swapped(), bool(type & 1));
        CHECK_EQ(input.shoulders_swapped(), bool(type & 2));
        check(type & 2);
        if (!(type & 2))
            for (uint32_t buttons = 0; buttons < 1024; ++buttons) CHECK_EQ(input.actions(buttons), buttons);
        CHECK_EQ(input.actions(MeL1 | MeL2 | MeUp), uint32_t(MeL1 | MeL2 | MeUp));
    }
    MeParkourInput next;
    next.take_keys(input);
    CHECK(next.sticks_swapped() && next.shoulders_swapped());
    file.clear();  // a list without the pad leaves the last choice
    input.bind(command);
    CHECK(input.sticks_swapped() && input.shoulders_swapped());
}

TEST(me_parkour_combat_edges_use_exported_commands) {
    MeParkourInput input;
    std::vector<std::string> events;
    auto send = [&](const char* action) { events.emplace_back(action); };
    input.update(MeSquare, send);
    input.update(MeTriangle, send);
    input.update(MeTriangle, send);
    input.update(0, send);
    input.update(MeTriangle, send);
    input.update(0, send);
    CHECK(events == std::vector<std::string>({"AttackPress", "AttackRelease",
                                              "PressedSwitchWeapon", "PressedSwitchWeapon"}));
}

// The first tick of the chapter starts the intro, which hangs her on a helicopter (0x00d1d770 puts her on its bone). A test of
// the roof plays without it.
static void without_intro(World& w) {
    for (auto* seq : w.kismet()->sequences())
        for (auto* op : w.kismet()->sequence_objects(seq))
            if (op && apt::is_a(op, "SeqEvent_RemoteEvent") && w.get_name(op, "EventName") == names().make("IntroCS")) w.set_bool(op, "bEnabled", false);
}

static void check_story_inputs(int hz) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    CHECK(data && stage);
    if (!data || !stage) return;
    const std::string root(stage);
    const auto levels = sp01::read_levels(root + "/zone0.levels");
    MeRuntime runtime;
    sp01::boot(runtime, data, root + "/plain", levels, "FRA");
    sp01::Session session(runtime);
    session.prepare(levels, root);
    const auto game = session.start();
    CHECK(game.error.empty() && game.pawn && game.player_controller);
    if (!game.error.empty() || !game.pawn || !game.player_controller) return;
    auto& w = session.scene.world;
    without_intro(w);
    me_keep_story_input(w);
    PadSample pad{};
    pad.dt = 1.f / hz;
    auto& k = *w.kismet();
    auto* factory = w.linker().find_class("TdGame.SeqAct_TdActorFactory");
    CHECK(factory);
    if (!factory) return;
    for (auto* seq : k.sequences())
        for (auto* node : k.sequence_objects(seq))
            if (node && node->is_a(factory)) CHECK(k.activate_input(node, 0));
    for (int i = 0; i < 2 * hz; ++i) CHECK(session.tick(pad));
    Object* bot = nullptr;
    for (const auto& pair : k.spawned())
        if (pair.pawn && pair.controller && w.is_live(pair.pawn)) {
            bot = pair.pawn;
            break;
        }
    CHECK(bot);
    if (!bot) return;
    auto* hp = w.prop_of(bot, "Health");
    CHECK(hp && hp->pk == PropKind::Int);
    if (!hp || hp->pk != PropKind::Int) return;
    auto health = [&] {
        int32_t value;
        std::memcpy(&value, bot->props + hp->offset, sizeof value);
        return value;
    };
    for (const auto button : {MeSquare, MeTriangle}) {
        // Put the armed bot in range, facing away for the rear disarm.
        // Supply the render timestamp missing from a headless run.
        const auto before = health();
        const auto p = w.get_vec(game.pawn, "Location");
        const auto yaw = w.get_rot(game.player_controller, "Rotation").yaw;
        const auto& math = UeMath::get();
        w.set_vec(bot, "Location", {p.x + 115 * math.cos_u(yaw), p.y + 115 * math.sin_u(yaw), p.z});
        if (button == MeTriangle) w.set_rot(bot, "Rotation", w.get_rot(game.pawn, "Rotation"));
        w.set_float(bot, "LastRenderTime", w.time());
        CHECK(w.event(game.player_controller, "MaintainEnemyList"));
        const int expected = button == MeSquare ? 17 : 18;
        bool seen = false, targeted = false, disarmed = false;
        for (int i = 0; i < 3 * hz; ++i) {
            pad.buttons = i * 12 < hz ? button : 0;
            CHECK(session.tick(pad));
            const auto move = w.get_byte(game.pawn, "MovementState");
            seen |= move == expected;
            targeted |= w.get_object(game.player_controller, "TargetPawn") == bot;
            disarmed |= w.get_byte(bot, "MovementState") == 36;
            if (!w.event_errors().empty() || !w.vm().missing_natives().empty()) break;
        }
        for (const auto& error : w.event_errors()) std::printf("event %s\n", error.first.c_str());
        for (const auto& name : w.vm().missing_natives()) std::printf("missing %s\n", name.c_str());
        std::printf("SP01 move=%d seen=%d health=%d->%d targeted=%d disarmed=%d weapon=%d\n",
                    expected, seen, before, health(), targeted, disarmed, !!w.get_object(game.pawn, "Weapon"));
        CHECK(seen);
        if (button == MeSquare) {
            CHECK(health() > 0 && health() < before);
        } else {
            CHECK(targeted && disarmed && w.get_object(game.pawn, "Weapon"));
        }
        CHECK(w.get_byte(game.pawn, "MovementState") == 1);
        CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
    }
    // This gate covers combat and clip retention. Surface mesh decoder
    // diagnostics separately (the v536 SCAR mesh has a different prefix).
    for (const auto& error : take_native_export_errors()) {
        std::printf("SP01 asset diagnostic: %s\n", error.c_str());
        CHECK(error.find("AnimSequence") == std::string::npos);
        CHECK(error.find("not retained") == std::string::npos);
    }
}

TEST(me_parkour_story_combat_inputs) {
    for (int hz : {30, 60}) check_story_inputs(hz);
}

static void check_story_roof_run(const char* data, const char* stage, int hz) {
    const std::string root(stage);
    const auto levels = sp01::read_levels(root + "/zone0.levels");
    MeRuntime runtime;
    sp01::boot(runtime, data, root + "/plain", levels, "FRA");
    sp01::Session session(runtime);
    session.prepare(levels, root);
    const auto game = session.start();
    CHECK(game.error.empty() && game.pawn && game.player_controller);
    if (!game.error.empty() || !game.pawn || !game.player_controller) return;
    auto& w = session.scene.world;
    without_intro(w);
    me_keep_story_input(w);
    const auto start = w.get_vec(game.pawn, "Location");
    auto pos = start;
    bool jumped = false, crouched = false, slid = false;
    int landed = -1;
    PadSample pad{};
    pad.dt = 1.f / hz;
    const int scale = hz / 30;
    for (int i = 0; i < 110 * scale; ++i) {
        if (i >= 15 * scale) pad.ly = 0;
        pad.buttons = i >= 24 * scale && i < 27 * scale ? uint32_t(MeL1) : 0;
        // Edge_Start faces -X. TdGame #14665 requires 350 forward.
        // Sample 24 leaves the first press below that gate at both rates.
        // At 30 Hz the sixth released stride still gives only 340.664.
        const int since = i - landed;
        const bool early = landed >= 0 && since >= scale && since < 9 * scale;
        const bool fast = landed >= 0 && since >= 16 * scale && since < 24 * scale;
        if (early || fast) pad.buttons = MeL2;
        if (landed >= 0 && since == scale) CHECK(-w.get_vec(game.pawn, "Velocity").x < 350.f);
        if (fast && since == 16 * scale) CHECK(-w.get_vec(game.pawn, "Velocity").x >= 350.f);
        CHECK(session.tick(pad));
        CHECK(w.get_object(game.player_controller, "Pawn") == game.pawn);
        const auto next = w.get_vec(game.pawn, "Location");
        const auto move = w.get_byte(game.pawn, "MovementState");
        jumped |= move == 11;
        if (early) {
            CHECK(move == 15);
            crouched = true;
        }
        if (fast && since == 16 * scale) CHECK(move == 16);
        slid |= fast && move == 16;
        if (jumped && landed < 0) {
            CHECK(std::fabs(next.z - pos.z) < 40);
            if (w.get_byte(game.pawn, "Physics") == PHYS_Walking) {
                landed = i;
                CHECK_NEAR(-w.get_vec(game.pawn, "Velocity").x, hz == 30 ? 340.1581f : 323.2951f, .01f);  // from a stand, without the drop that the intro gave her
            }
        }
        pos = next;
    }
    CHECK(jumped && landed > 25 * scale && crouched && slid);
    CHECK(pos.x < start.x - 100);
    CHECK(w.get_byte(game.pawn, "MovementState") == 1 && pawn_movement_info(game.pawn).on_floor);
    CHECK(!w.get_byte(game.player_controller, "bIgnoreMoveInput"));
    CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
}

TEST(me_parkour_story_roof_run) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    CHECK(data && stage);
    if (!data || !stage) return;
    for (int hz : {30, 60}) check_story_roof_run(data, stage, hz);
}

static void check_playable_story_roof(const char* data, const char* stage, int hz) {
    const std::string root(stage);
    const auto levels = sp01::read_levels(root + "/zone0.levels");
    AudioRing<4096> ring;
    size_t audible = 0;
    MeRuntime runtime;
    sp01::boot(runtime, data, root + "/plain", levels, "FRA");
    sp01::Session session(runtime);
    const auto saved = audio_options();
    AudioRuntimeOptions options;
    options.asset_dir = root + "/audio/FRA";
    options.trace = options.level_trace = true;
    audio_set_options(options);
    session.prepare(levels, root);
    audio_set_options(saved);
    auto* audio = audio_instance(*runtime.vm);
    CHECK(audio && audio->ready());
    if (!audio || !audio->ready()) return;
    session.enable_hud(MeHudLanguage::FRA);
    const auto game = session.start();
    std::string why;
    if (!game.error.empty() || !game.player_controller || !session.advance_to_playable_start(why))
        throw std::runtime_error("SP01 playable startup failed: " + game.error + why);
    auto& w = session.scene.world;
    auto* pc = game.player_controller;
    auto current = [&] { return w.get_object(pc, "Pawn"); };
    auto location = [&] { return w.get_vec(current(), "Location"); };
    auto velocity = [&] { return w.get_vec(current(), "Velocity"); };
    auto move = [&] { return w.get_byte(current(), "MovementState"); };
    const int scale = hz / 30;
    auto settle = [&] {
        PadSample idle{};
        idle.dt = 1.f / hz;
        for (int i = 0; i < hz / 2; ++i) CHECK(session.tick(idle));
        CHECK(session.active_checkpoint() == "After_Intro");
        CHECK(current() && w.is_live(current()));
        CHECK_NEAR(location().x, 19309.41f, 1.f);
        CHECK(!w.get_byte(pc, "bIgnoreMoveInput"));
    };
    settle();
    const auto start = location();
    const auto yaw = w.get_rot(pc, "Rotation").yaw;
    const auto& math = UeMath::get();
    const float x = math.cos_u(yaw), y = math.sin_u(yaw);
    auto progress = [&](Vec3 p) { return x * (p.x - start.x) + y * (p.y - start.y); };
    auto lateral = [&](Vec3 v) { return x * v.y - y * v.x; };
    PadSample pad{};
    pad.dt = 1.f / hz;
    pad.ly = 0;
    auto* first = current();
    // Jump over the first box's internal diagonal. Continue without a
    // second jump to miss the gap, then keep pushing forward through death.
    // At 30 Hz sample 10 reaches the far handhold (011F9C30).
    const int miss_jump = hz == 30 ? 9 : 20;
    bool unpossessed = false;
    for (int i = 0; i < 12 * hz; ++i) {
        pad.buttons = i >= miss_jump && i < miss_jump + 3 * scale ? uint32_t(MeL1) : 0;
        CHECK(session.tick(pad));
        if (i == miss_jump) CHECK(move() == 11);
        if (i == miss_jump + scale) {
            CHECK(-velocity().x > 440.f);
            CHECK(std::fabs(lateral(velocity())) < 1.f);
        }
        // The new pawn already moves in the frame of the reload: let go of the stick before.
        if (!current()) unpossessed = true, pad.ly = 128;
        else if (current() != first) break;
    }
    CHECK(unpossessed && current() && current() != first && w.is_live(current()));
    if (!current() || current() == first) return;

    // The first pass uses the pawn just respawned by gameplay. Later runs
    // use the same checkpoint reload path as the pause menu.
    struct Run { int side; bool roll; int tuck; };
    const Run runs[] = {{1, false, 0}, {-1, false, 0}, {0, false, 0}, {0, true, 0},
                        {1, false, 6}, {-1, false, 10}};
    for (auto [side, roll, tuck] : runs) {
        if ((side != 1 || tuck) && !session.reload_last_checkpoint())
            throw std::runtime_error("SP01 checkpoint reload failed");
        settle();
        pad.ly = 0;
        // Drain exactly one output period per gameplay tick. Check mixer
        // voice starts, not just cue requests (a missing wave can be silent).
        audio->clear_trace();
        audio->set_output_sink([&](const int16_t* pcm, size_t frames) { ring.push(pcm, frames); });
        const auto before = audible;
        auto* runner = current();
        // One fewer ground stride on the right keeps the landing line
        // clear of the sloped rim (480027) before the slide.
        const int run = 24 * scale - (side > 0 ? 1 : 0);
        int landed = -1, slide = -1, gap = -1, roll_press = -1, impact = -1;
        int ramp_jump = -1, vault_press = -1;
        float launch_side = 0.f, flight_side = 0.f, slide_start = 0.f, impact_pos = 0.f;
        bool stood = false, recovered = false, fence = false, vaulted = false;
        for (int i = 0; i < 14 * hz; ++i) {
            // Steer on the run-up and add a distinct airborne correction.
            // The right lane steers less: pressed against the parapet at y -3410,
            // stepUp (012B7860) scales the rest of each move twice and she slows down.
            const int steer = side > 0 ? 40 : 48;
            pad.lx = 128 + side * (i < run ? steer : (i > run && landed < 0 ? 64 : 0));
            pad.buttons = i >= run && i < run + 3 * scale ? uint32_t(MeL1) : 0;
            if (landed >= 0 && i >= landed + scale && i < landed + 9 * scale) pad.buttons = MeL2;
            if (stood && gap < 0 && progress(location()) >= 1680.f) gap = i;
            if (gap >= 0 && i < gap + 3 * scale) pad.buttons = MeL1;
            // Tap down in the last part of the fall, before the second roof.
            if (roll && gap >= 0 && roll_press < 0 && location().z < 7700.f) roll_press = i;
            if (roll_press >= 0 && i < roll_press + 3 * scale) pad.buttons = MeL2;
            // Both side lanes run up two ramps. Jump off the second crest
            // to clear the fence. The right lane lands later, so release
            // and press Jump again on the ground to vault the next obstacle.
            if (side && recovered && ramp_jump < 0 && (tuck ? location().x <= 15522.f : progress(location()) >= 3872.f)) {
                CHECK(location().z > 7560.f);
                CHECK(std::hypot(velocity().x, velocity().y) > 400.f);
                ramp_jump = i;
            }
            if (ramp_jump >= 0 && i < ramp_jump + 15 * scale) pad.buttons = MeL1;
            // Two early takeoffs reported on the second ramp. The runner
            // tucks six or ten 30 Hz frames later and clears the high mesh.
            if (tuck && ramp_jump >= 0 && i >= ramp_jump + tuck * scale && !fence)
                pad.buttons |= MeL2;
            if (side && fence && vault_press < 0 && progress(location()) > 4550.f &&
                move() == 1 && pawn_movement_info(runner).on_floor) vault_press = i;
            if (vault_press >= 0 && i < vault_press + 12 * scale) pad.buttons = MeL1;
            CHECK(session.tick(pad));
            int16_t block[3200];
            const size_t frames = 48000 / hz;
            ring.pop(block, frames);
            for (size_t j = 0; j < frames; ++j) audible += block[2*j] || block[2*j+1];
            CHECK(current() == runner);
            if (current() != runner) return;
            const auto v = velocity();
            const auto pos = location();
            const int state = move();
            if (i == run) {
                CHECK(state == 11 && std::hypot(v.x, v.y) > 575.f);
                launch_side = lateral(v);
            }
            if (i > run && landed < 0) {
                if (w.get_byte(runner, "Physics") == PHYS_Walking) {
                    landed = i;
                    CHECK(x * v.x + y * v.y > 395.f);
                    if (side) CHECK(side * (flight_side - launch_side) > 20.f);
                    else CHECK(std::fabs(flight_side) < 1.f);
                } else flight_side = lateral(v);
            }
            if (state == 16 && slide < 0) {
                slide = i;
                slide_start = progress(pos);
            }
            if (slide >= 0 && !stood && state == 1) {
                // A glancing hit on the right-hand sloped rim must keep
                // the tangential displacement already covered this tick.
                CHECK(progress(pos) - slide_start > 145.f);
                CHECK(!w.get_byte(pc, "bIgnoreMoveInput"));
                stood = true;
            }
            if (i == gap) CHECK(state == 11);
            if (gap >= 0 && state == (roll ? 91 : 20) && impact < 0) {
                impact = i;
                impact_pos = progress(pos);
                CHECK(impact_pos > 2600.f && pos.z > 7400.f);
                if (roll) CHECK(roll_press > gap && roll_press < impact && w.get_byte(pc, "bIgnoreMoveInput"));
            }
            if (impact >= 0 && state == 1 && !w.get_byte(pc, "bIgnoreMoveInput") && !recovered) {
                // FallingLandRoll must drive the root and release input via
                // its animation end, even after the package streams close.
                if (roll) {
                    CHECK(i - impact < 2 * hz);
                    CHECK(progress(pos) - impact_pos > 200.f);
                }
                recovered = progress(pos) > 2900.f;
            }
            if (i == ramp_jump) CHECK(state == 11);
            if (tuck && ramp_jump >= 0 && i == ramp_jump + tuck * scale) CHECK(state == 61);
            if (ramp_jump >= 0 && pos.x < 15060.f) fence = true;
            if (vault_press >= 0 && state == 9) vaulted = true;
            if (vaulted && state == 1 && progress(pos) > 5000.f && !w.get_byte(pc, "bIgnoreMoveInput")) break;
            if (recovered && !side && progress(pos) > 4150.f) {
                // This fence extends 264 units above the roof. Running
                // straight at its beveled base may not pass through it.
                audio->set_output_sink({});
                for (int n = 0; n < hz / 3; ++n) CHECK(session.tick(pad));
                CHECK(current() == runner && location().x >= 15134.f && location().x < 15146.f);
                CHECK(std::fabs(velocity().x) < 20.f);
                fence = true;
                break;
            }
        }
        audio->set_output_sink({});
        audio->flush_output();
        auto played = [&](const char* cue) {
            return std::any_of(audio->trace_lines().begin(), audio->trace_lines().end(), [&](const auto& line) {
                return line.find(" start cue=") != line.npos && line.find(cue) != line.npos;
            });
        };
        CHECK(played("Female_FootStepRun"));
        CHECK(played("Cloth.Run"));
        if (roll) {
            CHECK(played("Body.Roll"));
            CHECK(played("Breath_Medium_Short"));
        }
        if (side) CHECK(played("Movement.Vault"));
        CHECK(audible > before);
        CHECK_EQ(audio->mixer().stats().voice_steals, 0);
        CHECK_EQ(audio->stats().errors, 0);
        CHECK(!audio->stats().output_failed);
        CHECK_EQ(ring.stats().underrun_grains, 0u);
        CHECK_EQ(ring.stats().dropped_frames, 0u);
        CHECK(landed > run && slide == landed + scale && stood && gap > slide);
        CHECK(impact > gap && recovered && fence);
        if (side) CHECK(vaulted && move() == 1 && progress(location()) > 5000.f &&
                        !w.get_byte(pc, "bIgnoreMoveInput"));
        CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
        CHECK(take_native_export_errors().empty());
    }
}

TEST(me_parkour_story_playable_roof) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    CHECK(data && stage);
    if (!data || !stage) return;
    for (int hz : {30, 60}) check_playable_story_roof(data, stage, hz);
}

TEST(me_parkour_after_balance_ramp_to_wallrun) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    if (!data || !stage) throw std::runtime_error("incomplete SP01 fixture");
    const std::string root(stage);
    auto levels = sp01::read_levels(root + "/zone0.levels");
    MeRuntime runtime;
    sp01::boot(runtime, data, root + "/plain", levels, "FRA");
    sp01::Session session(runtime);
    session.prepare(levels, root);
    session.enable_hud(MeHudLanguage::FRA);
    const auto game = session.start();
    std::string why;
    if (!game.error.empty() || !session.advance_to_playable_start(why) ||
        !session.resume_checkpoint("After_Balance_Walk", why)) throw std::runtime_error(game.error + why);
    auto& w = session.scene.world;
    auto* pawn = w.get_object(game.player_controller, "Pawn");
    auto previous = w.get_vec(pawn, "Location");
    // Q12 pt1-pt2-30.pad, zero-based gameplay samples through the
    // wall jump. Stay on the near side of the ramp until takeoff.
    for (int i = 0; i <= 144; ++i) {
        PadSample pad{};
        pad.dt = 1.f/30;
        pad.ly = 0;
        if (i == 48 || i == 49) pad.rx = 1;
        if ((i >= 88 && i <= 90) || (i >= 123 && i <= 135)) pad.rx = 255;
        if (i == 121) pad.rx = 207;
        if (i == 122) pad.rx = 239;
        if (i == 136) pad.rx = 78;
        if ((i >= 115 && i <= 135) || i == 144) pad.buttons = MeL1;
        if (!session.tick(pad)) throw std::runtime_error("SP01 wallrun tick failed");
        const auto pos = w.get_vec(pawn, "Location");
        const auto state = w.get_byte(pawn, "MovementState");
        if (i >= 105 && i < 115) {
            CHECK_EQ(state, 1);
            CHECK(previous.x - pos.x > 20.f);
            CHECK(std::abs(pos.z - previous.z) < 4.f);
        }
        if (i == 114) {
            const auto floor = session.scene.collision.trace(pos, {pos.x, pos.y, pos.z - 140}, {30,30,0});
            CHECK(floor.actor && floor.actor->path() == "Edge_Pt1.TheWorld.PersistentLevel.BlockingVolume_8");
            CHECK_NEAR(floor.normal.z, .98639f, .001f);
        }
        if (i >= 115 && i < 124) CHECK_EQ(state, 11);
        if (i >= 124 && i < 144) {
            CHECK_EQ(state, 4);
            CHECK_EQ(w.get_byte(pawn, "Physics"), 12);
            // The first wall contact consumes a partial stride at i=132.
            CHECK(pos.x < previous.x);
            CHECK(w.get_vec(pawn, "Velocity").x < -700.f);
        }
        if (i == 144) CHECK_EQ(state, 12);
        previous = pos;
    }
    CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
}

// ATdPawn::stepUp (PC 0x012b7860) lowers a trace after the raised move, here on the inclined rim of a parapet. The
// PC recorded time .1176 and the rim (normal z .665). The move that follows from the same place gives the same.
TEST(me_parkour_step_trace_stops_where_the_move_does) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    if (!data || !stage) throw std::runtime_error("incomplete SP01 fixture");
    const std::string root(stage);
    auto levels = sp01::read_levels(root + "/zone0.levels");
    MeRuntime runtime;
    sp01::boot(runtime, data, root + "/plain", levels, "FRA");
    sp01::Session session(runtime);
    session.prepare(levels, root);
    const auto game = session.start();
    if (!game.error.empty()) throw std::runtime_error(game.error);
    auto& w = session.scene.world;
    auto* pawn = w.get_object(game.player_controller, "Pawn");
    const Vec3 body{30, 30, 90}, down{0, 0, -37};
    const auto trace = [&](Vec3 from) {
        SweepHit hit{};
        if (!me_trace::movement_hit(w, pawn, from, {from.x, from.y, from.z + down.z}, body, 0x20df, hit, true, true,
                                    SweepContact::Blocking)) hit.time = 1;
        return hit;
    };
    const auto move = [&](Vec3 from) {
        LineTraceQuery query{};
        query.td_move_extent = query.retail_move_extent = true;
        const Vec3 to{from.x, from.y, from.z + down.z};
        SweepHit hit{};
        if (collision_world()->sweep_cylinder(from, to, body.x, body.z, &hit, &down, &query))
            me_trace::component_contact(hit, from, to, body);
        else hit.time = 1;
        return hit;
    };
    const Vec3 rim{18056.375f, -3409.863f, 8186.103f};
    const auto hit = trace(rim);
    CHECK_NEAR(hit.time, .1176f, .0003f);  // .01 unit; the PC value is rounded to four digits
    CHECK_NEAR(hit.normal.z, .665f, .001f);
    int blocked = 0, apart = 0;
    for (int i = 0; i < 6000; ++i) {
        const Vec3 from{rim.x + float(i % 20) * 9.7f - 97, rim.y + float(i / 20 % 60) * 1.31f - 40,
                        rim.z + float(i / 1200) * 4.3f - 8};
        const auto a = trace(from), b = move(from);
        blocked += b.time < 1;
        if (std::fabs(a.time - b.time) > .0002f || (b.time < 1 && std::fabs(a.normal.z - b.normal.z) > .001f))
            if (++apart <= 6)
                std::printf("%.3f %.3f %.3f: trace %.4f nz %.3f, move %.4f nz %.3f\n", from.x, from.y, from.z, a.time,
                            a.normal.z, b.time, b.normal.z);
    }
    std::printf("step traces: %d blocked, %d apart\n", blocked, apart);
    CHECK(blocked > 1000);
    CHECK_EQ(apart, 0);
}

TEST(me_parkour_after_balance_off_center_brush_seam) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    if (!data || !stage) throw std::runtime_error("incomplete SP01 fixture");
    const std::string root(stage);
    auto levels = sp01::read_levels(root + "/zone0.levels");
    MeRuntime runtime;
    sp01::boot(runtime, data, root + "/plain", levels, "FRA");
    sp01::Session session(runtime);
    session.prepare(levels, root);
    session.enable_hud(MeHudLanguage::FRA);
    const auto game = session.start();
    std::string why;
    if (!game.error.empty() || !session.advance_to_playable_start(why) ||
        !session.resume_checkpoint("After_Balance_Walk", why)) throw std::runtime_error(game.error + why);
    auto& w = session.scene.world;
    auto* pawn = w.get_object(game.player_controller, "Pawn");
    // At the seam, triangle 3's limiting box axis follows the adjoining
    // 1:6 face. The old in-plane edge gave (0.566,-0.800,0.200).
    const auto seam = session.scene.collision.trace({-774,-2069,6270}, {-774,-2069,6180},
        {30,30,88}, nullptr, -2.f, true, SweepContact::Blocking);
    CHECK(seam.actor && seam.actor->path() == "Edge_Pt1.TheWorld.PersistentLevel.BlockingVolume_8");
    CHECK_NEAR(seam.normal.x, .164399f, .001f);
    CHECK_NEAR(seam.normal.z, .986394f, .001f);
    CHECK_NEAR(seam.location.z, 6214.0117f, .001f);  // the PC's 6215.0117, before its unit of distance
    auto previous = w.get_vec(pawn, "Location");
    for (int i = 0; i <= 118; ++i) {
        PadSample pad{};
        pad.dt = 1.f/30;
        pad.ly = 0;
        if (i == 48 || i == 49) pad.rx = 1;
        if (i == 88) pad.rx = 255;
        if (i == 89) pad.rx = 226;
        if (!session.tick(pad)) throw std::runtime_error("SP01 ramp tick failed");
        const auto pos = w.get_vec(pawn, "Location");
        if (i >= 111) {
            CHECK_EQ(w.get_byte(pawn, "MovementState"), 1);
            CHECK(previous.x - pos.x > 20.f);
            CHECK(std::abs(pos.z - previous.z) < 4.f); // previously +17.69 at 114
        }
        if (i == 114) {
            CHECK_NEAR(pos.x, -788.1f, 1.f);
            CHECK_NEAR(pos.y, -2077.f, 1.f);
        }
        previous = pos;
    }
    const auto floor = w.get_vec(pawn, "Floor");
    CHECK_NEAR(floor.x, 0.f, .001f);
    CHECK_NEAR(floor.y, .242536f, .001f);
    CHECK_NEAR(floor.z, .970143f, .001f);
    CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
}

TEST(me_parkour_preserves_held_action_across_a_chord) {
    MeParkourInput input;
    std::vector<std::string> events;
    auto send = [&](const char* action) { events.emplace_back(action); };
    input.update(MeL1 | MeR1, send);
    input.update(MeL1 | MeR2, send);
    input.update(MeCross, send);
    input.update(MeCircle, send);
    input.update(0, send);
    CHECK(events == std::vector<std::string>({"Jump", "LookBehind", "AttemptReactionTime", "StopJump",
                                               "UsePress", "UseRelease", "LookAtPress", "LookAtRelease"}));
}
