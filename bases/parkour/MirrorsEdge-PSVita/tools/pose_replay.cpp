// Host-only checkpoint/camera replay; --omit-pubs reproduces the recorded absent package.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "core/collision.h"
#include "core/game.h"
#include "core/movement.h"
#include "core/package.h"
#include "core/scenario.h"
#include "core/world.h"
#include "vita/camera.h"

using namespace amr;

namespace {

constexpr float kPi = 3.14159265358979323846f;

class ProbeHost : public ScenarioHost {
public:
    bool omit_pubs = false;
    double now_ms() override {
        const auto now = std::chrono::steady_clock::now();
        return std::chrono::duration<double, std::milli>(now.time_since_epoch()).count();
    }
    HeapSample heap() override { return {}; }
    std::unique_ptr<Package> load_package(const std::string& path, bool stream,
                                          std::string* error) override {
        if (omit_pubs && path.find("Chapter1_L1_LSP_Pubs.upk") != std::string::npos) {
            if (error) *error = "intentionally omitted to match integrated console evidence";
            return nullptr;
        }
        return Package::load_file(
            path, stream ? Package::Mode::kStream : Package::default_mode(), error);
    }
    bool file_exists(const std::string& path) override {
        std::FILE* f = std::fopen(path.c_str(), "rb");
        if (!f) return false;
        std::fclose(f);
        return true;
    }
    void log(const std::string& line) override { std::printf("%s\n", line.c_str()); }
    void error(const std::string& text) override { std::fprintf(stderr, "%s\n", text.c_str()); }
};

}  // namespace

int main(int argc, char** argv) {
    std::string packages = argc > 1 ? argv[1] : "../amr-data/packages";
    std::string input = "forward:30-150";
    std::string route;
    int ticks = 900;
    bool omit_pubs = false;
    std::string start = "checkpoint";
    for (int i = 2; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--input") && i + 1 < argc) input = argv[++i];
        else if (!std::strcmp(argv[i], "--route") && i + 1 < argc) route = argv[++i];
        else if (!std::strcmp(argv[i], "--omit-pubs")) omit_pubs = true;
        else if (!std::strcmp(argv[i], "--start") && i + 1 < argc) start = argv[++i];
        else if (!std::strcmp(argv[i], "--ticks") && i + 1 < argc) ticks = std::atoi(argv[++i]);
    }
    ProbeHost host;
    host.omit_pubs = omit_pubs;
    if (!host.file_exists(packages + "/Coalesced_INT.bin") &&
        !host.file_exists(packages + "/../Coalesced_INT.bin")) {
        std::fprintf(stderr, "required pose-replay config missing beside packages or in its parent\n");
        return 2;
    }
    ScenarioOptions opt;
    opt.package_dir = packages;
    opt.packages = {"Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse", "AliceGame",
                    "Chapter1_L1_P", "Chapter1_L1_Doctor_Ins"};
    opt.levels = {"Chapter1_L1_P", "Chapter1_L1_Doctor_Ins"};
    // Use the scenario's normal search in packages/ and its parent. An
    // explicit nonexistent packages/Coalesced_INT.bin bypasses that search
    // and silently compares cooked defaults with configured device behavior.
    opt.start = start;
    opt.ticks = ticks;
    opt.dt = 1.0f / 30.0f;
    opt.stream_packages = false;
    opt.release_packages = false;
    opt.continue_on_package_error = false;
    std::string why;
    if (!parse_input_schedule(input, &opt.inputs, &why)) {
        std::fprintf(stderr, "input: %s\n", why.c_str());
        return 2;
    }
    opt.route = route;

    opt.frames.begin = [](const ScenarioFrame&, float* dt) {
        *dt = 1.0f / 30.0f;
        return true;
    };
    opt.frames.end = [](const ScenarioFrame& frame, double) {
        World& world = *frame.world;
        Object* pawn = frame.game ? frame.game->pawn : nullptr;
        Object* pc = frame.game ? frame.game->player_controller : nullptr;
        if (!pawn) return true;
        const Vec3 loc = world.get_vec(pawn, "Location");
        const Rot3 prot = world.get_rot(pawn, "Rotation");
        const Rot3 crot = pc ? world.get_rot(pc, "Rotation") : prot;
        const float eye = world.get_float(pawn, "BaseEyeHeight");
        const Vec3 pivot{loc.x, loc.y, loc.z + (eye > 0.0f ? eye : 64.0f)};
        const float yaw = vita::ue_rotator_to_radians(prot.yaw);
        int min_pitch = int(world.get_float(pawn,"ViewPitchMin"));
        int max_pitch = int(world.get_float(pawn,"ViewPitchMax"));
        if (max_pitch <= min_pitch) { min_pitch=-5488; max_pitch=10977; }
        const float pitch = vita::ue_rotator_to_radians(std::max(min_pitch,std::min(max_pitch,crot.pitch)));
        const Vec3 want = vita::camera_offset_position(pivot, yaw, pitch, 160.0f, 48.0f, 16.0f);
        Vec3 got = want;
        bool hit_any = false;
        SweepHit hit;
        if (CollisionWorld* cw = movement_collision_for(pivot)) {
            if (cw->line_trace(pivot, want, Vec3{0, 0, 0}, &hit)) {
                hit_any = true;
                float t = hit.time - 0.03f;
                if (t < 0.0f) t = 0.0f;
                got = Vec3{pivot.x + (want.x - pivot.x) * t, pivot.y + (want.y - pivot.y) * t,
                           pivot.z + (want.z - pivot.z) * t};
            }
        }
        float closest=20;
        if(frame.game && frame.game->player_camera) {
            float c=world.get_float(frame.game->player_camera,"ClosestCameraThreshold");
            if(c>1) closest=c;
        }
        Vec3 delta{got.x-pivot.x,got.y-pivot.y,got.z-pivot.z};
        float dist=std::sqrt(delta.x*delta.x+delta.y*delta.y+delta.z*delta.z);
        if(dist>1e-3f && dist<closest) {
            float scale=closest/dist;
            got={pivot.x+delta.x*scale,pivot.y+delta.y*scale,pivot.z+delta.z*scale};
        }
        const float f = frame.frame;
        if (f == 0 || f == 29 || f == 59 || f == 79 || f == 89 || f == 119 || f == 149 ||
            f == 199 || f == 259 || f == 299 || f == 319 || f == 899)
            std::printf(
                "camera f%d pawn (%.1f %.1f %.1f) pivot (%.1f %.1f %.1f) want (%.1f %.1f %.1f) "
                "got (%.1f %.1f %.1f)%s%s t %.3f hit (%.1f %.1f %.1f) n (%.2f %.2f %.2f) %s\n",
                int(f), loc.x, loc.y, loc.z, pivot.x, pivot.y, pivot.z, want.x, want.y, want.z,
                got.x, got.y, got.z, hit_any ? " HIT" : "", hit_any ? "" : "",
                double(hit.time), hit.location.x, hit.location.y, hit.location.z,
                double(hit.normal.x), double(hit.normal.y), double(hit.normal.z),
                hit_any ? collision_source_name(hit.source) : "none");
        return true;
    };
    ScenarioStats stats;
    const int rc = run_scenario(host, opt, &stats);
    std::printf("probe result %d, %.2f ms/tick, final (%.2f, %.2f, %.2f) rot (%d, %d, %d)\n", rc,
                stats.ticks_done ? stats.tick_total_ms / stats.ticks_done : 0.0,
                stats.pawn_location.x, stats.pawn_location.y, stats.pawn_location.z,
                stats.pawn_rotation.pitch, stats.pawn_rotation.yaw, stats.pawn_rotation.roll);
    return rc;
}
