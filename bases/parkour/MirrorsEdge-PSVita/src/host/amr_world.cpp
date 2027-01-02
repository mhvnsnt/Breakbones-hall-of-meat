// Host probe for the engine world. It parses the command line, prints through
// stdout and gives the shared scenario (src/core/scenario.h) the host's file
// and clock services: the load, link, instantiate, config, level, game-startup
// and tick sequence itself lives in Scenario and is the same code the Vita app
// runs.
//
//   amr_world <dir> [--ticks N] [--dt S] [--level Pkg]... [--errors N]
//             [--input "axis:first-last[:value],..." | --input-file FILE] [--every N]
//             [--route NAME] [--start checkpoint|playerstart|w1_combat_checkpoint|w1_blade_approach] [--coalesced FILE]
//             [--kismet-trace] [--release-packages] [--native-retention FILE] [--particle-cook DIR] [--particle-life 0|1]
//             [--particle-trace FILE] [--memory] [--profile]
//             [--collision-cache FILE] [--collision-cache-verify] [--cook-collision FILE]
//             [--audio-thread 0|1] [--audio-activation-audit FILE] [--actor-paths SUBSTR]
//             [--anim-trace DIR] [--anim-every N] [--anim-poses F,F,...]
//             [--anim-slide FILE] [--anim-inplace] [--anim-legacy-rate]
//             [--combat-visual COOKED_COMBAT_DIR]
//             [--meeting-visual STAGE_DIR]
//             [--level-collision [0|1|2]] [--collision-hash-pipeline] [--vm-fastpath 0|1|check] [--touch-broadphase 0|1|check] [--exclusive-profile] [--script-profile FILE] [--tick-csv FILE] [--state-hash FILE] [--async-load|--async-load2] [--begin-route original|legacy]
//             [--vm-log-lines N] [--kismet-trace-from N] [--natives-csv FILE]
//
// The local player is created between Login and PostLogin (player.h); every
// frame the raw input axes are written on its PlayerInput, the world's actor
// ticks run, then PlayerTick. --input drives the raw axes ("forward" is
// aBaseY, "turn" aTurn, ...) over inclusive frame ranges; --every prints the
// pawn pose every N frames.
//
// Default levels: Chapter1_L1_P (persistent, holds WorldInfo) and
// Chapter1_L1_Doctor_Ins (the orphanage hallway). Without --coalesced the tool
// looks for Coalesced_INT.bin in the packages directory and its parent.
#include "audio_activation_audit.h"
#include <algorithm>
#include <map>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <sstream>
#include "core/player.h"
#include "core/world.h"
#include <memory>
#include <map>
#include <set>
#include <string>
#include <vector>

#ifdef __APPLE__
#include <malloc/malloc.h>
#endif

#include "core/animtree.h"
#include "core/game.h"
#include "core/audio_runtime.h"
#include "core/package.h"
#include "core/perf.h"
#include "world_state_hash.h"
#include "vita/skin_workers.h"
#include "core/props.h"
#include "core/scenario.h"
#include "core/script_profile.h"
#include "core/skelmesh.h"
#include "core/streaming.h"
#include "vita/npc_file.h"
#include "vita/combat_visual.h"
#include "vita/w1_meeting.h"
#include "vita/pad_ui.h"
#include "core/kismet.h"

#include "heap_probe.h"

using namespace amr;
using amr::vita::npc_level_of;

namespace {

class HostPlatform : public ScenarioHost {
public:
    // --memory: print the per-phase allocator sample and the memory report the
    // scenario fills. Off by default so the probe's output is unchanged.
    bool print_memory = false;
    unsigned long long peak_used = 0;

    double now_ms() override {
        using clock = std::chrono::steady_clock;
        static const clock::time_point origin = clock::now();
        return std::chrono::duration<double, std::milli>(clock::now() - origin).count();
    }

    // Allocator bytes in use on the host (sum of the malloc zones). The Vita
    // reports newlib's mallinfo instead; the numbers are comparable as
    // "bytes handed out", not as a claim about the console.
    HeapSample heap() override {
#ifdef __APPLE__
        malloc_statistics_t s{};
        malloc_zone_statistics(nullptr, &s);
        HeapSample h;
        h.valid = true;
        h.used = static_cast<unsigned long long>(s.size_in_use);
        h.arena = static_cast<unsigned long long>(s.size_allocated);
        h.free = h.arena >= h.used ? h.arena-h.used : 0;
        if (h.used > peak_used) peak_used = h.used;
        return h;
#else
        return HeapSample{};
#endif
    }

    void phase_done(const char* name, double ms, const HeapSample& h) override {
        if (!print_memory) return;
        std::printf("phase %-13s %9.1f ms, heap used %llu B reserved %llu B slack %llu B\n", name, ms,
                    h.valid ? h.used : 0ull, h.valid ? h.arena : 0ull, h.valid ? h.free : 0ull);
    }

    std::unique_ptr<Package> load_package(const std::string& path, bool stream,
                                          std::string* error) override {
        return stream ? Package::load_file(path, Package::Mode::kStream, error)
                      : Package::load_file(path, error);
    }

    bool file_exists(const std::string& path) override {
        if (std::FILE* f = std::fopen(path.c_str(), "rb")) {
            std::fclose(f);
            return true;
        }
        return false;
    }

    void log(const std::string& line) override {
        std::fwrite(line.data(), 1, line.size(), stdout);
        std::fputc('\n', stdout);
    }

    void error(const std::string& text) override {
        std::fprintf(stderr, "%s\n", text.c_str());
    }
};

// Writes the component-space skinned vertices amr_skel --obj re-renders. The
// vertex order is the mesh's, so amr_skel reuses its indices/sections.
bool write_pose_obj(const std::string& path, const std::vector<SkelVertex>& vertices) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    std::fprintf(f, "# amr_world anim trace, UE units (Z up), component space\n");
    for (const SkelVertex& v : vertices)
        std::fprintf(f, "v %.5f %.5f %.5f\n", double(v.pos.x), double(v.pos.y), double(v.pos.z));
    for (const SkelVertex& v : vertices)
        std::fprintf(f, "vt %.6f %.6f\n", double(v.u), double(1.0f - v.v));
    for (const SkelVertex& v : vertices)
        std::fprintf(f, "vn %.5f %.5f %.5f\n", double(v.normal.x), double(v.normal.y),
                     double(v.normal.z));
    std::fclose(f);
    return true;
}

// Movement-state names for the slide CSV (the core's copy is private).
const char* slide_move_name(int state) {
    static const char* names[] = {"Idle", "Walk", "Run", "Sprint",
                                  "Rotate", "Brake", "CommLink", "Swim"};
    if (state >= 0 && state < 8) return names[state];
    return "?";
}

bool parse_frames(const std::string& text, std::set<int>* out) {
    size_t at = 0;
    while (at < text.size()) {
        size_t comma = text.find(',', at);
        std::string item = text.substr(at, comma == std::string::npos ? std::string::npos : comma - at);
        at = comma == std::string::npos ? text.size() : comma + 1;
        if (item.empty()) continue;
        out->insert(std::stoi(item));
    }
    return !out->empty();
}

// Same rows the Vita app logs when run.cfg has `profile 1`, on stdout, plus a
// per-tick figure over the run's tick count. Host only.
void print_perf_report(int ticks) {
    std::printf("profile categories: category ms per-tick ms calls\n");
    for (int c = 0; c < perf::kCategoryCount; ++c) {
        const perf::Row& r = perf::rows[c];
        if (!r.calls) continue;
        const double ms = double(r.us) / 1000.0;
        std::printf("profile %-18s %9.2f %8.3f %10llu calls\n", perf::name(perf::Category(c)), ms,
                    ticks > 0 ? ms / ticks : 0.0, static_cast<unsigned long long>(r.calls));
    }
    std::vector<const perf::NativeRow*> sorted;
    for (const perf::NativeRow& r : perf::natives) sorted.push_back(&r);
    std::sort(sorted.begin(), sorted.end(),
              [](const perf::NativeRow* a, const perf::NativeRow* b) { return a->us > b->us; });
    std::printf("profile natives (exclusive): ms per-call us calls path\n");
    const size_t shown = std::min<size_t>(sorted.size(), 25);
    for (size_t i = 0; i < shown; ++i) {
        const perf::NativeRow& r = *sorted[i];
        std::printf("profile native %9.2f %10.1f %9llu %s\n", double(r.us) / 1000.0,
                    r.calls ? double(r.us) / double(r.calls) : 0.0,
                    static_cast<unsigned long long>(r.calls), r.path.c_str());
    }
    if (sorted.size() > shown)
        std::printf("profile %zu more natives below %llu us\n", sorted.size() - shown,
                    static_cast<unsigned long long>(sorted[shown]->us));
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr,
                     "usage: %s <dir> [--ticks N] [--dt S] [--level Pkg]... [--errors N] "
                     "[--input A:F-L[:V],... | --input-file FILE] [--pad-script FILE [--pad-ui]] [--pad-trace] [--every N] [--coalesced FILE] "
                     "[--save-dir DIR] [--load-checkpoint|--resume-checkpoint-tape] "
                     "[--start checkpoint|playerstart|w1_combat_checkpoint|w1_blade_approach] [--retail-extent] "
                     "[--stream-view X,Y,Z] [--audio-thread 0|1] [--audio-activation-audit FILE] "
                     "[--anim-trace DIR] [--anim-every N] [--anim-poses F,F,...] "
                     "[--anim-slide FILE] [--anim-inplace] [--anim-legacy-rate] "
                     "[--vm-fastpath 0|1|check] [--touch-broadphase 0|1|check] [--exclusive-profile] [--script-profile FILE] [--tick-csv FILE] [--state-hash FILE] [--async-load|--async-load2] [--begin-route original|legacy] "
                     "[--level-collision [0|1|2]] [--collision-hash-pipeline] "
                     "[--vm-log-lines N] [--kismet-trace-from N] [--natives-csv FILE] "
                     "[--chapter-arrival INDEX] [--follow-chapter-travel]\n",
                     argv[0]);
        return 2;
    }
    ScenarioOptions opt;
    int level_collision_mode = -1;
    opt.package_dir = argv[1];
    opt.ticks = 90;
    opt.dt = 1.f / 30.f;
    opt.max_errors = 40;
    int every = 0;
    size_t vm_log_lines = 60;
    bool vm_log_distinct = false;
    bool kismet_trace = false;
    bool memory = false;
    bool profile = false;
    unsigned particle_workers = 1;
    std::string state_hash_file, tick_csv_file, script_profile_file, natives_csv_file;
    std::string input_text, input_file;
    bool inline_input = false;
    std::string pad_script;
    std::string audio_activation_audit;
    std::string combat_visual_dir;
    std::string meeting_dir;
    std::vector<std::string> actor_paths;
    bool pad_trace = false;
    bool pad_ui = false;
    std::string anim_trace_dir;
    int anim_every = 10;
    std::set<int> anim_pose_frames;
    std::string anim_poses = "20,55,100";
    std::string audio_wav;
    std::string audio_test;
    bool audio_trace = false;
    bool audio_timing = true;
    bool audio_thread = false;
    bool audio_levels = false;
    bool audio_listener_override = false;
    Vec3 audio_listener{0,0,0};
    bool audio_request = false;
    bool no_audio = false;
    bool alice_tree_proof = false;
    std::string anim_slide;
    bool anim_inplace = false;
    bool anim_legacy_rate = false;
    for (int i = 2; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--combat-visual") && i + 1 < argc) combat_visual_dir = argv[++i];
        else if (!std::strcmp(argv[i], "--meeting-visual") && i + 1 < argc) meeting_dir = argv[++i];
        else if (!std::strcmp(argv[i], "--ticks") && i + 1 < argc) opt.ticks = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--dt") && i + 1 < argc) {
            // Same grammar as run.cfg `dt`: "1/30" is the exact float the
            // Vita uses. atof() read it as 1.0 and silently ran 1 s ticks.
            const char* text = argv[++i];
            const char* slash = std::strchr(text, '/');
            char* end = nullptr;
            float dt = std::strtof(text, &end);
            if (slash && end == slash) {
                const float den = std::strtof(slash + 1, &end);
                dt = den > 0.f ? dt / den : 0.f;
            }
            if (!end || *end || !(dt > 0.f)) {
                std::fprintf(stderr, "--dt: expected a positive number or fraction, got '%s'\n",
                             text);
                return 2;
            }
            opt.dt = dt;
        }
        else if (!std::strcmp(argv[i], "--level") && i + 1 < argc) opt.levels.push_back(argv[++i]);
        else if (!std::strcmp(argv[i], "--errors") && i + 1 < argc) opt.max_errors = std::stoul(argv[++i]);
        else if (!std::strcmp(argv[i], "--every") && i + 1 < argc) every = std::atoi(argv[++i]);
        // How many VM log lines the summary prints. Asking for the option also
        // drops repeated text in the sample, so late notes still appear.
        else if (!std::strcmp(argv[i], "--vm-log-lines") && i + 1 < argc) {
            const long long lines = std::atoll(argv[++i]);
            if (lines < 0) {
                std::fprintf(stderr, "--vm-log-lines needs a count of 0 or more\n");
                return 2;
            }
            vm_log_lines = static_cast<size_t>(lines);
            vm_log_distinct = true;
        }
        else if (!std::strcmp(argv[i], "--pad-script") && i + 1 < argc) pad_script = argv[++i];
        else if (!std::strcmp(argv[i], "--pad-trace")) pad_trace = true;
        else if (!std::strcmp(argv[i], "--pad-ui")) pad_ui = true;
        else if (!std::strcmp(argv[i], "--input") && i + 1 < argc) {
            input_text = argv[++i];
            inline_input = true;
        }
        else if (!std::strcmp(argv[i], "--input-file")) {
            if (i + 1 == argc || !argv[i + 1][0]) {
                std::fprintf(stderr, "--input-file requires a path\n");
                return 2;
            }
            input_file = argv[++i];
        }
        else if (!std::strcmp(argv[i], "--route") && i + 1 < argc) opt.route = argv[++i];
        else if (!std::strcmp(argv[i], "--save-dir") && i + 1 < argc) opt.save_dir = argv[++i];
        else if (!std::strcmp(argv[i], "--load-checkpoint")) opt.load_checkpoint = true;
        else if (!std::strcmp(argv[i], "--resume-checkpoint-tape")) {
            opt.load_checkpoint = true;
            opt.resume_checkpoint_tape = true;
        }
        else if (!std::strcmp(argv[i], "--start") && i + 1 < argc) opt.start = argv[++i];
        else if (!std::strcmp(argv[i], "--coalesced") && i + 1 < argc) opt.coalesced = argv[++i];
        else if (!std::strcmp(argv[i], "--tutorial-standin")) opt.tutorial_standin = true;
        else if (!std::strcmp(argv[i], "--kismet-trace")) kismet_trace = true;
        else if (!std::strcmp(argv[i], "--native-retention") && i + 1 < argc) opt.native_retention_file = argv[++i];
        else if (!std::strcmp(argv[i], "--kismet-trace-from") && i + 1 < argc) {
            kismet_trace = true;
            opt.kismet_trace_from = std::max(0, std::atoi(argv[++i]));
        }
        else if (!std::strcmp(argv[i], "--release-packages")) opt.release_packages = true;
        else if (!std::strcmp(argv[i], "--particle-life") && i + 1 < argc) {
            const std::string v = argv[++i];
            if (v != "0" && v != "1") { std::fprintf(stderr, "--particle-life expects 0 or 1\n"); return 2; }
            opt.particle_life = v == "1";
        }
        else if (!std::strcmp(argv[i], "--particle-vis") && i + 1 < argc) {
            const std::string v = argv[++i];
            if (v != "0" && v != "1" && v != "2") return 2;
            opt.particle_vis = std::stoi(v);
        }
        else if (!std::strcmp(argv[i], "--particle-blade-probe")) opt.particle_blade_probe = true;
        else if (!std::strcmp(argv[i], "--particle-vis-workers") && i + 1 < argc) {
            const std::string v = argv[++i];
            if (v != "0" && v != "1" && v != "2") return 2;
            particle_workers = unsigned(std::stoi(v));
        }
        else if (!std::strcmp(argv[i], "--particle-trace") && i + 1 < argc) opt.particle_trace = argv[++i];
        else if (!std::strcmp(argv[i], "--particle-cook") && i + 1 < argc) {
            opt.particle_cook = true;
            opt.particle_cook_dir = argv[++i];
        }
        else if (!std::strcmp(argv[i], "--memory")) memory = true;
        else if (!std::strcmp(argv[i], "--collision-cache") && i + 1 < argc)
            opt.collision_cache_file = argv[++i];
        else if (!std::strcmp(argv[i], "--cook-collision") && i + 1 < argc)
            opt.collision_cook_file = argv[++i];
        else if (!std::strcmp(argv[i], "--begin-route") && i+1 < argc) {
            opt.begin_route = argv[++i];
            if (opt.begin_route != "original" && opt.begin_route != "legacy") {
                std::fprintf(stderr, "--begin-route expects original or legacy\n"); return 2;
            }
        }
        else if (!std::strcmp(argv[i], "--load-bundle")) opt.load_bundle=true;
        else if (!std::strcmp(argv[i], "--retail-extent")) opt.retail_extent = true;
        else if (!std::strcmp(argv[i], "--stock-streaming-kismet")) opt.stock_streaming_kismet = true;
        else if (!std::strcmp(argv[i], "--follow-chapter-travel")) opt.follow_chapter_travel = true;
        else if (!std::strcmp(argv[i], "--chapter-arrival") && i + 1 < argc) {
            char* end = nullptr;
            const long index = std::strtol(argv[++i], &end, 10);
            if (!end || end == argv[i] || *end || index < 0 || index > 255) {
                std::fprintf(stderr, "--chapter-arrival: expected chapter index 0..255\n");
                return 2;
            }
            opt.chapter_arrival = static_cast<int>(index);
        }
        else if (!std::strcmp(argv[i], "--async-load")) opt.async_load=1;
        else if (!std::strcmp(argv[i], "--async-load2")) opt.async_load=2;
        else if (!std::strcmp(argv[i], "--collision-hash-pipeline")) opt.collision_hash_pipeline=true;
        else if (!std::strcmp(argv[i], "--collision-source") && i+1<argc) {
            const std::string source=argv[++i];
            if(source!="legacy" && source!="cooked_flags") {std::fprintf(stderr,"invalid collision source\n"); return 2;}
            opt.collision_cooked_flags=source=="cooked_flags";
        }
        else if (!std::strcmp(argv[i], "--level-collision")) {
            level_collision_mode = 1;
            if (i + 1 < argc && std::strncmp(argv[i+1], "--", 2) != 0) {
                const char* mode = argv[++i];
                if (std::strlen(mode) != 1 || mode[0] < '0' || mode[0] > '2') {
                    std::fprintf(stderr, "--level-collision expects 0, 1 or 2 (got %s)\n", mode);
                    return 2;
                }
                level_collision_mode = mode[0] - '0';
            }
        }
        else if (!std::strcmp(argv[i], "--level-collision-cache") && i+1<argc) {opt.level_collision=1;opt.level_collision_cache_dir=argv[++i];}
        else if (!std::strcmp(argv[i], "--cook-level-collision") && i+1<argc) {opt.level_collision=1;opt.level_collision_cook_dir=argv[++i];}
        else if (!std::strcmp(argv[i], "--stream-request") && i+1<argc) opt.stream_request=argv[++i];
        else if (!std::strcmp(argv[i], "--collision-cache-verify")) opt.collision_cache_verify = true;
        else if (!std::strcmp(argv[i], "--no-collision-cache")) opt.collision_cache_disabled = true;
        else if (!std::strcmp(argv[i], "--stream-view") && i + 1 < argc) {
            const char* text = argv[++i];
            float x = 0, y = 0, z = 0;
            if (std::sscanf(text, "%f,%f,%f", &x, &y, &z) != 3) {
                std::fprintf(stderr, "--stream-view: expected X,Y,Z\n");
                return 2;
            }
            opt.have_stream_view = true;
            opt.stream_view = Vec3{x, y, z};
        }
        else if (!std::strcmp(argv[i], "--profile")) profile = true;
        else if (!std::strcmp(argv[i], "--stream-probe") && i + 1 < argc) opt.stream_probe = argv[++i];
        else if (!std::strcmp(argv[i], "--state-hash") && i + 1 < argc) state_hash_file = argv[++i];
        else if (!std::strcmp(argv[i], "--tick-csv") && i + 1 < argc) tick_csv_file = argv[++i];
        else if (std::string_view(argv[i]) == "--vm-fastpath" ||
                 std::string_view(argv[i]).substr(0, 14) == "--vm-fastpath=") {
            const std::string_view arg = argv[i];
            constexpr std::string_view prefix = "--vm-fastpath=";
            const auto value = arg.size() >= prefix.size() ? arg.substr(prefix.size()) :
                               (i + 1 < argc ? argv[++i] : "");
            if (!parse_vm_fastpath(value, opt.vm_fastpath)) {
                std::fprintf(stderr, "--vm-fastpath expects 0, 1 or check\n");
                return 2;
            }
        }
        else if (!std::strcmp(argv[i], "--touch-broadphase")) {
            if (i + 1 >= argc || !parse_touch_broadphase(argv[++i], opt.touch_broadphase)) {
                std::fprintf(stderr, "--touch-broadphase expects 0, 1 or check\n");
                return 2;
            }
        }
        else if (!std::strcmp(argv[i], "--script-profile") && i + 1 < argc) script_profile_file = argv[++i];
        // Every native the run called, with call count and exclusive time; turns profiling on.
        else if (!std::strcmp(argv[i], "--natives-csv") && i + 1 < argc) natives_csv_file = argv[++i];
        else if (!std::strcmp(argv[i], "--exclusive-profile")) perf::exclusive_on = true;
        else if (!std::strcmp(argv[i], "--anim-trace") && i + 1 < argc) anim_trace_dir = argv[++i];
        else if (!std::strcmp(argv[i], "--anim-every") && i + 1 < argc) anim_every = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--anim-poses") && i + 1 < argc) anim_poses = argv[++i];
        else if (!std::strcmp(argv[i], "--anim-slide") && i + 1 < argc) anim_slide = argv[++i];
        else if (!std::strcmp(argv[i], "--anim-inplace")) anim_inplace = true;
        else if (!std::strcmp(argv[i], "--anim-legacy-rate")) anim_legacy_rate = true;
        else if (!std::strcmp(argv[i], "--root-profile")) opt.root_profile = true;
        else if (!std::strcmp(argv[i], "--pawn-bit-hash")) opt.pawn_bit_hash = true;
        else if (!std::strcmp(argv[i], "--no-startup-profile")) opt.startup_profile = false;
        else if (!std::strcmp(argv[i], "--no-audio-timing")) audio_timing = false;
        else if (!std::strcmp(argv[i], "--audio-trace")) audio_trace = true;
        else if (!std::strcmp(argv[i], "--audio-thread")) {
            if (++i == argc || (std::strcmp(argv[i], "0") && std::strcmp(argv[i], "1"))) {
                std::fprintf(stderr, "--audio-thread expects 0 or 1\n");
                return 2;
            }
            audio_thread = argv[i][0] == '1';
        }
        else if (!std::strcmp(argv[i], "--actor-paths") && i + 1 < argc)
            actor_paths.push_back(argv[++i]);
        else if (!std::strcmp(argv[i], "--audio-activation-audit") && i + 1 < argc)
            audio_activation_audit = argv[++i];
        else if (!std::strcmp(argv[i], "--audio-levels")) audio_trace = audio_levels = true;
        else if (!std::strcmp(argv[i], "--audio-listener") && i + 3 < argc) {
            audio_listener_override = true;
            audio_listener.x = std::stof(argv[++i]);
            audio_listener.y = std::stof(argv[++i]);
            audio_listener.z = std::stof(argv[++i]);
        }
        else if (!std::strcmp(argv[i], "--audio-wav") && i + 1 < argc) audio_wav = argv[++i];
        else if (!std::strcmp(argv[i], "--audio-test") && i + 1 < argc) audio_test = argv[++i];
        else if (!std::strcmp(argv[i], "--audio-request")) audio_request = true;
        else if (!std::strcmp(argv[i], "--alice-tree-proof")) alice_tree_proof = true;
        else if (!std::strcmp(argv[i], "--no-audio")) no_audio = true;
    }
    if (level_collision_mode >= 0) opt.level_collision = unsigned(level_collision_mode);
    opt.every = every;
    opt.vm_log_lines = vm_log_lines;
    opt.vm_log_distinct = vm_log_distinct;
    opt.kismet_trace = kismet_trace;
    opt.memory_report = memory;
    if (!input_file.empty()) {
        if (inline_input) {
            std::fprintf(stderr, "--input-file cannot be combined with --input\n");
            return 2;
        }
        // A tape has the same comma-separated grammar as --input. Read it
        // from disk so long replays are not limited by the argv size.
        std::ifstream file(input_file, std::ios::binary);
        std::ostringstream text;
        text << file.rdbuf();
        if (!file || !text) {
            std::fprintf(stderr, "--input-file %s: cannot read a tape\n", input_file.c_str());
            return 2;
        }
        input_text = text.str();
        const auto first = input_text.find_first_not_of(" \t\r\n");
        const auto last = input_text.find_last_not_of(" \t\r\n");
        if (first == std::string::npos) {
            std::fprintf(stderr, "--input-file %s: empty tape\n", input_file.c_str());
            return 2;
        }
        input_text = input_text.substr(first, last - first + 1);
    }
    if (!input_text.empty()) {
        std::string why;
        bool ok = false;
        try {
            ok = parse_input_schedule(input_text, &opt.inputs, &why);
        } catch (const std::exception& e) {
            why = e.what();
        }
        if (!ok) {
            std::fprintf(stderr, "%s: %s\n", input_file.empty() ? "--input" : "--input-file", why.c_str());
            return 2;
        }
    }

    std::vector<PadSample> pads;
    if (pad_ui && pad_script.empty()) {
        std::fprintf(stderr, "--pad-ui needs --pad-script\n");
        return 2;
    }
    if (!pad_script.empty()) {
        if (!input_text.empty() || !opt.route.empty()) {
            std::fprintf(stderr, "--pad-script cannot be combined with --input, --input-file, or --route\n");
            return 2;
        }
        std::ifstream file(pad_script);
        std::ostringstream text;
        text << file.rdbuf();
        std::string why;
        if (!file || !parse_pad_script(text.str(), &pads, &why)) {
            std::fprintf(stderr, "--pad-script %s: %s\n", pad_script.c_str(), why.c_str());
            return 2;
        }
        opt.ticks = int(pads.size());
        opt.inputs.clear();
        opt.live_pad = true;
        if (pad_ui) {
            opt.frames.ui_input = [&](const ScenarioFrame& frame) {
                const auto& p = pads[size_t(frame.frame)];
                frame.world->ui().set_buttons(vita::pad_ui_buttons(
                    p.buttons, p.lx, p.ly, p.rx, p.ry, false));
                return true;
            };
        }
        opt.frames.begin = [&](const ScenarioFrame& frame, float* dt) {
            const auto& pad = pads[size_t(frame.frame)];
            *dt = pad.dt;
            if (!pad_ui || frame.gameplay_tick) frame.player->apply_pad(pad);
            else frame.player->apply_live_keys(pad.buttons, false);
            return true;
        };
        opt.frames.end = [&](const ScenarioFrame& frame, double) {
            // All rows with --pad-trace; once per simulated second otherwise.
            static double next = 0;
            if (pad_trace || frame.world->time() >= next) {
                std::puts(frame.player->pad_diagnostic(frame.frame, pads[size_t(frame.frame)]).c_str());
                next = frame.world->time() + 1.;
            }
            return true;
        };
    }

    std::set<int> pose_frames;
    if (!parse_frames(anim_poses, &pose_frames)) pose_frames = {20, 55, 100};
    animtree_set_trace_in_place(anim_inplace);
    animtree_set_speed_rate(!anim_legacy_rate);
    // The observer must visit every frame: the slide CSV and the --anim-poses
    // export both need it. --anim-every only throttles the printed line.
    const int observer_every = 1;
    std::vector<float> slide_ratios;
    size_t slide_frames = 0, slide_moving = 0;
    std::set<std::string> slide_clips;
    std::FILE* slide_file = nullptr;
    if (!anim_slide.empty()) {
        slide_file = std::fopen(anim_slide.c_str(), "wb");
        if (!slide_file) {
            std::fprintf(stderr, "cannot write %s\n", anim_slide.c_str());
            return 2;
        }
        std::fputs("frame,time_ms,move,speed,sequence,weight_pm,rate,clip_speed,foot_speed,"
                   "slide_ratio\n", slide_file);
    }
    if (!anim_trace_dir.empty() || !anim_slide.empty()) {
        std::error_code ec;
        if (!anim_trace_dir.empty()) std::filesystem::create_directories(anim_trace_dir, ec);
        animtree_set_trace_options(!anim_trace_dir.empty(), observer_every);
        animtree_set_frame_observer([anim_trace_dir, anim_every, pose_frames, slide_file,
                                     &slide_ratios, &slide_frames, &slide_moving,
                                     &slide_clips](const AnimFrameTrace& t) {
            if (!anim_trace_dir.empty() && anim_every > 0 && t.frame % anim_every == 0)
                std::printf("%s\n", animtree_trace_line(t).c_str());
            if (!anim_trace_dir.empty() && pose_frames.count(t.frame) && !t.vertices.empty()) {
                char name[64];
                std::snprintf(name, sizeof name, "/pose_f%03d.obj", t.frame);
                write_pose_obj(anim_trace_dir + name, t.vertices);
            }
            if (!slide_file) return;
            const AnimLeaf* dominant = nullptr;
            float foot = 0.0f, wsum = 0.0f;
            for (const AnimLeaf& leaf : t.leaves) {
                if (leaf.clip_speed <= 1.0f || leaf.weight <= 0.0f) continue;
                foot += leaf.foot_speed * leaf.weight;
                wsum += leaf.weight;
                if (!dominant || leaf.weight > dominant->weight) dominant = &leaf;
            }
            const bool moving = t.speed > 20.0f && dominant && wsum > 1e-4f && foot > 1e-3f;
            const float measured = wsum > 1e-4f ? foot / wsum : 0.0f;
            const float ratio = moving ? t.speed / measured : 0.0f;
            ++slide_frames;
            if (moving) {
                ++slide_moving;
                slide_ratios.push_back(ratio);
                slide_clips.insert(dominant->sequence);
            }
            std::fprintf(slide_file,
                         "%d,%.1f,%s,%.2f,%s,%d,%.4f,%.2f,%.2f,%.4f\n", t.frame,
                         double(t.time * 1000.0f), slide_move_name(t.movement_state),
                         double(t.speed), dominant ? dominant->sequence.c_str() : "none",
                         dominant ? int(dominant->weight * 1000.0f + 0.5f) : 0,
                         dominant ? double(dominant->rate) : 0.0,
                         dominant ? double(dominant->clip_speed) : 0.0, double(measured),
                         double(ratio));
        });
    }

    if (!actor_paths.empty()) {
        // Print the live actors whose path or skeletal mesh name contains the
        // filter, at frame 2 (after the level and game startup). This is the
        // same lookup the Vita NPC path does with npc.manifest rows.
        const auto previous = opt.frames.end;
        opt.frames.end = [&, previous](const ScenarioFrame& f, double ms) {
            if (f.frame == 120 && f.world) {
                World& world = *f.world;
                int matches = 0;
                for (Object* a : world.actors()) {
                    if (!a) continue;
                    Property* p = world.prop_of(a, "SkeletalMeshComponent");
                    Object* comp = nullptr;
                    if (p && (p->pk == PropKind::Component || p->pk == PropKind::Object))
                        std::memcpy(&comp, a->props + p->offset, sizeof comp);
                    if (!comp) continue;
                    Property* mp = world.prop_of(comp, "SkeletalMesh");
                    Object* mesh = nullptr;
                    if (mp && (mp->pk == PropKind::Component || mp->pk == PropKind::Object))
                        std::memcpy(&mesh, comp->props + mp->offset, sizeof mesh);
                    const std::string mesh_path = mesh ? mesh->path() : std::string("None");
                    bool hit = false;
                    for (const std::string& f2 : actor_paths) {
                        if (a->path().find(f2) != std::string::npos ||
                            mesh_path.find(f2) != std::string::npos) hit = true;
                    }
                    if (!hit) continue;
                    const Vec3 loc = world.get_vec(a, "Location");
                    const Rot3 rot = world.get_rot(a, "Rotation");
                    std::printf("actor %s | mesh %s | loc (%.2f %.2f %.2f) yaw %d "
                                "scale %.3f hidden %d/%d | level %s\n",
                                a->path().c_str(), mesh_path.c_str(), double(loc.x),
                                double(loc.y), double(loc.z), rot.yaw,
                                double(world.get_float(a, "DrawScale")),
                                world.get_bool(a, "bHidden") ? 1 : 0,
                                world.get_bool(a, "bHiddenGame") ? 1 : 0,
                                npc_level_of(a->path()).c_str());
                    ++matches;
                }
                std::printf("actor-paths: %d matches at frame %d\n", matches, f.frame);
            }
            return !previous || previous(f, ms);
        };
    }

    std::unique_ptr<AudioActivationAudit> activation_audit;
    if (!audio_activation_audit.empty()) {
        activation_audit = std::make_unique<AudioActivationAudit>(audio_activation_audit);
        if (!activation_audit->good()) {
            std::fprintf(stderr, "cannot write activation audit\n");
            return 2;
        }
        const auto previous = opt.frames.end;
        opt.frames.end = [&, previous](const ScenarioFrame& f, double ms) {
            activation_audit->observe(f);
            return !previous || previous(f, ms);
        };
    }

    int proof_animtree = 0, proof_van = 0;
    int proof_in_london = -1, proof_arch = -1;
    std::string proof_mesh;
    if (alice_tree_proof) {
        const auto previous = opt.frames.end;
        opt.frames.end = [&, previous](const ScenarioFrame& f, double ms) {
            Object* pawn = f.game ? f.game->pawn : nullptr;
            Object* component = nullptr;
            if (pawn && f.world) {
                Property* mp = f.world->prop_of(pawn, "Mesh");
                if (mp && (mp->pk == PropKind::Component || mp->pk == PropKind::Object) &&
                    pawn->props)
                    std::memcpy(&component, pawn->props + mp->offset, sizeof component);
                proof_in_london = f.world->get_bool(pawn, "bInLondon") ? 1 : 0;
                if (f.game && f.game->game)
                    proof_arch = int(f.world->get_byte(f.game->game, "AliceArcheTypeID"));
            }
            AnimTreeRuntime* tree =
                component && f.world ? animtree_runtime(*f.world, component) : nullptr;
            std::vector<BoneXform> pose;
            if (tree && tree->valid() && tree->mesh()) {
                proof_mesh = tree->mesh()->name;
                if (tree->render_bones(&pose, true)) ++proof_animtree;
                else ++proof_van;
            } else {
                ++proof_van;
            }
            return !previous || previous(f, ms);
        };
    }

    std::unique_ptr<std::FILE, decltype(&std::fclose)> state_file(nullptr, &std::fclose);
    const bool ui_state_audit = std::getenv("AMR_UI_STATE_AUDIT") != nullptr;
    if (!state_hash_file.empty()) {
        state_file.reset(std::fopen(state_hash_file.c_str(), "w"));
        if (!state_file) { std::perror("state hash"); return 2; }
        const auto previous = opt.frames.end;
        opt.frames.end = [&, previous](const ScenarioFrame& f, double ms) {
            if (f.world) {
                uint64_t before_ui = 0;
                const uint64_t state = WorldStateHash{}.world(*f.world, ui_state_audit ? &before_ui : nullptr);
                std::fprintf(state_file.get(), "%d %016llx\n", f.frame + 1,
                             static_cast<unsigned long long>(state));
                if (ui_state_audit) {
                    const auto& ui = f.world->ui().runtime();
                    std::printf("ui-state %d %016llx %llu %016llx\n", f.frame + 1,
                                static_cast<unsigned long long>(before_ui),
                                static_cast<unsigned long long>(ui.event_count()),
                                static_cast<unsigned long long>(ui.event_digest()));
                }
            }
            return !previous || previous(f, ms);
        };
    }
    // Opt-in render observer using the same binding and skin worker as Vita.
    // Default headless runs don't touch the combat library or its observers.
    vita::CombatVisuals combat;
    vita::CombatFrame combat_frame;
    std::vector<vita::AliceMesh> combat_meshes;
    std::vector<vita::AliceDrawVertex> combat_vertices;
    std::set<std::string> combat_previous;
    if (!combat_visual_dir.empty()) {
        std::string error;
        std::vector<vita::NpcEntry> entries;
        if (!vita::read_npc_manifest(combat_visual_dir + "/npc.manifest", &entries, &error)) {
            std::fprintf(stderr, "combat visual: %s\n", error.c_str());
            return 2;
        }
        for (const auto& entry : entries) {
            if (entry.kind == vita::NpcEntry::Kind::Placed) continue;
            vita::AliceMesh mesh;
            if (!vita::load_alice_mesh(combat_visual_dir + "/" + entry.mesh_file, &mesh, &error)) {
                std::fprintf(stderr, "combat visual: %s\n", error.c_str());
                return 2;
            }
            combat.add(entry, int(combat_meshes.size()), mesh);
            combat_meshes.push_back(std::move(mesh));
        }
        if (combat.empty()) return 2;
        const auto previous = opt.frames.end;
        opt.frames.end = [&, previous, workers = std::make_shared<vita::SkinWorkers>(1)]
            (const ScenarioFrame& f, double ms) {
            constexpr float aspect = 960.f / 544.f;
            PlayerCameraPOV pov;
            vita::Frustum frustum{};
            const bool have_camera = f.player && f.player->camera_pov(&pov) && pov.fov > 0;
            if (have_camera) {
                const vita::Camera camera{pov.location.x, pov.location.y, pov.location.z,
                    vita::ue_rotator_to_radians(pov.rotation.yaw),
                    vita::ue_rotator_to_radians(pov.rotation.pitch),
                    vita::camera_vertical_fov(pov.fov, aspect)};
                frustum = vita::frustum_from_camera(camera, aspect);
            }
            auto* alice = f.game ? f.game->pawn : nullptr;
            combat.capture(*f.world, alice, have_camera ? &frustum : nullptr, combat_frame);
            std::set<std::string> seen;
            size_t visible = 0, live = 0;
            for (size_t i = 0; i < combat_frame.slots.size(); ++i) {
                const auto& draw = combat_frame.slots[i];
                if (!draw.actor) continue;
                const auto id = draw.actor->path();
                const bool weapon = i == vita::kCombatWeaponSlot;
                const auto& mesh = combat_meshes[size_t(draw.mesh)];
                uint64_t pose_hash = 0;
                for (const auto& bone : draw.pose) {
                    for (float v : {bone.pos.x, bone.pos.y, bone.pos.z, bone.rot.x, bone.rot.y,
                                    bone.rot.z, bone.rot.w}) {
                        uint32_t bits;
                        std::memcpy(&bits, &v, sizeof bits);
                        pose_hash = (pose_hash ^ bits) * 1099511628211ull;
                    }
                }
                seen.insert(id);
                if (!weapon) {
                    ++visible;
                    live += !draw.pose.empty();
                }
                // Skin a real vertex witness on periodic frames and for each
                // binding edge. Digest the actual per-frame pose separately.
                const bool new_binding = !combat_previous.count(id);
                if (new_binding || f.frame % 30 == 0) {
                    combat_vertices.resize(mesh.vertices.size());
                    vita::NpcSkinJob job;
                    job.mesh = &mesh;
                    job.world = draw.world;
                    job.component_pose = &draw.pose;
                    job.dst = combat_vertices.data();
                    workers->skin_npcs({job});
                    const auto& v = combat_vertices.front();
                    std::printf("combat draw f%d %s %s %s %s skin=(%.3f,%.3f,%.3f) %s\n",
                        f.frame, weapon ? "weapon" : "pawn", id.c_str(), draw.asset->path().c_str(),
                        names().str(draw.socket).c_str(), v.x, v.y, v.z,
                        new_binding ? "bound" : "kept");
                }
                const Vec3 loc = f.world->get_vec(alice, "Location");
                std::printf("combat pose f%d %zu %s %zu %016llx origin=(%.3f,%.3f,%.3f) alice_distance=%.3f\n",
                    f.frame, i, id.c_str(), draw.pose.size(), (unsigned long long)pose_hash,
                    draw.world.m[12], draw.world.m[13], draw.world.m[14],
                    std::sqrt(std::pow(draw.world.m[12]-loc.x, 2) + std::pow(draw.world.m[13]-loc.y, 2) +
                              std::pow(draw.world.m[14]-loc.z, 2)));
            }
            for (const auto& actor : combat_previous)
                if (!seen.count(actor)) std::printf("combat released f%d %s\n", f.frame, actor.c_str());
            combat_previous.swap(seen);
            auto* equipped = f.world->get_object(alice, "Weapon");
            auto* component = vita::combat_mesh_component(*f.world, equipped);
            std::printf("combat frame f%d camera=%d bound=%zu drawn=%zu live=%zu weapon=%d "
                        "equipped=%s hidden=%d mesh_hidden=%d fade=%d attached=%s\n", f.frame, have_camera,
                        combat_frame.bound_pawns, visible, live,
                        combat_frame.slots[vita::kCombatWeaponSlot].mesh >= 0,
                        equipped ? names().str(equipped->name).c_str() : "-",
                        f.world->get_bool(equipped, "bHidden"),
                        f.world->get_bool(component, "HiddenGame"),
                        f.world->get_bool(equipped, "bFadeToHide"),
                        names().str(f.world->skeletal_attachment(component).socket).c_str());
            return !previous || previous(f, ms);
        };
    }
    // DW attribution witness at the first tick. Full hash format stays unchanged.
    if (const char* dump = std::getenv("DW_STATE_DUMP")) {
        const std::string path = dump;
        const auto previous = opt.frames.end;
        opt.frames.end = [path, previous](const ScenarioFrame& f, double ms) {
            if (f.frame == 0 && f.world) {
                std::FILE* out = std::fopen(path.c_str(), "w");
                if (!out) throw std::runtime_error("DW_STATE_DUMP open failed");
                size_t slot = 0;
                for (Object* a : f.world->actors())
                    std::fprintf(out,"order\t%llu\t%s\n",(unsigned long long)slot++,a->path().c_str());
                for (Object* o : f.linker->objects()) {
                    if (!o || !o->props || !o->cls) continue;
                    for (Property* p : o->cls->all_props) {
                        WorldStateHash h; h.value(p,o->props+p->offset);
                        std::fprintf(out,"prop\t%s\t%s\t%016llx\n",o->path().c_str(),names().str(p->name).c_str(),(unsigned long long)h.hash.digest());
                    }
                }
                for (Object* a : f.world->actors()) {
                    // Spawned objects are VM-owned, outside the linker's table.
                    if (!a->id) for (Property* p : a->cls->all_props) {
                        WorldStateHash h; h.value(p,a->props+p->offset);
                        std::fprintf(out,"prop\t%s\t%s\t%016llx\n",a->path().c_str(),names().str(p->name).c_str(),(unsigned long long)h.hash.digest());
                    }
                    const StateFrame* st = f.world->script_state(a);
                    std::fprintf(out,"state\t%s\t%s\t%s/%d/%u/%d\n",a->path().c_str(),
                        st && st->state ? st->state->path().c_str() : "None",
                        st && st->node ? st->node->path().c_str() : "None",
                        st ? st->code_offset : -1,st ? st->epoch : 0,st ? int(bool(st->latent)) : 0);
                }
                std::fclose(out);
            }
            return !previous || previous(f,ms);
        };
    }
    // Opt-in host census of CDO/archetype values, including template components.
    // Semantic hashing observes nested arrays/strings without pointer padding.
    std::map<std::pair<uint32_t,uint32_t>,uint64_t> census;
    if (std::getenv("AMR_DEFAULTS_CENSUS")) opt.defaults_observer = [&](Linker& lk,int frame) {
        for (Object* o : lk.objects()) {
            if (!o || !o->props || !o->cls || !(o->flags & (RF_ClassDefaultObject|RF_ArchetypeObject))) continue;
            for (Property* p : o->cls->all_props) {
                WorldStateHash h; h.value(p,o->props+p->offset);
                auto key=std::make_pair(uint32_t(o->id),uint32_t(p->id));
                const uint64_t digest=h.hash.digest();
                auto it=census.find(key);
                if (it!=census.end() && it->second!=digest &&
                    (o->flags & (RF_ClassDefaultObject|RF_ArchetypeObject)))
                    std::printf("default-write f%d %s.%s flags=%llu\n",frame,o->path().c_str(),names().str(p->name).c_str(),(unsigned long long)o->flags);
                census[key]=digest;
            }
        }
    };
    HostPlatform platform;
    platform.print_memory = memory;
    if (profile || !natives_csv_file.empty()) {
        perf::on = true;
        perf::reset();
    }
    AudioRuntimeOptions audio_options;
    audio_options.asset_dir = no_audio ? std::string() : opt.package_dir + "/../vita-audio";
    audio_options.trace = audio_trace;
    audio_options.timing = audio_timing;
    audio_options.threaded = audio_thread;
    audio_options.level_trace = audio_levels;
    audio_options.listener_override = audio_listener_override;
    audio_options.listener_position = audio_listener;
    audio_options.test_cue = audio_test;
    audio_options.test_frame = audio_test.empty() ? (audio_request ? 30 : -1) : 30;
    audio_options.test_request = audio_request;
    audio_options.capture = !audio_wav.empty();
    audio_set_options(audio_options);
    particles::VisualSimulator particle_sim;
    std::unique_ptr<amr::vita::SkinWorkers> particle_lanes;
    particles::VisualSimulator::Dispatch dispatch;
    std::vector<particles::VisualCommand> particle_commands;
    particles::VisualFrame particle_frame;
    uint64_t commands_seen = 0, quads_built = 0;
    size_t peak_live = 0, peak_swings = 0;
    if (opt.particle_vis) {
        if (particle_workers == 2) {
            particle_lanes = std::make_unique<amr::vita::SkinWorkers>(2);
            dispatch = [&](const auto& a, const auto& b) { particle_lanes->run_auxiliary(a,b); };
        }
        opt.frames.end = [&, end = opt.frames.end](const ScenarioFrame& frame, double ms) {
            if (auto* life = frame.world->particle_life()) {
                life->take_visual_commands(particle_commands);
                commands_seen += particle_commands.size();
                particle_sim.advance(particle_commands,dispatch);
                const auto stats = particle_sim.stats();
                peak_live = std::max(peak_live,stats.live);
                peak_swings = std::max(peak_swings,stats.swing_samples);
                if (opt.particle_vis == 1) {
                    particles::VisualView view;
                    if (frame.game && frame.game->pawn) {
                        view.camera.origin = frame.world->get_vec(frame.game->pawn,"Location");
                        view.camera.origin.x -= 200;
                    }
                    particle_sim.build(view,particle_frame);
                    quads_built += particle_frame.vertices.size()/4;
                }
            }
            return !end || end(frame,ms);
        };
    }
    bool wav_written = false;
    if (audio_trace || !audio_wav.empty()) opt.audio_finished = [&](AudioRuntime& audio) {
        if (audio_trace) {
            for (const std::string& line : audio.trace_lines()) std::printf("%s\n", line.c_str());
            const AudioRuntimeStats& s = audio.stats();
            std::printf("audio cues %d nodes %d assets %d; requests %d ambient %d finishes %d "
                        "stops %d native %d errors %d; encoded resident %llu B, vorbis streams "
                        "%d, mix %.2f ms\n",
                        s.cues, s.cue_nodes, s.assets, s.requests, s.ambient_started, s.finishes,
                        s.stops, s.native_calls, s.errors,
                        static_cast<unsigned long long>(s.encoded_bytes), s.vorbis_streams,
                        s.mix_ms);
            std::printf("audio mix cpu %.2f ms, threaded %d, queue peak %llu ticks, failed %d\n",
                        s.mix_cpu_ms, int(s.output_threaded),
                        static_cast<unsigned long long>(s.output_queue_high_water), int(s.output_failed));
            std::printf("audio mix voices %llu output frames, %llu silent voice-frames "
                        "(%llu voice-frames, %.1f%% mixed), ima blocks %llu\n",
                        static_cast<unsigned long long>(s.frames),
                        static_cast<unsigned long long>(s.silent_frames),
                        static_cast<unsigned long long>(s.voice_frames),
                        s.voice_frames ? 100.0 * double(s.voice_frames - s.silent_frames) /
                                             double(s.voice_frames) : 0.0,
                        static_cast<unsigned long long>(s.ima_blocks));
            std::printf("audio vorbis: refills %llu source frames %llu inline %llu, "
                        "decode %.2f ms cpu, voice render %.2f ms cpu\n",
                        static_cast<unsigned long long>(s.vorbis_refills),
                        static_cast<unsigned long long>(s.vorbis_frames),
                        static_cast<unsigned long long>(s.vorbis_inline), s.vorbis_decode_ms,
                        s.vorbis_render_ms);
        }
        if (!audio_wav.empty()) {
            std::error_code ec;
            const auto directory = std::filesystem::path(audio_wav).parent_path();
            if (!directory.empty()) std::filesystem::create_directories(directory, ec);
            // write_wav flushes the mixer first, so it is non-const; the
            // runtime is still alive here, before the scenario tears it down.
            wav_written = const_cast<AudioRuntime&>(audio).write_wav(audio_wav);
        }
    };
    std::unique_ptr<std::FILE, decltype(&std::fclose)> script_file(nullptr, &std::fclose);
    if (!script_profile_file.empty()) {
        script_file.reset(std::fopen(script_profile_file.c_str(), "w"));
        if (!script_file) {
            std::perror(script_profile_file.c_str());
            return 2;
        }
        perf::exclusive_on = true;
    }
    // Validate the same shot selector and component-space poses that the two
    // Vita render paths consume. The data disappears when the level unloads.
    vita::MeetingClips meeting_clips;
    vita::AliceMesh meeting_alice, meeting_cat, meeting_head;
    vita::MeetingFrame meeting_frame;
    if (!meeting_dir.empty()) {
        std::string error;
        if (!meeting_clips.load(meeting_dir + "/vita-npc", &meeting_cat, &meeting_head, &error) ||
            !vita::load_alice_mesh(meeting_dir + "/alice/alice.vsk", &meeting_alice, &error)) {
            std::fprintf(stderr, "meeting visual: %s\n", error.c_str());
            return 2;
        }
        const auto previous = opt.frames.end;
        opt.frames.end = [&, previous](const ScenarioFrame& f, double ms) {
            if (previous && !previous(f, ms)) return false;
            auto* m = f.world->kismet() ? f.world->kismet()->matinee() : nullptr;
            Matinee::DirectorSample shot;
            Vec3 camera{};
            if (!m || m->director_view(camera, nullptr, &shot) == Matinee::DirectorView::None)
                return true;
            vita::sample_meeting(*m, shot, meeting_clips, meeting_alice, meeting_cat, &meeting_frame);
            auto trace = [&](const char* actor, const std::vector<BoneXform>& pose, const Mat4& world) {
                if (pose.empty()) return;
                uint64_t hash = 14695981039346656037ull;
                for (const auto& bone : pose) {
                    for (float v : {bone.pos.x, bone.pos.y, bone.pos.z, bone.rot.x, bone.rot.y,
                                    bone.rot.z, bone.rot.w}) {
                        uint32_t bits;
                        std::memcpy(&bits, &v, sizeof bits);
                        hash = (hash ^ bits) * 1099511628211ull;
                    }
                }
                std::printf("meeting %s f%d time=%.4f pos=%.2f,%.2f,%.2f bones=%zu hash=%016llx\n",
                            actor, f.frame, double(shot.position), double(world.m[12]),
                            double(world.m[13]), double(world.m[14]), pose.size(),
                            static_cast<unsigned long long>(hash));
            };
            trace("Alice", meeting_frame.alice, meeting_frame.alice_world);
            trace("Cat", meeting_frame.cat, meeting_frame.cat_world);
            return true;
        };
    }
    script_profile::Session script_session(script_file.get());
    ScenarioStats stats;
    int rc = run_scenario(platform, opt, &stats);
    if (opt.particle_vis) std::printf("particle visual: workers %u commands %llu peak_live %u quads %llu\n",
        particle_workers, static_cast<unsigned long long>(commands_seen), unsigned(peak_live),
        static_cast<unsigned long long>(quads_built));
    if (opt.particle_vis) std::printf("particle blade peak_samples=%zu\n",peak_swings);
    audio_shutdown_output();
    if (!script_session.finish()) {
        std::perror(script_profile_file.c_str());
        return 2;
    }
    if (!audio_wav.empty() && !wav_written)
        std::fprintf(stderr, "audio: no WAV written to %s\n", audio_wav.c_str());
    if (memory) {
        std::printf("memory peak host allocator used %llu B\n", platform.peak_used);
        for (const std::string& line : stats.memory_after_startup) std::printf("%s\n", line.c_str());
        for (const std::string& line : stats.memory_end) std::printf("%s\n", line.c_str());
    }
    if (!tick_csv_file.empty()) {
        std::unique_ptr<std::FILE, decltype(&std::fclose)> csv(std::fopen(tick_csv_file.c_str(), "w"), &std::fclose);
        if (!csv) { std::perror("tick csv"); return 2; }
        std::fputs("frame,tick_ms\n", csv.get());
        for (size_t i = 0; i < stats.tick_ms.size(); ++i)
            std::fprintf(csv.get(), "%llu,%.9f\n", static_cast<unsigned long long>(i + 1), stats.tick_ms[i]);
    }
    if (profile) print_perf_report(opt.ticks);
    if (!natives_csv_file.empty()) {
        std::unique_ptr<std::FILE, decltype(&std::fclose)> csv(std::fopen(natives_csv_file.c_str(), "w"), &std::fclose);
        if (!csv) { std::perror("natives csv"); return 2; }
        std::vector<const perf::NativeRow*> rows;
        for (const perf::NativeRow& r : perf::natives) rows.push_back(&r);
        std::sort(rows.begin(), rows.end(),
                  [](const perf::NativeRow* a, const perf::NativeRow* b) { return a->path < b->path; });
        std::fputs("path,calls,exclusive_us\n", csv.get());
        for (const perf::NativeRow* r : rows)
            std::fprintf(csv.get(), "%s,%llu,%llu\n", r->path.c_str(),
                         static_cast<unsigned long long>(r->calls), static_cast<unsigned long long>(r->us));
    }
    if (alice_tree_proof) {
        std::printf("alice tree %s\n", proof_mesh.empty() ? "none" : proof_mesh.c_str());
        std::printf("alice pose frames animtree %d van %d\n", proof_animtree, proof_van);
        std::printf("alice archetype AliceArcheTypeID %d, bInLondon %d\n", proof_arch,
                    proof_in_london);
    }
    if (slide_file) {
        std::fclose(slide_file);
        double mean = 0.0;
        for (float r : slide_ratios) mean += double(r);
        if (!slide_ratios.empty()) mean /= double(slide_ratios.size());
        double median = 0.0, p05 = 0.0, p95 = 0.0;
        if (!slide_ratios.empty()) {
            std::vector<float> sorted = slide_ratios;
            std::sort(sorted.begin(), sorted.end());
            median = double(sorted[sorted.size() / 2]);
            p05 = double(sorted[size_t(double(sorted.size() - 1) * 0.05)]);
            p95 = double(sorted[size_t(double(sorted.size() - 1) * 0.95)]);
        }
        std::printf("slide frames %zu moving %zu ratio mean %.4f median %.4f p05 %.4f p95 %.4f "
                    "clips", slide_frames, slide_moving, mean, median, p05, p95);
        for (const std::string& c : slide_clips) std::printf(" %s", c.c_str());
        std::printf("\n");
    }
    return rc == 2 ? 2 : (rc == 0 ? 0 : 1);
}
