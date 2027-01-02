// Replays the recorder tapes and compares every tick with what the retail PC
// game did (tests/golden/pc_oracle, see tools/pc_oracle/README.md). A failure
// here means the movement changed away from the PC game. Only a new PC
// recording justifies a change to the expected values.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "../../tools/pc_oracle/tape_replay.h"
#include "core/me_runtime.h"
#include "core/vm.h"
#include "test.h"

using namespace amr;

namespace {
// The gaps left today are 0.25 units and 0.39 units/s. They come from contact
// distances on edges, not from a different speed or path.
constexpr float kDistance = .3f;
constexpr float kSpeed = .5f;
// Held against a step too high to climb, the PC pawn bounces back .21 units on
// one tick and shows 6.3 units/s where ours stays still.
constexpr float kPushSpeed = 7.f;
// The turn on a bar adds the rotation of its clip tick by tick. At the end of the clip ours is 33 of 65536 away, 0.18
// degrees, and exact again when the clip has left.
constexpr int kYaw = 40;

float gap(const Vec3& a, const Vec3& b) {
    return std::max({std::fabs(a.x - b.x), std::fabs(a.y - b.y), std::fabs(a.z - b.z)});
}

// The engine pushes her at random in one tick: these two numbers of 32767 are the draws of the PC, for x and for y.
struct RandomPush {
    std::string label;
    int tick = -1;
    int draw[2] = {};
};
Vec3 pushed(Vec3 speed, int x, int y, float most, float sign = 1.f) {
    return {speed.x + sign * (float(x) / 32767.f - .5f) * most, speed.y + sign * (float(y) / 32767.f - .5f) * most, speed.z};
}
// Is this speed the one before the push plus two draws in a row of our stream, from the state `from` to where it is now?
bool pushed_by_our_draws(Vec3 speed, Vec3 before, float most, uint32_t from) {
    const auto next = [](uint32_t& state) { return int(((state = state * 214013u + 2531011u) >> 16) & 32767u); };
    for (int i = 0, x = next(from); i < 100000 && from != core_natives_crt_state(); ++i) {
        const int y = next(from);
        if (gap(speed, pushed(before, x, y, most)) < .01f) return true;
        x = y;
    }
    return false;
}

struct PcTick {
    Vec3 loc, vel;
    int physics = 0, move_state = 0;
    int yaw = 0;  // only in the trace of a turn
    bool has_yaw = false;
    int view = 0;  // only in the trace of a look
    bool has_view = false;
};
using PcTrace = std::map<std::pair<std::string, int>, PcTick>;

PcTrace read_pc_trace(const std::string& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot read " + path);
    PcTrace trace;
    std::string line;
    std::getline(in, line);  // column names
    while (std::getline(in, line)) {
        for (char& c : line) if (c == ',') c = ' ';
        std::istringstream text(line);
        std::string label;
        int tick = 0;
        PcTick t;
        if (text >> label >> tick >> t.loc.x >> t.loc.y >> t.loc.z >> t.vel.x >> t.vel.y >> t.vel.z >> t.physics >> t.move_state) {
            t.has_yaw = bool(text >> t.yaw);
            t.has_view = bool(text >> t.view);
            trace[{label, tick}] = t;
        }
    }
    return trace;
}

void compare_with_pc(const std::string& tape, const std::set<std::string>& pushing = {},
                     const RandomPush& push = {}) {
    const char *data = std::getenv("ME_SP00_DATA"), *alc = std::getenv("ME_SP00_ALC");
    if (!data || !alc) {
        std::printf("SKIP: needs ME_SP00_DATA and ME_SP00_ALC\n");
        return;
    }
    const std::string root = AMR_SOURCE_DIR;
    const auto pc = read_pc_trace(root + "/tests/golden/pc_oracle/" + tape + ".csv");
    CHECK(!pc.empty());

    MeRuntime runtime;
    if (!runtime.boot(data, "FRA", [](const auto&) {}, MeRuntime::Use::PrepareWorld)) throw std::runtime_error("SP00 boot failed");
    MeWorld session(runtime);
    std::string why;
    if (!session.prepare(alc, why)) throw std::runtime_error(why);
    session.world.configure_touch_broadphase(TouchBroadphaseMode::On);
    TapeReplay replay{session, session.world};
    if (!replay.game.error.empty() || !replay.game.pawn) throw std::runtime_error("SP00 startup " + replay.game.error);

    size_t compared = 0;
    float distance = 0, speed = 0;
    int angle = 0;
    std::map<std::string, bool> diverged;
    uint32_t draws = core_natives_crt_state();
    replay.sample = [&](const char* label, int index, float, float, Vec3) {
        const auto found = pc.find({label, index});
        if (diverged[label]) return;
        const Vec3 loc = replay.vec("Location");
        Vec3 vel = replay.vec("Velocity");
        if (push.label == label && index == push.tick && found != pc.end()) {
            const float most = session.world.get_float(replay.game.pawn, "GroundSpeed") * .2f;
            const Vec3 theirs = found->second.vel;
            // Ours is a push by the same rule with other draws. Then she goes on with the push of the PC.
            if (pushed_by_our_draws(vel, pushed(theirs, push.draw[0], push.draw[1], most, -1.f), most, draws))
                session.world.set_vec(replay.game.pawn, "Velocity", vel = theirs);
        }
        draws = core_natives_crt_state();
        const int physics = session.world.get_byte(replay.game.pawn, "Physics");
        const int state = session.world.get_byte(replay.game.pawn, "MovementState");
        const int yaw = session.world.get_rot(replay.game.pawn, "Rotation").yaw;
        int turned = found != pc.end() && found->second.has_yaw ? std::abs(int(int16_t(yaw - found->second.yaw))) : 0;
        if (found != pc.end() && found->second.has_view)
            turned = std::max(turned, std::abs(int(int16_t(session.world.get_rot(replay.game.player_controller, "Rotation").yaw - found->second.view))));
        const float allowed = pushing.count(label) ? kPushSpeed : kSpeed;
        const bool same = found != pc.end() && gap(loc, found->second.loc) <= kDistance && gap(vel, found->second.vel) <= allowed &&
            physics == found->second.physics && state == found->second.move_state &&
            turned <= kYaw;
        CHECK(same);
        ++compared;
        if (same) {
            distance = std::max(distance, gap(loc, found->second.loc));
            speed = std::max(speed, gap(vel, found->second.vel));
            angle = std::max(angle, turned);
            return;
        }
        diverged[label] = true;  // later ticks only repeat the first divergence
        if (found == pc.end()) return void(std::printf("%s %s: the PC segment ended before tick %d\n", tape.c_str(), label, index));
        const PcTick& t = found->second;
        std::printf("%s %s tick %d\n  PC   (%.3f %.3f %.3f) velocity (%.2f %.2f %.2f) physics %d move %d yaw %d\n"
                    "  ours (%.3f %.3f %.3f) velocity (%.2f %.2f %.2f) physics %d move %d yaw %d\n", tape.c_str(), label, index,
                    double(t.loc.x), double(t.loc.y), double(t.loc.z), double(t.vel.x), double(t.vel.y), double(t.vel.z), t.physics, t.move_state, t.yaw,
                    double(loc.x), double(loc.y), double(loc.z), double(vel.x), double(vel.y), double(vel.z), physics, state, yaw);
    };
    for (const auto& step : read_tape(root + "/tools/pc_oracle/tapes/" + tape + ".tape")) replay.run(step);
    bool any = false;
    for (const auto& [label, bad] : diverged) any |= bad;
    if (!any) CHECK_EQ(compared, pc.size());
    std::printf("%s: %zu of %zu PC ticks, largest gap %.3f units, %.3f units/s, yaw %d\n", tape.c_str(), compared, pc.size(),
                double(distance), double(speed), angle);
}
}  // namespace

TEST(me_pc_oracle_sp00_rest_starts) { compare_with_pc("sp00_rest_starts"); }
TEST(me_pc_oracle_sp00_stairs) { compare_with_pc("sp00_stairs"); }
TEST(me_pc_oracle_sp00_natural) { compare_with_pc("sp00_natural"); }
TEST(me_pc_oracle_sp00_buttons) { compare_with_pc("sp00_buttons"); }
// At 30 Hz the PC loses the speed of this vault: 463 forward becomes .09. Without the step of the console, so do we.
TEST(me_pc_oracle_sp00_rail_flat) {
    // On tick 31 of the jump she lands on the edge of a box where she cannot stand. processLanded (0x00eff5a0) moves her to a
    // free spot and pushes her at random, GroundSpeed * .2 * (draw - .5) in x and in y. The PC drew 24546 and 3145 of 32767,
    // 35.8715 and -58.1788: the draws 4131 and 4132 after srand(1), which the recorder forces.
    compare_with_pc("sp00_rail_flat", {}, {"jump_vault", 31, {24546, 3145}});
}
TEST(me_pc_oracle_sp00_box_natural) { compare_with_pc("sp00_box_natural", {"step42_rest", "low25_rest"}); }
TEST(me_pc_oracle_sp00_bar_turn) { compare_with_pc("sp00_bar_turn"); }
TEST(me_pc_oracle_sp00_air_turn_look) { compare_with_pc("sp00_air_turn_look"); }
