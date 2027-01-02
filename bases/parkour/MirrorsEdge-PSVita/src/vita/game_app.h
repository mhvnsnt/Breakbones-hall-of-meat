// The Vita game loop: the shared scenario plus a live pad, a follow camera and
// the GXM level/character pass (docs/VITA_RENDER.md).
//
// run.cfg selects it with `mode=game`. The scenario loads the packages, starts
// the world and ticks it; this loop supplies the delta time and the input axes,
// draws after every tick, and logs the per-frame cost split. `autopilot` replays
// the run file's scripted input at a fixed step instead of reading the pad, so
// its final pawn location is the headless run's.
#pragma once

#include <cstddef>
#include "core/vita_paths.h"
#include <string>
#include "vita/scene_lod.h"

#include "core/scenario.h"
#include "vita/render.h"

namespace amr {
namespace vita {

struct GameAppOptions {
    std::string scene_path = AMR_VITA_DATA_ROOT "/Chapter1_L1.vsc";
    std::string texture_dir = AMR_VITA_DATA_ROOT "/vita-textures";
    std::string alice_dir = AMR_VITA_DATA_ROOT "/alice";
    std::string alice_texture_dir = AMR_VITA_DATA_ROOT "/alice/textures";
    // The London costume the checkpoint archetype selects. It is loaded at the
    // first tick, after the world says which archetype it is; the Wonderland
    // directory above stays the fallback when this one is not staged.
    std::string alice_dir_london = AMR_VITA_DATA_ROOT "/alice-london";
    std::string alice_texture_dir_london = AMR_VITA_DATA_ROOT "/alice-london/textures";
    // The level's skeletal actors (the orphanage children): npc.manifest, the
    // converted VSK1/VAN1 files and their textures (docs/NPC.md). Empty disables
    // the path; a missing manifest is logged and skipped.
    std::string npc_dir = AMR_VITA_DATA_ROOT "/vita-npc";
    // Read the pad and tick with the frame time (false), or replay the
    // scenario's input schedule at ScenarioOptions::dt (true).
    bool autopilot = false;
    // Keep fixed-step replay aligned to wall time for audio/device checks.
    bool pace_autopilot = false;
    bool autoexit = false;
    // run.cfg `render_scale`: the 3D scene renders into a smaller target and is
    // upscaled once to 960x544; the overlay stays full resolution. 1.0 (the
    // default) draws straight to the display, unchanged.
    float render_scale = 1.0f;
    bool vsync = true;
    int display_buffers = 3;
    // run.cfg `timing_window A-B`: tick/frame/submit p50/p95/p99 over frames
    // A..B (1-based, inclusive), reported once at the end. 0/0 is off.
    int timing_window_first = 0;
    int timing_window_last = 0;
    PresentationOptions presentation;
    float display_gamma = kDisplayGamma;
    SceneLodOptions lod;
    bool hsr_opaque = true; // default since the DL console A/B (00:40, 2026-11-16); `hsr_opaque 0` opts out
    std::string lightmap_format = "rgb9e5";
    std::string post_impl = "lut"; // default since the DP console A/B (04:28, 2026-11-16); `post_impl math` opts out
    std::string grade_mode = "post";  // default since 2026-11-15 (att12); run.cfg grade_mode overrides
    std::string render_audit = "normal";
    bool scene_cull = true, scene_cull_flip = false;
    bool char_light = true, grade = true, npc_draw = true, alice_draw = true;
    bool contact_shadow = true; // W1Combat only
    // run.cfg `scene_mips`: upload the level's stored scene mip chains and
    // filter across them (default). 0 keeps the base levels with the filter off
    // so one console slot can A/B the GPU time and the image.
    bool scene_mips = true;
    bool skin_normals = true, wait_before_skin = false;
    bool pipeline = true; // default since att19 (wall cycle 24.4 -> 18.0 ms); `pipeline 0` opts out
    // run.cfg `skin_lanes 1..3`: skinning participants, main/render thread included.
    // 0 keeps the default: 3 lanes, or 2 under `pipeline 1` so the render
    // thread, two lanes and the game thread fit the three user cores.
    int skin_lanes = 0;
    bool skin_neon = false;
    int skin_stress = 0; // pipeline-only render benchmark: extra NPC copies, never drawn
    bool pad_record = false; // explicit per-frame transcript at ux0:data/amr/pad.txt
    bool pad_replay = false; // read-only fixed-step test with pad-replay.txt
    // run.cfg `live_dt fixed|variable` (live pad only; autopilot ignores it).
    // fixed: every tick advances ScenarioOptions::dt and the loop paces to a
    // wall deadline, rebased after startup and after any late frame/hitch.
    // variable: the measured frame time, clamped to [1/240, 0.1] s.
    bool live_dt_fixed = true;
    // run.cfg `hud_debug 0|1`: the top-left frame/timing text overlay.
    bool hud_debug = true;
    // run.cfg `require_ui 0|1`: a chapter1.aui load failure (or a UI not ready
    // within the startup gate) shows an error banner and exits nonzero.
    bool require_ui = false;
    // 0 = ScenarioOptions::ticks; otherwise cap the frame count (the Vita3K
    // functional check uses the run file's ticks). On the live pad,
    // ScenarioOptions::ticks 0 means unlimited play (until START+SELECT 1 s).
    int max_frames = 0;
    ScenarioOptions scenario;
};

struct GameAppStats {
    int frames = 0;
    double seconds = 0.0;
    double fps = 0.0;
    double frame_min_ms = 0.0, frame_median_ms = 0.0, frame_p99_ms = 0.0,
           frame_max_ms = 0.0;
    bool have_pawn = false;
    Vec3 pawn_location{0, 0, 0};
    Rot3 pawn_rotation{0, 0, 0};
    int pose_animtree_frames = 0;
    int pose_van_frames = 0;
    int npc_instances = 0;
    int npc_draw_frames = 0;
};

// Runs the whole game mode on top of the platform host the caller supplies.
// Returns the scenario's exit code (0 ok).
int run_game_app(amr::ScenarioHost& host, const GameAppOptions& options, LogFn log,
                 GameAppStats* stats);

}  // namespace vita
}  // namespace amr
