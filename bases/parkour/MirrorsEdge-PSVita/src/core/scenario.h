// One complete run of the engine world: load the packages, link, instantiate,
// apply Coalesced_INT.bin, adopt the level, start the game, create the local
// player and run N ticks with scripted input. The host probe (amr_world) and
// the Vita app both call run_scenario; everything platform-specific (file
// reads, clock, heap counters, the log sink) comes in through ScenarioHost.
//
// The summary lines written through ScenarioHost::log are the host probe's
// lines, unchanged, so a host log and a Vita log can be diffed. The platform
// may add its own lines from ScenarioHost::phase_done and from the returned
// ScenarioStats (timings, heap, counts, the pawn's final pose).
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "actor_collision.h"
#include "vm.h"

namespace amr {
class AudioRuntime;
class BinkMovieBackend;
class Linker;

class Package;
class LocalPlayer;
struct GameStartup;

enum class InputButton { None, LockOn, Vorpal, Accept, Back, Jump, RangeFire, Context, Aim, Shrink };

// An axis deflection, UI button or host button hold over an inclusive frame range.
struct InputRange {
    InputButton button = InputButton::None;
    std::string axis;  // aBaseY, aStrafe, aTurn, aLookUp, aUp, aMouseX, aMouseY
    int first = 0;
    int last = 0;
    float value = 1.f;
};

// Parses "forward:30-150", "forward:30-150:0.5", comma separated (the --input
// grammar). The axis names follow the cooked Engine.PlayerInput bindings:
// forward/back are aBaseY (MoveForward/Backward), strafe aStrafe, turnkey
// aBaseX (TurnLeft/Right), lookup aLookUp, up aUp, mousex/y aMouseX/Y; turn is
// the gamepad look axis aTurn. ui_accept, ui_back and ui_start hold GFx-mapped buttons.
// lockon/vorpal/jump ranges hold their buttons and dispatch the cooked binding on each
// edge; accept and circle hold the UI Accept and Back buttons. The grammar is the
// same on host and Vita. On failure sets *why and returns false.
bool parse_input_schedule(const std::string& text, std::vector<InputRange>* out, std::string* why);

// The device state a parsed schedule asks for on one frame: PlayerInput axes in
// schedule order (a later range on the same axis wins), held UI buttons (the
// ui_button bits), and the combat buttons whose edges dispatch the cooked
// bindings. Host and Vita runs both call this.
struct FrameInput {
    std::vector<std::pair<std::string, float>> axes;
    uint32_t ui_buttons = 0;
    bool lockon = false, vorpal = false, jump = false, rangefire = false, context = false, aim = false, shrink = false;
};
FrameInput frame_input(const std::vector<InputRange>& inputs, int frame);

// The short run file the Vita app reads from ux0:data/amr/run.cfg:
//
//     # comments and blank lines are ignored
//     collision_verify 0 (optional: ACC1 source SHA-256 or ALC3 world corners, off by default)
//     ticks 900
//     input forward:30-150
//     every 30        (optional: print the pawn every N frames)
//     dt 0.0333333    (optional: seconds per tick)
//     start checkpoint (optional: checkpoint = the chapter 1 checkpoint at
//                       PathNode_9, the default; playerstart = the map's
//                       literal PlayerStart, the pre-checkpoint state)
//
// keys and values are separated by spaces or '='. Unknown keys are an error so
// a typo cannot silently fall back to the default.
struct RunConfig {
    std::vector<std::string> levels; // repeated level keys override the console startup set
    bool memory_report = false;
    bool exclusive_profile = false;
    bool root_profile = false;
    bool audio_diagnostics = true;
    bool startup_profile = true;
    bool audio_thread = false;
    int ticks = 900;
    float dt = 1.f / 30.f;
    int every = 0;
    std::string input = "forward:30-150";
    // Optional named route preset ("chapter1_first_event"); it sets the start
    // point and its own inputs, which replace the default walking range.
    std::string route;
    std::string start = "checkpoint";
    // Print the pawn/controller float bits every frame (the determinism diff).
    bool bit_dump = false;
    bool pawn_bit_hash = false;
    bool collision_verify = false;
    VmFastPath vm_fastpath = VmFastPath::Off;
    TouchBroadphaseMode touch_broadphase = TouchBroadphaseMode::Off;
    bool particle_cook = false;
    bool particle_cook_in_bundles = false;
    int particle_vis = 0; // 0 off, 1 simulate and draw, 2 simulate only
    unsigned particle_probe = 0; // calibrated quarter-screen sprite layers
    bool particle_vis_probe = false; // emit timing rows even in the control arm
    bool particle_blade_probe = false; // play the authored three-clip blade sequence
    bool particle_life = true;  // authoritative particle lifecycle (ARCH7 step 2)
    unsigned level_collision = 0;  // 0 global, 1 per-level ALC1, 2 per-level ALC3
    bool collision_hash_pipeline = false;
    bool load_bundle = false;
    int loader_cycles = 0; // opt-in Vita worker lifecycle diagnostic (0..50)
    bool collision_cooked_flags = false;
    int async_load = 0;
    std::string begin_route = "original"; // per-level cooked order, captured before package release
    std::string stream_probe; // measurement-only warm or overlap
    std::string stream_request;
};

bool parse_run_config(const std::string& text, RunConfig* out, std::string* why);

// The state the per-frame hooks see: the live world, the local player whose
// PlayerTick runs inside World::tick, and the startup objects. The Vita game
// loop drives the same scenario with these and draws after each tick; the host
// tools leave the hooks empty and get the scripted-input loop unchanged.
struct ScenarioFrame {
    World* world = nullptr;
    LocalPlayer* player = nullptr;
    GameStartup* game = nullptr;
    int frame = 0;  // tick index about to run (begin) or that ran (end)
    // The linker the scenario built (host tools that census the cooked object
    // graph read it; the runtime never does). Null only in synthetic tests.
    Linker* linker = nullptr;
    bool gameplay_tick = false;  // determined after the UI-input hook
};

// Per-frame callbacks around World::tick. `ui_input` sets held UI buttons
// before the pause decision. `begin` runs after scheduled and route input
// and may replace *dt (which starts at ScenarioOptions::dt). Either can
// return false to stop before the gameplay phase.
// `end` runs after the tick and its measured wall time; it returns false to
// stop after that frame. Both are optional.
struct ScenarioFrameHooks {
    std::function<bool(const ScenarioFrame&, float* dt)> begin;
    std::function<bool(const ScenarioFrame&, double tick_ms)> end;
    std::function<bool(const ScenarioFrame&)> ui_input;
};

struct HeapSample {
    bool valid = false;
    unsigned long long arena = 0;
    unsigned long long used = 0;
    unsigned long long free = 0;
};

struct ScenarioOptions {
    std::string package_dir;
    std::string save_dir; // empty disables persistent checkpoint storage
    BinkMovieBackend* bink_backend = nullptr; // optional full-screen playback service
    bool load_checkpoint = false; // start directly at the saved map
    bool follow_chapter_travel = false; // let a world owner consume LoadChapter requests
    int chapter_arrival = -1; // engine chapter-load latch and last chapter, not a save restore
    bool resume_checkpoint_tape = false; // use saved frame index for scheduled test input
    // Full load order. Empty means the seven script packages followed by the
    // level packages. The levels must be among them.
    std::vector<std::string> packages;
    std::vector<std::string> levels;  // empty -> Chapter1_L1_P, Chapter1_L1_Doctor_Ins
    // Explicit Coalesced_INT.bin; empty probes <dir>/Coalesced_INT.bin and
    // <dir>/../Coalesced_INT.bin, as the host probe always did.
    std::string coalesced;
    std::vector<InputRange> inputs;
    // Named scripted route preset. "chapter1_first_event" starts at the level's
    // first checkpoint (PathNode_9, where the intro cinematic leaves Alice),
    // walks west through the Doctor_Ins hallway trigger and lets its
    // SeqEvent_Touch fire; the route adds its own input ranges.
    std::string route;
    // Chapter start. "checkpoint" (the default) restores the chapter 1
    // checkpoint at PathNode_9 through src/core/checkpoint.cpp; "playerstart"
    // keeps the map's literal PlayerStart spawn and the old eager streaming.
    std::string start = "checkpoint";
    // Per-frame callbacks for an interactive run (the Vita game mode). Empty
    // keeps the host loop: the same scripted input written before every tick,
    // ticks at options.dt, no drawing.
    ScenarioFrameHooks frames;
    bool root_profile = false;
    bool startup_profile = true;
    // Consume audio diagnostics after the last tick, while the world is alive.
    std::function<void(AudioRuntime&)> audio_finished;
    std::string game_options = "?Name=Player";
    int ticks = 900;
    float dt = 1.f / 30.f;
    int every = 0;         // print the pawn pose every N frames, 0 = final only
    // The run summary prints the first VM log lines as evidence. The default 60
    // keeps the historical sample; a larger count also drops repeated text so a
    // note first logged late still prints once.
    size_t vm_log_lines = 60;
    bool vm_log_distinct = false;
    size_t max_errors = 40;
    bool kismet_trace = false;
    bool tutorial_standin = false;  // Compare older host recordings without changing native UI defaults.
    int kismet_trace_from = 0;  // First frame to record when tracing a late gate.
    bool live_pad = false; // enable cooked camera glue before startup; autopilot unchanged
    // Print the pawn and controller floats as raw hex bits every frame (the
    // host/Vita determinism diff). Also enabled by AMR_BITDUMP=1.
    bool bit_dump = false;
    bool pawn_bit_hash = false;
    bool stream_packages = false;   // false -> Package::load_file's default mode
    std::string native_retention_file; // Optional override of data/amr/native-retention/<level>.nrm.
    bool release_packages = false;  // free export bodies and close files after instantiate
    // Fill stats.memory_after_startup/memory_end with the resident-byte report
    // (packages, objects, property values, bytecode, name/path tables, collision).
    bool memory_report = false;
    // Empty cache path -> <data>/collision/world.acc. Host cooking uses the
    // exact startup pipeline, saves the file and verifies all relocated bytes.
    std::string collision_cache_file;
    std::string collision_cook_file;
    bool collision_cache_disabled = false;
    bool collision_cache_verify = false;
    // Opt-in until the legacy traversal-order tie parity gate is resolved.
    VmFastPath vm_fastpath = VmFastPath::Off;
    TouchBroadphaseMode touch_broadphase = TouchBroadphaseMode::Off;
    bool particle_cook = false;
    bool particle_cook_in_bundles = false;
    std::string particle_cook_dir; // defaults to <data root>/particles
    // The authoritative particle lifecycle: component flags, the emitter pool
    // and completion inside the tape. Off keeps the legacy flag writes.
    int particle_vis = 0; // 0 off, 1 simulate and draw, 2 simulate only
    unsigned particle_probe = 0; // calibrated quarter-screen sprite layers
    bool particle_vis_probe = false; // emit timing rows even in the control arm
    bool particle_blade_probe = false; // play the authored three-clip blade sequence
    bool particle_life = true;
    std::string particle_trace;    // optional per-event lifecycle log
    unsigned level_collision = 0;  // 0 global, 1 per-level ALC1, 2 per-level ALC3
    bool collision_hash_pipeline = false;
    bool load_bundle = false;
    bool collision_cooked_flags = false;
    int async_load = 0;
    std::string begin_route = "original"; // per-level cooked order, captured before package release
    bool stock_streaming_kismet = false;
    // Opt-in retail traversal semantics, including checked placement and
    // cooked cinematic/teleport dispatch. Legacy replay tapes leave this off.
    bool retail_extent = false;
    std::string level_collision_cache_dir;
    std::string level_collision_cook_dir;
    std::string stream_probe; // measurement-only warm or overlap
    std::function<void(Linker&, int)> defaults_observer; // host census only
    std::string stream_request; // deterministic single request FRAME:LEVEL
    // Keep loading after a package fails (the Vita app reports every failure);
    // the host probe stops at the first one.
    bool continue_on_package_error = false;
    // Host measurement only: override the view LocationStreaming starts from
    // (the PlayerStart/checkpoint point). Empty keeps the game's own start.
    // The census uses it to load exactly one streamed set for a heap reading;
    // the volume rules still pick the set, this only moves the camera.
    bool have_stream_view = false;
    Vec3 stream_view{0.f, 0.f, 0.f};
};

// Counts and trajectories the platform logs after the run. Filled even when the
// run stops early (as far as the phases reached).
struct ScenarioStats {
    int exit_code = 0;
    std::string error;

    int packages_loaded = 0;
    int packages_failed = 0;
    int linked_objects = 0;
    int exports = 0;
    int imports = 0;
    int imports_unresolved = 0;
    int imports_synthesized = 0;
    int fields_parsed = 0;
    int fields_failed = 0;
    int scripts = 0;
    int scripts_ok = 0;
    int scripts_failed = 0;

    int instance_objects = 0;
    int instance_cdos = 0;
    int instance_archetypes = 0;
    int instance_struct_defaults = 0;
    int tags_parsed = 0;
    int tags_failed = 0;

    int config_files = 0;
    int config_sections = 0;
    int config_keys = 0;
    int config_applied = 0;
    int config_inherited = 0;

    // Package read accounting, sampled before the bodies are released.
    uint64_t package_file_bytes = 0;
    uint64_t package_bytes_read = 0;
    uint64_t package_table_bytes = 0;
    uint64_t export_bytes_total = 0;
    uint64_t bodies_resident = 0;
    uint64_t exports_total = 0;
    uint64_t exports_opened = 0;
    // AMB1 body blobs (src/core/body_blob.h): the packages that used one, the
    // bytes they cost on the card and as raw bodies, the bodies they served and
    // the bytes they hold resident at the sampling point.
    uint64_t body_blob_packages = 0;
    uint64_t body_blob_used = 0;
    uint64_t body_blob_stored = 0;
    uint64_t body_blob_raw = 0;
    uint64_t body_blob_bodies = 0;
    uint64_t body_blob_body_bytes = 0;
    uint64_t body_blob_resident = 0;

    int controllers = 0;
    int pawns = 0;
    size_t actors_live = 0;
    int in_state = 0;
    int running_code = 0;
    int with_timers = 0;
    double game_time = 0.0;

    // Level streaming: the sublevels requested in the run.
    int stream_levels = 0;
    int stream_initial = 0;
    int stream_loaded = 0;
    int stream_failed = 0;
    int stream_requests = 0;
    int stream_events = 0;
    int stream_actors_added = 0;
    int stream_objects = 0;
    int stream_tags_parsed = 0;
    int stream_tags_failed = 0;
    uint64_t stream_file_bytes = 0;
    uint64_t stream_bytes_read = 0;
    uint64_t stream_export_bytes = 0;

    // Resident-byte report (ScenarioOptions::memory_report): one line per
    // category and per package, taken after startup and at the end of the run.
    std::vector<std::string> memory_after_startup;
    std::vector<std::string> memory_end;

    int ticks_done = 0;
    int resume_tape_first_frame = 0;
    std::vector<double> tick_ms;  // one entry per tick that ran
    double tick_total_ms = 0.0;
    uint64_t steps_begin_play = 0;
    uint64_t steps_ticks = 0;
    uint64_t steps_total = 0;

    uint64_t vm_calls = 0;
    uint64_t native_calls = 0;
    int max_depth = 0;
    size_t script_error_groups = 0;
    size_t runtime_notes = 0;
    size_t vm_log_lines = 0;

    std::string travel_map, travel_chapter;
    uint8_t travel_chapter_index = 0;
    bool title_new_game = false;
    bool title_continue = false;
    bool have_pawn = false;
    Vec3 pawn_location{0.f, 0.f, 0.f};
    Vec3 pawn_velocity{0.f, 0.f, 0.f};
    Rot3 pawn_rotation{0, 0, 0};
    float pawn_speed = 0.f;
    float pawn_ground_speed = 0.f;
};

// Platform services.
class ScenarioHost {
public:
    virtual ~ScenarioHost() = default;

    // Monotonic clock in milliseconds.
    virtual double now_ms() = 0;
    // Wall clock for the persisted UTC checkpoint date, separate from timing.
    virtual int64_t checkpoint_utc_seconds();
    // Allocator statistics; the host returns an invalid sample.
    virtual HeapSample heap() { return {}; }
    // Opens one package. `stream` asks for Package::Mode::kStream.
    virtual std::unique_ptr<Package> load_package(const std::string& path, bool stream,
                                                  std::string* error) = 0;
    virtual bool file_exists(const std::string& path) = 0;
    // Reads a whole text file (the Vita run config). False when it cannot.
    virtual bool read_text(const std::string& path, std::string* out) {
        (void)path;
        (void)out;
        return false;
    }
    // One output line, without the trailing newline.
    virtual void log(const std::string& line) = 0;
    // A phase finished: name ("load", "link", "config_load", "config_apply",
    // "instantiate", "release", "adopt", "startup", "ticks"), its wall time and
    // the heap sample taken after it. The host probe ignores these.
    virtual void phase_done(const char* name, double ms, const HeapSample& heap) {
        (void)name;
        (void)ms;
        (void)heap;
    }
    // A fatal setup error (host: stderr).
    virtual void error(const std::string& text) = 0;
};

// Runs the whole sequence. Returns stats->exit_code: 0 ok, 1 setup failure,
// 2 unusable input schedule. The summary lines go through host.log() in the
// same text the host probe has always printed.
int run_scenario(ScenarioHost& host, const ScenarioOptions& options, ScenarioStats* stats);

}  // namespace amr
