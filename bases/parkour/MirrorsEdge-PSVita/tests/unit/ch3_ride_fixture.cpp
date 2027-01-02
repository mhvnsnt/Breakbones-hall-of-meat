// Private-data regression. No level pins, synthetic cuts or forced camera target.
#include "core/game.h"
#include "core/kismet.h"
#include "core/matinee.h"
#include "core/particle_source.h"
#include "core/player.h"
#include "core/scenario.h"
#include "core/streaming.h"
#include "core/world.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace {
using namespace amr;

struct Host final : ScenarioHost {
    int writes = 0;
    bool write_failed = false;
    bool used_nrm = false;

    double now_ms() override {
        return std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    std::unique_ptr<Package> load_package(const std::string& path, bool, std::string* error) override {
        return Package::load_file(path, Package::Mode::kStream, error);
    }
    bool file_exists(const std::string& path) override { return std::ifstream(path).good(); }
    void log(const std::string& line) override {
        if (line.rfind("checkpoint write OK", 0) == 0) ++writes;
        if (line.rfind("checkpoint write FAILED", 0) == 0) write_failed = true;
        if (line.rfind("native retention: ", 0) == 0 && line.find("Chapter3_L1_P.nrm") != std::string::npos)
            used_nrm = true;
        std::cerr << line << '\n';
    }
    void error(const std::string& line) override { std::cerr << line << '\n'; }
};

// Exercise the movie callback without requiring a decoder or real-time playback.
struct Movie final : BinkMovieBackend {
    std::vector<std::string> starts;
    int remaining = 0;
    bool start(const std::string& movie) override {
        starts.push_back(movie);
        remaining = 45;
        return true;
    }
    bool playing() override { return remaining > 0; }
    void stop() override { remaining = 0; }
};

bool after_ride(World& world) {
    auto* stream = streaming_instance();
    if (!stream->level_visible("Chapter3_L1_Thread_01") ||
        !stream->level_visible("Chapter3_L1_Thread_01_S") ||
        stream->level_loaded("Chapter3_L1_Cin_Ride")) return false;
    for (auto* event : world.kismet()->events()) {
        if (event->package && event->package->name() == "Chapter3_L1_Thread_01_S" &&
            names().str(world.get_name(event, "EventName")) == "CP_AfterRide_Done" &&
            apt::property(event, "TriggerCount").as<int32_t>(PropKind::Int) > 0) return true;
    }
    return false;
}

int run(ScenarioOptions& opt) {
    Movie movie;
    Host host;
    opt.bink_backend = &movie;
    opt.levels = {"Chapter3_L1_P"};
    opt.start = "playerstart";
    opt.chapter_arrival = 27;
    opt.retail_extent = true;
    opt.stock_streaming_kismet = true;
    opt.collision_cache_disabled = true;
    opt.ticks = 3600;
    int arrival = -1, active = 0, matched = 0, returned = -1;
    opt.frames.begin = [&](const ScenarioFrame& frame, float*) {
        if (opt.live_pad && frame.player) frame.player->apply_pad(PadSample{});
        if (movie.playing()) --movie.remaining;
        if (!after_ride(*frame.world)) return true;
        arrival = frame.frame;
        return false;
    };
    opt.frames.end = [&](const ScenarioFrame& frame, double) {
        World& world = *frame.world;
        Object* selected = nullptr;
        Vec3 origin{};
        auto view = world.kismet()->matinee()->director_view(origin, &selected);
        auto* camera = frame.player->player_camera();
        auto* actor = apt::property(camera, "ViewTarget").field("Target").object();
        if (view == Matinee::DirectorView::Active) {
            ++active;
            if (!opt.live_pad || !selected || selected != actor) return true;
            const auto rot = world.get_rot(selected, "Rotation");
            PlayerCameraPOV pov;
            if (read_camera_cache(camera, &pov) &&
                pov.location.x == origin.x && pov.location.y == origin.y && pov.location.z == origin.z &&
                pov.rotation.pitch == rot.pitch && pov.rotation.yaw == rot.yaw && pov.rotation.roll == rot.roll &&
                pov.fov == world.get_float(selected, "FOVAngle")) ++matched;
        } else if (active && opt.live_pad && returned < 0 && world.is_live(actor) &&
                   actor == world.get_object(frame.player->controller(), "Pawn")) {
            returned = frame.frame;
        }
        return true;
    };

    ScenarioStats stats;
    const int rc = run_scenario(host, opt, &stats);
    std::cout << "Ride to Thread f" << arrival << " active " << active << " matched " << matched
              << " returned f" << returned << " saves " << host.writes << " movies " << movie.starts.size()
              << " stream failures " << stats.stream_failed << " script error groups " << stats.script_error_groups
              << " nrm " << host.used_nrm << " rc " << rc << '\n';
    return rc || stats.stream_failed || stats.script_error_groups || host.write_failed || host.writes != 2 ||
           host.used_nrm != opt.release_packages || movie.starts != std::vector<std::string>{"C3_312"} ||
           arrival != 3253 || active != 3237 || (opt.live_pad && (active != matched || returned != 3245));
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 6 || (std::string(argv[3]) != "retained" && std::string(argv[3]) != "nrm1") ||
        (std::string(argv[4]) != "live" && std::string(argv[4]) != "headless")) {
        std::cerr << "usage: amr_ch3_ride_fixture packages coalesced retained|nrm1 live|headless new-save-dir\n";
        return 2;
    }
    ScenarioOptions opt;
    opt.package_dir = argv[1];
    opt.coalesced = argv[2];
    opt.release_packages = std::string(argv[3]) == "nrm1";
    opt.live_pad = std::string(argv[4]) == "live";
    opt.save_dir = argv[5];
    std::error_code ec;
    if (!std::filesystem::create_directory(opt.save_dir, ec)) {
        std::cerr << "A new private save directory is required\n";
        return 2;
    }
    return run(opt);
}
