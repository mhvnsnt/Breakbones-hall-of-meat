// Scene mode: read the converted level, start the free camera at PlayerStart_0
// and run the GXM draw loop. This is the M3 path; the headless world run in the
// same executable is unchanged when run.cfg does not ask for scene mode.
#pragma once

#include <functional>
#include <string>
#include <utility>
#include "core/me_menus.h"
#include "core/me_post.h"
#include "core/vita_paths.h"
#include "vita/scene_lod.h"
#include "vita/frame_pipeline.h"
#include <vector>
#include "vita/presentation_options.h"
#include "vita/scene_qualification.h"

namespace amr {
#ifdef ME_VITA
class MeWorld;
class MeHud;
enum class MeHudAction;
#endif
namespace vita {

using LogFn = void (*)(const char*);

bool set_scene_sampling_mode(LogFn log);

// Keep the loading image up for the second simulation tick: the first two are the
// longest of a start. A join always drains the saved frame, including at the end
// of a one-sample replay, before snapshot reuse.
class SceneFramePipeline {
    FramePipeline owner_;
    FramePipeline inline_{false};
    bool snapshot_serial_;
    std::function<void()> pending_;
    bool hold_first_;
public:
    SceneFramePipeline(bool threaded, bool hold_first, bool snapshot_serial = false)
        : owner_(threaded), snapshot_serial_(snapshot_serial), hold_first_(hold_first) {}
    // Until the first draw has been handed over.
    bool holds_first() const { return hold_first_ || pending_; }
    // Snapshot work must not consume the delayed first draw.
    // A render thread that still waits for the display would hold the snapshot up: the game thread then does it all.
    FramePipeline& snapshot_lane() { return snapshot_serial_ || owner_.busy() ? inline_ : owner_; }
    void submit(std::function<void()> draw) {
        if (std::exchange(hold_first_, false)) pending_ = std::move(draw);
        else owner_.submit(std::move(draw));
    }
    void wait() {
        if (pending_) owner_.submit(std::exchange(pending_, {}));
        owner_.wait();
    }
    void release() { owner_.release(); }
    void wait_released() {
        if (pending_) wait();
        else owner_.wait_released();
    }
    bool busy() const { return owner_.busy(); }
};

struct SceneAppOptions {
    class LoadingFrame* loading_frame = nullptr;
    std::vector<ScenePose> views;
    int view_frames = 300, warmup_frames = 60;
    bool global_batch = false;
    bool spatial_cull = true;
    int draw_percent = 100;
    float render_scale = 1.f, display_gamma = kDisplayGamma;
    const MePost* me_post = nullptr;
#ifdef ME_VITA
    MeWorld* me_world = nullptr;
    class MePadReplay* me_replay = nullptr;
#ifdef ME_AUTO_PLAYER
    class VitaRoute* route = nullptr;
#endif
    class FrameProbe* frame_probe = nullptr;
    class GpuFrames* gpu_frames = nullptr;  // gpu_measure.flag
    bool gpu_empty_scene = false;
    std::string gpu_frames_path;
    class DeviceRecord* device_record = nullptr;
    std::string frame_probe_path;
    class Sp01VitaSession* me_sp01 = nullptr;
    bool serial_lanes = false;
    bool hold_first = true;    // the loading image and the silence last one tick longer. Off: only for Rooftop_Action
    bool snapshot_serial = false;
    bool early_snapshot = false;  // early_snapshot.flag: docs/engine/perf-early-snapshot.md
    bool pad_late = false;  // pad_late.flag: docs/engine/perf-pad-late.md
    bool skin_copy = false;
    bool serial_list = false;  // build the scenery list after the skin
    bool stream_fixed = true;  // the streaming time follows the frame before, else the room of the running one
    bool stream_wait_flat = false;  // that time does not rise while the game waits for a level
    MeHud* me_hud = nullptr;
    class MeAudioBridge* me_audio = nullptr;
    MeHudAction* me_exit_action = nullptr;
    MeMenuOrder* me_order = nullptr;  // what the menus of the PC start next
    std::string me_menu_pack;         // their pictures, menus.meup
    bool* me_sp01_zone_swap = nullptr;
    bool* me_scene_ready = nullptr; // set once everything is loaded, before the first frame
    class SceneTextureStream* me_textures = nullptr;
    std::string level_pack;
    bool limit_video = false, phy_lights = true;
    uint64_t restore_started = 0;
    class ScenePrefetch* me_geometry = nullptr;
    std::string me_next_textures;
    std::function<void()> me_prefetch_geometry;
#endif
    float far_clip = 0;
    SceneLodOptions lod;
    bool hsr_opaque = true; // default since the DL console A/B (00:40, 2026-11-16); `hsr_opaque 0` opts out
    bool gpu_deferred = false;
    std::string lightmap_format = "rgb9e5";
    std::string post_impl = "lut"; // default since the DP console A/B (04:28, 2026-11-16); `post_impl math` opts out
    std::string grade_mode = "fragment";
    bool qualification = false;
    bool vsync = true;
    unsigned vsync_interval = 1;
    int display_buffers = 3;
    PresentationOptions presentation;
    std::string scene_path = AMR_VITA_DATA_ROOT "/Chapter1_L1.vsc";
    std::string texture_dir = AMR_VITA_DATA_ROOT "/vita-textures";
    std::string shader_dir = "app0:shaders";
    bool autoexit = false;   // exit after max_frames instead of waiting for START
    int max_frames = 300;    // used only with autoexit
};

struct SceneAppStats {
    int frames = 0;
    double seconds = 0.0;
    double min_ms = 0.0;
    double median_ms = 0.0;
    double p99_ms = 0.0;
    double max_ms = 0.0;
    double fps = 0.0;
};

// Returns 0 on success, 1 on a setup/render failure.
int run_scene_app(const SceneAppOptions& options, LogFn log, SceneAppStats* stats);

}  // namespace vita
}  // namespace amr
