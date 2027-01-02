// Required-data replay proof. Each scenario runs in a fresh child: native
// subsystem owners currently outlive a scenario and must not leak into its peer.
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>
#include <sys/wait.h>
#include <unistd.h>
#include "core/scenario.h"
#include "core/game.h"
#include "core/kismet.h"
#include "core/movement.h"
#include "core/player.h"
#include "core/package.h"
#include "core/props.h"
#include "core/world.h"
#include "test.h"
using namespace amr;
namespace {
constexpr int kFrames = 900;
constexpr const char* kContext = "Chapter1_L1_Doctor_S.TheWorld.PersistentLevel.ContextActor_0";
constexpr const char* kContextEvent = "Chapter1_L1_Doctor_S.TheWorld.PersistentLevel.Main_Sequence.Prefabs.PRE_LDN_Interact_Seq_0.SeqEvent_ContextActionActivated_0";
uint32_t bits(float x) { uint32_t b; std::memcpy(&b, &x, 4); return b; }
float value(uint32_t b) { float x; std::memcpy(&x, &b, 4); return x; }
int integer(Object* o, const char* name) {
    auto* p = o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    int n = 0;
    if (p && p->pk == PropKind::Int && o->props) std::memcpy(&n, o->props + p->offset, 4);
    return n;
}
std::string path(Object* o) { return o ? o->path() : "None"; }
class ReplayHost : public ScenarioHost {
public:
    bool completed = false;
    double now_ms() override { return 0; }
    bool file_exists(const std::string& s) override {
        FILE* f = std::fopen(s.c_str(), "rb"); if (!f) return false; std::fclose(f); return true;
    }
    std::unique_ptr<Package> load_package(const std::string& s, bool stream, std::string* e) override {
        return stream ? Package::load_file(s, Package::Mode::kStream, e) : Package::load_file(s, e);
    }
    void log(const std::string& s) override {
        if (s.find(": 16/16 stops reached") != std::string::npos) completed = true;
    }
    void error(const std::string& s) override { std::printf("    replay setup: %s\n", s.c_str()); }
};
struct Row { LocalInputSample input; std::string snapshot; };
std::string snapshot(const ScenarioFrame& f) {
    auto& w = *f.world;
    auto* pawn = f.game->pawn;
    std::ostringstream out;
    out << path(pawn) << std::hex;
    for (const char* n : {"Location", "Velocity", "Acceleration"}) {
        Vec3 v = w.get_vec(pawn, n);
        out << ' ' << bits(v.x) << ' ' << bits(v.y) << ' ' << bits(v.z);
    }
    for (auto* a : {pawn, f.game->player_controller}) {
        Rot3 r = w.get_rot(a, "Rotation");
        out << ' ' << r.pitch << ' ' << r.yaw << ' ' << r.roll;
    }
    const auto& m = pawn_movement_info(pawn);
    out << ' ' << int(w.get_byte(pawn, "Physics")) << ' ' << m.on_floor << ' ' << m.wall_hit_total
        << ' ' << m.landings << ' ' << path(m.last_wall_actor)
        << ' ' << path(w.get_object(pawn, "Base"))
        << ' ' << path(w.get_object(pawn, "CurrentContextActor"))
        << ' ' << w.get_bool(pawn, "bIsDoingContextAction");
    // Identity and natural output at every frame, not just final class counts.
    for (Object* e : w.kismet()->events()) {
        const int n = integer(e, "TriggerCount");
        if (n) out << " [" << path(e) << ' ' << n << ' '
                   << path(w.get_object(e, "Originator")) << ' '
                   << path(w.get_object(e, "Instigator")) << ']';
    }
    return out.str();
}
std::vector<Row> read_rows(const char* file) {
    std::ifstream in(file);
    std::vector<Row> rows;
    for (std::string line; std::getline(in, line);) {
        std::istringstream s(line); Row r; uint32_t b = 0; int down = 0;
        for (float& a : r.input.axes) { s >> std::hex >> b; a = value(b); }
        s >> down; r.input.context_down = down;
        std::getline(s, r.snapshot); // leading separator is deliberately retained
        rows.push_back(r);
    }
    return rows;
}
int scenario_child(const char* transcript, int mode) {
    ReplayHost host;
    ScenarioOptions opt;
    const char* env = std::getenv("AMR_PACKAGE_DIR");
    opt.package_dir = env ? env : "../amr-data/packages";
    CHECK(host.file_exists(opt.package_dir + "/AliceGame.upk"));
    if (!host.file_exists(opt.package_dir + "/AliceGame.upk")) return 1;
    const bool record = mode == 0, negative = mode == 2;
    std::vector<Row> rows = record ? std::vector<Row>{} : read_rows(transcript);
    if (!record) CHECK_EQ(rows.size(), size_t(kFrames));
    if (!record && rows.size() != kFrames) return 1;
    std::ofstream out;
    if (record) { out.open(transcript); CHECK(bool(out)); opt.route = "chapter1_progress"; }
    opt.ticks = kFrames;
    int mismatches = 0, turns = 0, presses = 0, context_count = 0, touches = 0;
    bool context_identity = false;
    LocalInputSample sample;
    opt.frames.begin = [&](const ScenarioFrame& f, float*) {
        auto& w = *f.world;
        CHECK(collision_world() != nullptr);
        CHECK(movement_collision() != nullptr);
        CHECK(movement_collision_for(w.get_vec(f.game->pawn, "Location")) == collision_world());
        if (f.frame == 0) {
            CHECK_EQ(w.get_rot(f.game->pawn, "Rotation").yaw, -32768);
            CHECK_EQ(w.get_rot(f.game->player_controller, "Rotation").yaw, -32768);
            CHECK_EQ(w.get_rot(f.game->pawn, "DesiredRotation").yaw, -32768);
            Vec3 start = w.get_vec(f.game->pawn, "Location");
            start.z += 2.f;
            Vec3 end = start; end.z -= 200.f;
            SweepHit floor;
            CHECK(collision_world()->line_trace(start, end, Vec3{24.04163f, 24.04163f, 78.f},
                                               &floor, nullptr, .7f, true));
            CHECK(path(floor.actor) == "Chapter1_L1_Doctor_Ins.TheWorld.PersistentLevel");
            CHECK(floor.source == CollisionSource::Bsp);
            CHECK(floor.normal.z >= .7f);
        }
        if (!record) {
            sample = rows[size_t(f.frame)].input;
            if (negative) sample.axes[2] = 0; // detect steering hidden outside public input
            auto result = f.player->apply_input(sample);
            if (sample.context_down) { CHECK(result.changed && result.dispatched); ++presses; }
        } else {
            sample = f.player->sample_input();
            if (sample.context_down) ++presses;
        }
        turns += sample.axes[2] != 0.f;
        return true;
    };
    opt.frames.end = [&](const ScenarioFrame& f, double) {
        const std::string state = " " + snapshot(f);
        if (record) {
            for (float a : sample.axes) out << std::hex << bits(a) << ' ';
            out << int(sample.context_down) << state << '\n';
        } else if (state != rows[size_t(f.frame)].snapshot) {
            if (++mismatches == 1)
                std::printf("    %s first trajectory difference: f%d\n", negative ? "negative" : "replay", f.frame);
        }
        for (Object* e : f.world->kismet()->events()) {
            if (path(e) != kContextEvent) continue;
            context_count = integer(e, "TriggerCount");
            if (context_count) {
                auto& w = *f.world;
                Object* ctx = w.get_object(e, "Originator");
                CHECK(path(ctx) == kContext);
                CHECK(w.get_object(e, "Instigator") == f.game->pawn);
                CHECK_EQ(integer(ctx, "TriggerTimes"), 1);
                CHECK(!w.get_bool(ctx, "bContextActionStarted"));
                CHECK(!w.get_bool(f.game->pawn, "bIsDoingContextAction"));
                context_identity = true;
            }
        }
        if (!negative && f.frame == kFrames - 1) {
            const auto& movement = pawn_movement_info(f.game->pawn);
            CHECK(movement.wall_hit_total > 0);
            CHECK(movement.last_wall_actor != nullptr);
            CHECK(path(movement.last_wall_actor) ==
                  "Chapter1_L1_Doctor_Ins.TheWorld.PersistentLevel.BlockingVolume_25");
            if (record)
                std::printf("    collision blocker %s, %d wall hits\n",
                            path(movement.last_wall_actor).c_str(), movement.wall_hit_total);
        }
        touches = f.world->kismet()->touch_activations();
        return true;
    };
    ScenarioStats st;
    CHECK_EQ(run_scenario(host, opt, &st), 0);
    CHECK_EQ(st.ticks_done, kFrames);
    CHECK_EQ(st.script_error_groups, size_t(0));
    CHECK_EQ(presses, 1);
    if (negative) {
        CHECK(mismatches > 500);
        CHECK_EQ(turns, 0);
        CHECK_EQ(context_count, 0);
        CHECK(!context_identity);
    } else {
        CHECK(turns > 100);
        CHECK_EQ(mismatches, 0);
        CHECK_EQ(context_count, 1);
        CHECK(context_identity);
        CHECK_EQ(touches, 6);
        if (record) CHECK(host.completed);
    }
    std::printf("    %s: %d frames, %d turn samples, %d presses, %d touch firings, context %d, differences %d\n",
                record ? "record" : (negative ? "negative" : "replay"), kFrames, turns, presses, touches, context_count, mismatches);
    return amrtest::g_failures ? 1 : 0;
}
}
TEST(player_recorded_axes_reproduce_collision_and_natural_context_required_data) {
    char transcript[] = "/tmp/amr-input-replay-XXXXXX";
    int fd = mkstemp(transcript); CHECK(fd >= 0); if (fd < 0) return; close(fd);
    for (int mode : {0, 1, 2}) {
        std::fflush(stdout);
        pid_t child = fork(); CHECK(child >= 0); if (child < 0) break;
        if (!child) { int result = scenario_child(transcript, mode); std::fflush(stdout); _exit(result); }
        int child_status = 0;
        CHECK_EQ(waitpid(child, &child_status, 0), child);
        CHECK(WIFEXITED(child_status));
        if (WIFEXITED(child_status)) CHECK_EQ(WEXITSTATUS(child_status), 0);
    }
    unlink(transcript);
}
