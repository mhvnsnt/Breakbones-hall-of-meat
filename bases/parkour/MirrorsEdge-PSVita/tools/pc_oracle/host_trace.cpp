// Replays a tape on our engine and writes the recorder's trace format. These
// rows are never PC data. Usage: pc_oracle_host_trace <tape> <out.csv> [--write-pose]
// ORACLE_HZ gives the rate, as in the recorder; without it, 30. HOST_CONSOLE=1 steps her fall as the Vita does.
//
// `place` and `restore` run the native SetLocation, as the recorder does.
// --write-pose keeps the shortcut of the unit test harness instead: it writes
// Location and leaves Base and Floor alone.
// Needs ME_SP00_DATA and ME_SP00_ALC, like tests/unit/test_me_walking_collision.cpp.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>

#include "core/me_parkour.h"
#include "core/me_runtime.h"
#include "tape_replay.h"

using namespace amr;

int main(int argc, char** argv) try {
    const char *data = std::getenv("ME_SP00_DATA"), *alc = std::getenv("ME_SP00_ALC");
    if (argc < 3 || !data || !alc)
        return std::fprintf(stderr, "usage: pc_oracle_host_trace <tape> <out.csv> [--write-pose] (needs ME_SP00_DATA, ME_SP00_ALC)\n"), 2;
    const auto tape = read_tape(argv[1]);
    MeRuntime runtime;
    if (!runtime.boot(data, "FRA", [](const auto&) {}, MeRuntime::Use::PrepareWorld)) throw std::runtime_error("boot failed");
    MeWorld session(runtime);
    std::string why;
    if (!session.prepare(alc, why)) throw std::runtime_error(why);
    session.world.configure_touch_broadphase(TouchBroadphaseMode::On);
    FILE* out = std::fopen(argv[2], "w");
    if (!out) throw std::runtime_error("cannot write the trace");
    std::fputs("label,tick,frame,dt,loc_x,loc_y,loc_z,vel_x,vel_y,vel_z,acc_x,acc_y,acc_z,rot_pitch,rot_yaw,rot_roll,view_yaw,physics,move_state,"
               "floor_x,floor_y,floor_z,base,input_forward,input_strafe,ground_speed,n_perform,n_walk,n_fall,n_step,step_dz,physics_dt,pre_x,pre_y,pre_z,post_y,post_z\n", out);
    TapeReplay r{session, session.world};
    r.write_pose = argc > 3 && !std::strcmp(argv[3], "--write-pose");
    if (const char* hz = std::getenv("ORACLE_HZ")) r.dt = 1.f / std::max(std::atoi(hz), 1);
    if (std::getenv("HOST_CONSOLE")) me_fall_step = 1.f / 60;
    if (!r.game.error.empty() || !r.game.pawn) throw std::runtime_error("startup " + r.game.error);
    World& w = session.world;
    int locked = -1;
    r.sample = [&](const char* label, int index, float forward, float strafe, Vec3 pre) {
        // A script lock on the stick looks like a movement defect in the trace.
        const int lock = w.get_byte(r.game.player_controller, "bIgnoreMoveInput");
        if (lock != locked) std::printf("%s %d frame %u bIgnoreMoveInput %d\n", label, index, r.frame, locked = lock);
        const Vec3 l = r.vec("Location"), v = r.vec("Velocity"), a = r.vec("Acceleration"), f = r.vec("Floor");
        const Rot3 rot = w.get_rot(r.game.pawn, "Rotation"), view = w.get_rot(r.game.player_controller, "Rotation");
        Object* base = w.get_object(r.game.pawn, "Base");
        std::fprintf(out, "%s,%d,%u,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%d,%d,%d,%d,%d,%d,%.9g,%.9g,%.9g,%s,%.9g,%.9g,%.9g,"
                          ",,,,,%.9g,%.9g,%.9g,%.9g,,\n",
                     label, index, r.frame, double(r.dt), double(l.x), double(l.y), double(l.z), double(v.x), double(v.y), double(v.z),
                     double(a.x), double(a.y), double(a.z), rot.pitch, rot.yaw, rot.roll, view.yaw,
                     w.get_byte(r.game.pawn, "Physics"), w.get_byte(r.game.pawn, "MovementState"),
                     double(f.x), double(f.y), double(f.z),
                     base ? base->path().c_str() : "None", double(forward), double(strafe),
                     double(w.get_float(r.game.pawn, "GroundSpeed")), double(r.dt), double(pre.x), double(pre.y), double(pre.z));
    };
    for (const auto& step : tape) r.run(step);
    std::fclose(out);
    return 0;
} catch (const std::exception& e) {
    return std::fprintf(stderr, "%s\n", e.what()), 1;
}
