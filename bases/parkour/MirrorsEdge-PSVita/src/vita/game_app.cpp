#include "core/particle_life.h"
#include "core/engine_clock.h"
#include "core/vita_paths.h"
#include "vita/game_app.h"

#include <optional>
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <psp2/ctrl.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>

#include "core/animtree.h"
#include "vita/combat_visual.h"
#include "core/alice_outfit.h"
#include "core/audio_runtime.h"
#include "vita/audio_out.h"
#include "core/game.h"
#include "core/movement.h"
#include "core/kismet.h"
#include "core/matinee.h"
#include "vita/follow_camera.h"
#include "vita/pad_ui.h"
#include "vita/w1_meeting.h"
#include "core/player.h"
#include "core/props.h"
#include "core/world.h"
#include "core/streaming.h"
#include "vita/alice_file.h"
#include "vita/npc_cull.h"
#include "vita/npc_file.h"
#include "vita/skin_workers.h"
#include "vita/frame_pipeline.h"
#include <stdexcept>
#include "vita/camera.h"
#include "vita/scene_file.h"

namespace amr {
namespace vita {
namespace {

// Pad mapping, the same axes the cooked Engine.PlayerInput bindings read (the
// `--input` grammar):
//   left stick up/down    aBaseY   MoveForward/Backward   (forward = -Y)
//   left stick left/right aStrafe  MoveRight/Left          (right = +X)
//   right stick left/right aTurn   gamepad look yaw        (right = +)
//   right stick up/down   aLookUp  gamepad look pitch       (up = -; the
//                                 script's LookUpScale=-250 supplies pitch up)
// Shared physical binding conversion is in LocalPlayer::apply_pad. Face,
// shoulder, D-pad and SELECT buttons go to the cooked gameplay bindings as a
// LivePadButton mask (core/player.h); START opens the Journal/Pause menu.
// START+SELECT held together for 1 s quits; while both are held neither
// reaches the UI or gameplay.
// Engine frame-time clamp: the scene loop and UE3's MaxDeltaTime both fall back
// to a slow frame; the lower bound keeps a duplicated frame from stalling the
// world. Fixed-step autopilot (and live `live_dt fixed`) uses run.cfg's dt instead.
constexpr float kMinFrameDt = 1.0f / 240.0f;
constexpr float kMaxFrameDt = 0.1f;
constexpr unsigned long long kQuitHoldUs = 1000000;  // START+SELECT wall hold
// Gameplay ticks with a pawn before live buttons/sticks reach the player after
// a world (re)load: the first frames settle streaming and the camera.
constexpr int kLiveInputSettleFrames = 30;
// Startup UI gate: chapter1.aui publish + HUD upload + chalkboard prewarm.
// On hardware the cold AUI worker can publish after six seconds (Gate-3h).
// Keep require_ui fail-closed, but allow slow storage to finish loading.
constexpr unsigned long long kUiGateUs = 20000000;
constexpr unsigned long long kUiErrorBannerUs = 3000000;
constexpr unsigned long long kBannerFrameUs = 16667;
constexpr const char* kUiPath = AMR_VITA_DATA_ROOT "/ui/chapter1.aui";
// Live-pad telemetry bound: the per-frame timing vectors keep at most this many
// samples (below their 4096 reserve, so they never regrow) and drop the oldest
// whole 300-frame windows, which keeps the n % 300 window cadence unchanged.
// Autopilot never trims, so its benchmark summaries are unchanged.
constexpr size_t kLiveTelemetryCap = 3900;
constexpr size_t kLiveTelemetryKeep = 900;

// Third-person camera defaults from the cooked scripts (read with
// amr_instances --dump):
//   GameFramework.Default__GameThirdPersonCameraMode_Default.ViewOffset.OffsetMid
//     = (-160, 48, 16)  (behind, right, up in camera space)
//   AliceGame.Default__AlicePlayerCamera: DefaultFOV 70 (horizontal),
//     ClosestCameraThreshold 20, CameraHeightExt 50, FollowSpeed 2
//   AliceGame.Default__AlicePawn: BaseEyeHeight 64, ViewPitchMin -5488,
//     ViewPitchMax 10977, CollisionHeight 78 (half height, on the cylinder)
// The live AlicePlayerCamera actor supplies DefaultFOV/ClosestCameraThreshold
// when its properties exist; the view offset is a preset default object, not an
// actor, so its measured values are used as constants.
constexpr float kViewOffsetBack = 160.0f;
constexpr float kViewOffsetRight = 48.0f;
constexpr float kViewOffsetUp = 16.0f;
constexpr float kDefaultFovHorizontal = 70.0f;
constexpr float kDefaultClosest = 20.0f;
constexpr float kDefaultCollisionHalfHeight = 78.0f;
constexpr int kDefaultViewPitchMin = -5488;
constexpr int kDefaultViewPitchMax = 10977;
constexpr float kPi = 3.14159265358979323846f;

unsigned long long now_us() {
    return amr::engine_clock_us();
}

void log_line(LogFn log, const char* fmt, ...) {
    if (!log) return;
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    log(buf);
}

struct Percentiles {
    double min = 0.0, median = 0.0, p95 = 0.0, p99 = 0.0, max = 0.0;
};

// Copies and sorts only [begin, end), never the whole session vector.
Percentiles percentiles(const std::vector<double>& values, size_t begin, size_t end) {
    Percentiles p;
    if (begin >= end || end > values.size()) return p;
    std::vector<double> window(values.begin() + long(begin), values.begin() + long(end));
    std::sort(window.begin(), window.end());
    p.min = window.front();
    p.median = window[window.size() / 2];
    p.p95 = window[size_t(std::ceil(0.95 * double(window.size()))) - 1];
    p.p99 = window[size_t(std::ceil(0.99 * double(window.size()))) - 1];
    p.max = window.back();
    return p;
}

// Drops the oldest whole 300-sample windows from each vector once `ref`
// reaches kLiveTelemetryCap; the same count for every vector keeps them aligned.
size_t trim_telemetry(const std::vector<double>& ref,
                      std::initializer_list<std::vector<double>*> vectors) {
    if (ref.size() < kLiveTelemetryCap) return 0;
    const size_t drop = (ref.size() - kLiveTelemetryKeep) / 300 * 300;
    for (std::vector<double>* v : vectors)
        v->erase(v->begin(), v->begin() + long(std::min(drop, v->size())));
    return drop;
}

// Loading-banner text: draw_text has A-Z, 0-9 and basic punctuation; anything
// else becomes a space, and long reasons wrap at 56 columns (6 lines at most).
std::string banner_text(const std::string& head, const std::string& detail) {
    std::string out = head;
    size_t column = 0;
    int lines = 0;
    if (!detail.empty()) { out += '\n'; ++lines; }
    for (char c : detail) {
        if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
        const bool keep = (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                          std::strchr(" .,:;!?/-_()'%+=", c) != nullptr;
        if (column >= 56) {
            if (++lines > 6) break;
            out += '\n';
            column = 0;
        }
        out += keep && c != '\0' ? c : ' ';
        ++column;
    }
    return out;
}

// SCE_CTRL_* -> LivePadButton (core/player.h). START is never a gameplay key;
// L3 (PS TV) is the same Hysteria substitute as SELECT.
uint32_t live_pad_buttons(uint32_t sce) {
    static constexpr std::pair<uint32_t, uint32_t> kMap[] = {
        {SCE_CTRL_CROSS, kLivePadCross},         {SCE_CTRL_SQUARE, kLivePadSquare},
        {SCE_CTRL_CIRCLE, kLivePadCircle},       {SCE_CTRL_TRIANGLE, kLivePadTriangle},
        {SCE_CTRL_LTRIGGER, kLivePadL},          {SCE_CTRL_RTRIGGER, kLivePadR},
        {SCE_CTRL_DOWN, kLivePadDpadDown},       {SCE_CTRL_LEFT, kLivePadDpadLeft},
        {SCE_CTRL_RIGHT, kLivePadDpadRight},     {SCE_CTRL_UP, kLivePadDpadUp},
        {SCE_CTRL_SELECT, kLivePadSelect},       {SCE_CTRL_L3, kLivePadSelect},
    };
    uint32_t mask = 0;
    for (const auto& m : kMap)
        if (sce & m.first) mask |= m.second;
    return mask;
}

// The level's skeletal actors the .vsc does not contain (the orphanage
// children): the converter wrote npc.manifest, one VSK1 per mesh and a VAN1 per
// actor animation; the loop finds the same actors in the world by path and
// skins each instance into its own dynamic vertex buffer (docs/NPC.md).
struct NpcActorState {
    Object* actor = nullptr;
    bool meeting = false;   // driven directly by the shot, without an actor lookup
    std::string actor_path;  // manifest key; the actor appears when its level streams
    int mesh = -1;
    int anim = -1;
    float phase = 0.0f;
    float rate = 1.0f;
    std::string level;  // streaming level the actor's package names
};

struct NpcState {
    bool attempted = false;
    bool bind_logged = false;
    std::vector<AliceMesh> meshes;
    std::vector<AliceAnim> anims;
    std::vector<NpcActorState> instances;
    MeetingClips meeting;
    int cat_mesh = -1;
    CombatVisuals combat;
    CombatFrame combat_frame; // serial path, pipelined frames keep their own copies
    std::vector<BoneXform> bind_pose;
    // Per mesh: the component-space cull sphere (npc_cull.h), and per frame the
    // jobs handed to the skin lanes and the rows the renderer may draw.
    std::vector<NpcSphere> bounds;
    std::vector<NpcSkinJob> jobs;
    std::vector<uint8_t> visible;
    std::vector<uint8_t> visible_prev;  // last frame's rows, for the normal turn
    std::vector<int> last_clip;         // per instance, to force a fresh normal
    int normal_frames = 0;              // frames whose rows wrote their normals
    size_t vertices = 0;
    size_t triangles = 0;
    // Per-frame skinned/culled counts, summarised at exit.
    int stat_frames = 0, stat_skinned = 0, stat_culled = 0;
    int stat_skinned_min = 1 << 30, stat_skinned_max = 0, stat_culled_max = 0;
    int hist_skinned[16] = {}, hist_culled[16] = {};
};

struct AliceState {
    explicit AliceState(unsigned lanes) : skin_workers(lanes) {}
    AliceMesh mesh;        // the .van/fallback file (same cooked body)
    AliceMesh render_body; // the uploaded body: the tree mesh when it runs
    AliceAnim idle;
    AliceAnim run;
    bool have_mesh = false;
    bool have_idle = false;
    bool have_run = false;
    bool body_uploaded = false;
    bool tree_body = false;
    std::string texture_dir;
    bool tree_body_uploaded = false;
    const char* active = "none";  // "animtree" or "van"
    // The .van fallback's clock and clip.
    float time = 0.0f;
    bool running = false;
    std::vector<BoneXform> pose;
    std::vector<Mat4> palette;
    std::vector<AliceDrawVertex> fallback_vertices;
    SkinWorkers skin_workers;
    std::vector<std::vector<AliceDrawVertex>> stress_vertices;
    std::vector<BoneXform> body_pose;
    std::vector<OutfitState> outfits;
    SkelMesh render_skel; // immutable copy: outlives scenario/AnimTree teardown
    bool skinned = false;   // this frame's dispatch already covered Alice
    int switches = 0;
};

}  // namespace

int run_game_app(ScenarioHost& host, const GameAppOptions& options, LogFn log,
                 GameAppStats* stats) {
    GameAppStats local_stats;
    GameAppStats* st = stats ? stats : &local_stats;
    *st = GameAppStats{};

    const bool pipeline = options.pipeline || options.scenario.particle_vis != 0;

    // Level.
    if (options.pace_autopilot &&
        (!std::isfinite(options.scenario.dt) || options.scenario.dt <= 0.f ||
         options.scenario.dt > 1.f)) {
        log_line(log, "game: paced replay requires a finite dt in (0, 1] seconds");
        return 1;
    }
    // Live `live_dt fixed`: every tick advances run.cfg's dt, paced to wall time.
    const bool live_fixed = !options.autopilot && options.live_dt_fixed;
    float live_fixed_dt = options.scenario.dt;
    if (live_fixed && !(std::isfinite(live_fixed_dt) && live_fixed_dt >= kMinFrameDt &&
                        live_fixed_dt <= kMaxFrameDt)) {
        log_line(log, "game: live_dt fixed needs dt in [1/240, %.2f] s; using 1/30",
                 double(kMaxFrameDt));
        live_fixed_dt = 1.0f / 30.0f;
    }
    if (!options.autopilot)
        log_line(log, "game live: live_dt %s (%.6f s), hud_debug %d, require_ui %d",
                 live_fixed ? "fixed" : "variable", double(live_fixed ? live_fixed_dt : 0.f),
                 int(options.hud_debug), int(options.require_ui));
    SceneData scene;
    std::string why;
    std::vector<PadSample> recorded;
    if (options.pad_replay) {
        if (!live_fixed || options.pad_record || !options.scenario.save_dir.empty()) {
            log_line(log, "game: pad_replay needs fixed live input with recording and saves off");
            return 1;
        }
        std::unique_ptr<FILE, decltype(&std::fclose)> input(
            std::fopen(AMR_VITA_DATA_ROOT "/pad-replay.txt", "rb"), &std::fclose);
        if (!input || std::fseek(input.get(), 0, SEEK_END) != 0) {
            log_line(log, "game: cannot open pad-replay.txt");
            return 1;
        }
        const long bytes = std::ftell(input.get());
        if (bytes <= 0 || bytes > 1024*1024 || std::fseek(input.get(), 0, SEEK_SET) != 0) {
            log_line(log, "game: expected a nonempty pad recording up to 1 MiB");
            return 1;
        }
        std::string text(size_t(bytes), '\0');
        if (std::fread(text.data(), 1, text.size(), input.get()) != text.size() ||
            !fixed_pad_recording(text, options.scenario.ticks, live_fixed_dt, &recorded, &why)) {
            log_line(log, "game: invalid pad recording: %s", why.c_str());
            return 1;
        }
        log_line(log, "game: fixed controller replay %u samples, saves off", unsigned(recorded.size()));
    }

    Renderer renderer;
    FramePipeline render_owner(pipeline);
    // Also shut down on early returns/exceptions, on the context owner.
    struct OwnerCleanup {
        FramePipeline& owner;
        Renderer& renderer;
        ~OwnerCleanup() {
            try { owner.call([&] { renderer.shutdown(); }); } catch (...) {}
        }
    } renderer_cleanup{render_owner, renderer};
    renderer.set_render_scale(options.render_scale);
    renderer.set_presentation(options.vsync, options.display_buffers);
    renderer.set_present_options(options.presentation);
    renderer.set_scene_audit(options.render_audit, options.scene_cull, options.scene_cull_flip);
    log_line(log, "render: render_audit %s scene_cull %d scene_cull_flip %d", options.render_audit.c_str(), int(options.scene_cull), int(options.scene_cull_flip));
    renderer.set_hsr_opaque(options.hsr_opaque);
    renderer.set_lightmap_format(options.lightmap_format);
    renderer.set_grade_mode(options.grade ? options.grade_mode : "off");
    renderer.set_display_gamma(options.display_gamma);
    renderer.set_post_impl(options.post_impl, options.scene_path);
    log_line(log, "render: display_gamma %.6f (post only)", double(options.display_gamma));
    log_line(log, "render: grade_mode %s", options.grade ? options.grade_mode.c_str() : "off");
    renderer.set_bisect(options.char_light, options.grade, options.npc_draw, options.alice_draw);
    renderer.set_scene_mips(options.scene_mips);
    log_line(log, "render: scene_mips %d (stored level chains; 0 keeps base levels, filter off)",
             int(options.scene_mips));
    if (!options.scene_mips) log_line(log, "render bisect scene_mips 0 (base levels, mip filter off)");
    if (!options.char_light) log_line(log, "render bisect char_light 0 (BQ unlit programs)");
    if (!options.grade) log_line(log, "render bisect grade 0 (BS pre-grade GXPs)");
    if (!options.npc_draw) log_line(log, "render bisect npc_draw 0 (skin retained)");
    if (!options.alice_draw) log_line(log, "render bisect alice_draw 0 (body/outfit skin retained)");
    if (!options.skin_normals) log_line(log, "render bisect skin_normals 0 (normal writes disabled)");
    if (options.wait_before_skin) log_line(log, "render bisect wait_before_skin 1 (single-buffer ownership)");
    if (!render_owner.call([&] { return renderer.init(960, 544, log); })) {
        log_line(log, "game: renderer init failed: %s", renderer.error());
        return 1;
    }
    // A loading screen at once instead of the black display the scene, UI and
    // world loads would otherwise leave for 14+ s; the last banner frame stays
    // on screen while a blocking load runs.
    render_owner.call([&] { renderer.present_loading_banner("LOADING ALICE..."); });

    // Native UI first: chapter1.aui publishes on the UI I/O worker and its HUD
    // upload / chalkboard prewarm advance only inside banner or game frames, so
    // pump banners until it is ready (bounded), then load the level.
    {
        const unsigned long long ui_start = now_us();
        render_owner.call([&] {
            renderer.load_ui(kUiPath);
            renderer.prewarm_ui_pages("INT");
        });
        bool ui_ready = false, ui_failed = false, prewarmed = false, prewarm_failed = false;
        std::string ui_error;  // ui_error() is only valid on the render owner
        int banners = 0;
        for (;;) {
            const unsigned long long iter = now_us();
            const bool timed_out = iter - ui_start >= kUiGateUs;
            render_owner.call([&] {
                ui_failed = renderer.ui_failed();
                ui_ready = renderer.ui_ready();
                prewarmed = renderer.ui_prewarmed();
                prewarm_failed = renderer.ui_prewarm_failed();
                if (ui_failed || timed_out) ui_error = renderer.ui_error();
                if (!ui_failed && !timed_out && !(ui_ready && (prewarmed || prewarm_failed))) {
                    renderer.present_loading_banner("LOADING UI...");
                    ++banners;
                }
            });
            if (ui_failed || timed_out || (ui_ready && (prewarmed || prewarm_failed))) break;
            const unsigned long long spent = now_us() - iter;
            if (spent < kBannerFrameUs) sceKernelDelayThread(unsigned(kBannerFrameUs - spent));
        }
        const double ui_ms = double(now_us() - ui_start) / 1000.0;
        if (ui_failed || !ui_ready) {
            const std::string reason = ui_failed
                ? (ui_error.empty() ? std::string("load failed") : ui_error)
                : "not ready after " + std::to_string(kUiGateUs / 1000000) + " s" +
                  (ui_error.empty() ? std::string() : ": " + ui_error);
            log_line(log, "game: %s %s: %s (%.0f ms, %d banner frames)",
                     options.require_ui ? "require_ui: native UI" : "warning: native UI",
                     kUiPath, reason.c_str(), ui_ms, banners);
            if (options.require_ui) {
                const std::string text = banner_text("UI FAILED TO LOAD", reason) +
                                         "\n\nCHECK UX0:DATA/AMR/UI/CHAPTER1.AUI";
                const unsigned long long shown = now_us();
                while (now_us() - shown < kUiErrorBannerUs) {
                    const unsigned long long iter = now_us();
                    render_owner.call([&] { renderer.present_loading_banner(text.c_str()); });
                    const unsigned long long spent = now_us() - iter;
                    if (spent < 2 * kBannerFrameUs)
                        sceKernelDelayThread(unsigned(2 * kBannerFrameUs - spent));
                }
                return 1;
            }
        } else {
            log_line(log, "game: native UI ready in %.0f ms (%d banner frames), prewarm %s",
                     ui_ms, banners, prewarmed ? "done" : "failed (best-effort)");
        }
    }

    render_owner.call([&] { renderer.present_loading_banner("LOADING LEVEL..."); });
    const unsigned long long load_start = now_us();
    if (!load_scene_file(options.scene_path, &scene, &why)) {
        log_line(log, "game: %s", why.c_str());
        return 1;
    }
    log_line(log, "game scene %s: %u vertices, %u indices, %u draws, %u textures, load %.1f ms",
             options.scene_path.c_str(), unsigned(scene.vertices.size()),
             unsigned(scene.indices.size()), unsigned(scene.draws.size()),
             unsigned(scene.textures.size()), double(now_us() - load_start) / 1000.0);
    if (!render_owner.call([&] { return renderer.configure_lod(options.lod,options.scene_path,scene) && renderer.upload_scene(scene, options.texture_dir, log); })) {
        log_line(log, "game: scene upload failed: %s", renderer.error());
        render_owner.call([&] { renderer.shutdown(); });
        return 1;
    }

    const bool particle_draw = options.scenario.particle_vis == 1 || options.scenario.particle_vis_probe;
    const std::string texture_dir = options.scenario.particle_cook_dir.empty()
        ? AMR_VITA_DATA_ROOT "/particles/textures" : options.scenario.particle_cook_dir + "/textures";
    if (particle_draw && !render_owner.call([&] { return renderer.init_particles(texture_dir,log); })) {
        log_line(log,"game: particle renderer init failed: %s",renderer.error());
        return 1;
    }

    // Upload owns its copies of draw data and vertices. Release the input
    // image before the world competes with it for the same newlib heap.
    scene = SceneData{};
    auto log_render_memory = [&](const char* phase) {
        const auto& memory = renderer.stats();
        log_line(log, "game render memory %s gxm_main %u cdram %u", phase,
                 unsigned(memory.user_bytes), unsigned(memory.cdram_bytes));
        host.phase_done(phase, 0, host.heap());
    };
    log_render_memory("scene_ready");

    // Alice: the converted mesh provides indices/sections/materials and the
    // .van fallback; the live AnimTree supplies the pose when the world has it.
    // The costume is chosen from the live archetype at the first tick, so the
    // load waits for the world (see the `begin` hook).
    const unsigned skin_lanes = options.skin_lanes > 0 ? unsigned(options.skin_lanes)
        : pipeline ? 2u : unsigned(AMR_SKIN_WORKERS);
    set_skin_impl(options.skin_neon ? SkinImpl::Neon : SkinImpl::Scalar);
    log_line(log, "game skin_impl %s", options.skin_neon ? "neon" : "scalar");
    AliceState alice(skin_lanes);
    NpcState npcs;
    log_line(log, "game skin: %u participants (main included), synchronous",
             alice.skin_workers.participants());
    auto load_alice = [&](bool london) -> bool {
        std::string dir = london ? options.alice_dir_london : options.alice_dir;
        std::string texdir =
            london ? options.alice_texture_dir_london : options.alice_texture_dir;
        if (london && !host.file_exists(dir + "/alice.vsk")) {
            // A stage may also place the London set inside the Wonderland
            // folder; either layout keeps the same file names.
            const std::string nested = options.alice_dir + "/london";
            if (host.file_exists(nested + "/alice.vsk")) {
                dir = nested;
                texdir = nested + "/textures";
            }
        }
        const std::string mesh_path = dir + "/alice.vsk";
        if (!load_alice_mesh(mesh_path, &alice.mesh, &why)) {
            log_line(log, "game: alice mesh %s", why.c_str());
            return false;
        }
        alice.have_mesh = true;
        alice.texture_dir = texdir;
        log_line(log, "game alice %s file: %llu vertices, %llu indices, %llu sections, "
                      "%llu textures",
                 london ? "London" : "Wonderland",
                 static_cast<unsigned long long>(alice.mesh.vertices.size()),
                 static_cast<unsigned long long>(alice.mesh.indices.size()),
                 static_cast<unsigned long long>(alice.mesh.sections.size()),
                 static_cast<unsigned long long>(alice.mesh.textures.size()));
        // Outfit: skirt, bow, ribbon and hair are separate meshes authored in
        // the body bind space, for both costumes. They are skinned with the
        // body's live pose. A missing piece is logged and skipped.
        const char* kOutfitsWonderland[] = {"alice_skirt.vsk", "alice_bow.vsk",
                                            "alice_ribbon.vsk", "alice_hair.vsk"};
        const char* kOutfitsLondon[] = {"alice_skirt.vsk", "alice_bow.vsk", "alice_ribbon.vsk",
                                        "alice_hair.vsk"};
        const char* const* outfit_files =
            london ? kOutfitsLondon : kOutfitsWonderland;
        const size_t outfit_count = 4;
        std::vector<AliceMesh> outfit_meshes;
        for (size_t i = 0; i < outfit_count; ++i) {
            OutfitState outfit;
            const std::string path = dir + "/" + outfit_files[i];
            if (!load_alice_mesh(path, &outfit.mesh, &why)) {
                log_line(log, "game: outfit %s: %s", outfit_files[i], why.c_str());
                continue;
            }
            outfit.ok = true;
            outfit_attach(alice.mesh, &outfit);
            alice.outfits.push_back(std::move(outfit));
            outfit_meshes.push_back(alice.outfits.back().mesh);
        }
        if (!outfit_meshes.empty()) {
            if (!render_owner.call([&] { return renderer.upload_character_parts(outfit_meshes, texdir, log); })) {
                log_line(log, "game: outfit upload failed: %s", renderer.error());
            } else {
                size_t verts = 0, tris = 0;
                for (const AliceMesh& m : outfit_meshes) {
                    verts += m.vertices.size();
                    tris += m.indices.size() / 3;
                }
                log_line(log, "game alice outfit: %u pieces, %u vertices, %u triangles",
                         unsigned(outfit_meshes.size()), unsigned(verts), unsigned(tris));
            }
        }
        if (load_alice_anim(dir + "/alice_idle.van", &alice.idle, &why))
            alice.have_idle = true;
        else
            log_line(log, "game: alice idle %s", why.c_str());
        if (load_alice_anim(dir + "/alice_run.van", &alice.run, &why))
            alice.have_run = true;
        else
            log_line(log, "game: alice run %s", why.c_str());
        return true;
    };

    // NPC actors: read the converter's manifest and load the unique meshes and
    // clips. The actors themselves only enter the world when their level
    // streams in, so the rows are bound lazily (see `bind_npcs`).
    const bool w1_scene = post_volume_for_scene(options.scene_path) == PostVolume::W1Combat;
    auto load_npcs = [&]() {
        if (options.npc_dir.empty()) return;
        std::vector<NpcEntry> entries;
        int skipped = 0;
        // Optional additive combat pack in the same asset directory. Existing
        // London installs keep their npc.manifest byte-for-byte unchanged.
        for (const char* file : {"npc.manifest", "combat.manifest"}) {
            const std::string path = options.npc_dir + "/" + file;
            if (!host.file_exists(path)) continue;
            std::vector<NpcEntry> parsed;
            std::string error;
            int bad = 0;
            if (read_npc_manifest(path, &parsed, &error, &bad))
                for (auto& entry : parsed) entries.push_back(std::move(entry));
            else
                log_line(log, "game npc: %s: %s", path.c_str(), error.c_str());
            skipped += bad;
        }
        if (entries.empty()) return;
        std::map<std::string, int> mesh_index;
        std::map<std::string, int> anim_index;
        std::vector<int> instance_mesh;
        npcs.instances.reserve(entries.size());
        instance_mesh.reserve(entries.size());
        for (const NpcEntry& entry : entries) {
            auto it = mesh_index.find(entry.mesh_file);
            if (it == mesh_index.end()) {
                AliceMesh mesh;
                std::string merr;
                if (!load_alice_mesh(options.npc_dir + "/" + entry.mesh_file, &mesh, &merr)) {
                    log_line(log, "game npc: %s: %s", entry.mesh_file.c_str(), merr.c_str());
                    continue;
                }
                npcs.vertices += mesh.vertices.size();
                npcs.triangles += mesh.indices.size() / 3;
                it = mesh_index.emplace(entry.mesh_file, int(npcs.meshes.size())).first;
                npcs.meshes.push_back(std::move(mesh));
            }
            if (entry.kind != NpcEntry::Kind::Placed) {
                npcs.combat.add(entry, it->second, npcs.meshes[size_t(it->second)]);
                continue;
            }
            int anim = -1;
            if (!entry.anim_file.empty()) {
                auto ai = anim_index.find(entry.anim_file);
                if (ai == anim_index.end()) {
                    AliceAnim clip;
                    std::string aerr;
                    if (load_alice_anim(options.npc_dir + "/" + entry.anim_file, &clip, &aerr)) {
                        ai = anim_index.emplace(entry.anim_file, int(npcs.anims.size())).first;
                        npcs.anims.push_back(std::move(clip));
                    } else {
                        log_line(log, "game npc: %s: %s", entry.anim_file.c_str(), aerr.c_str());
                    }
                }
                if (ai != anim_index.end()) anim = ai->second;
            }
            NpcActorState inst;
            inst.actor_path = entry.actor_path;
            inst.mesh = it->second;
            inst.anim = anim;
            inst.phase = entry.phase;
            inst.rate = entry.rate;
            inst.level = npc_level_of(entry.actor_path);
            npcs.instances.push_back(std::move(inst));
            instance_mesh.push_back(it->second);
        }
        if (w1_scene && host.file_exists(options.npc_dir + "/cat.vsk")) {
            std::string err;
            AliceMesh cat, head;
            if (npcs.meeting.load(options.npc_dir, &cat, &head, &err)) {
                npcs.cat_mesh = int(npcs.meshes.size());
                for (AliceMesh* part : {&cat, &head}) {
                    NpcActorState row;
                    row.mesh = int(npcs.meshes.size());
                    row.meeting = true;
                    npcs.vertices += part->vertices.size();
                    npcs.triangles += part->indices.size() / 3;
                    instance_mesh.push_back(row.mesh);
                    npcs.instances.push_back(std::move(row));
                    npcs.meshes.push_back(std::move(*part));
                }
                log_line(log, "render meeting: body, head, four clips loaded");
            } else {
                log_line(log, "render meeting disabled: %s", err.c_str());
                npcs.meeting = {};
            }
        }
        if (npcs.meshes.empty()) {
            log_line(log, "game npc: no mesh loaded");
            return;
        }
        std::vector<size_t> dynamic_capacity;
        if (!npcs.combat.empty())
            for (size_t i = 0; i < kCombatSlotCount; ++i)
                dynamic_capacity.push_back(npcs.combat.slot_capacity(i));
        if (!render_owner.call([&] { return renderer.upload_npc_meshes(npcs.meshes, instance_mesh,
                                        options.npc_dir + "/textures", log, dynamic_capacity); })) {
            log_line(log, "game npc: upload failed: %s", renderer.error());
            npcs.meshes.clear();
            npcs.instances.clear();
            npcs.cat_mesh = -1;
            npcs.combat = CombatVisuals{};
            return;
        }
        const AliceMesh& first = npcs.meshes.front();
        npcs.bind_pose.resize(first.bones.size());
        for (size_t i = 0; i < npcs.bind_pose.size(); ++i)
            npcs.bind_pose[i] = first.bones[i].ref;
        // Conservative cull spheres, one per unique mesh (npc_cull.h).
        npcs.bounds.reserve(npcs.meshes.size());
        float radius_min = 1e30f, radius_max = 0.0f;
        for (const AliceMesh& mesh : npcs.meshes) {
            const NpcSphere sphere = npc_bind_sphere(mesh, kNpcCullMargin, kNpcCullPad);
            radius_min = std::min(radius_min, sphere.radius);
            radius_max = std::max(radius_max, sphere.radius);
            npcs.bounds.push_back(sphere);
        }
        log_line(log,
                 "game npc: manifest %u rows (%d skipped), %u meshes, %u clips, "
                 "%u vertices, %u triangles; cull spheres %.1f..%.1f uu; "
                 "actors bind when their level streams",
                 unsigned(entries.size()), skipped, unsigned(npcs.meshes.size()),
                 unsigned(npcs.anims.size()), unsigned(npcs.vertices),
                 unsigned(npcs.triangles), double(radius_min), double(radius_max));
        st->npc_instances = int(npcs.instances.size());
        npcs.jobs.reserve(npcs.instances.size() + dynamic_capacity.size());
        if (!dynamic_capacity.empty())
            log_line(log, "game combat: %u pawn slots x %u vertices, weapon slot %u vertices",
                     unsigned(kCombatPawnSlots), unsigned(npcs.combat.slot_capacity(0)),
                     unsigned(npcs.combat.slot_capacity(kCombatWeaponSlot)));
    };

    auto snapshot_combat = [&](World& world, Object* pawn, Object* camera_actor,
                               const Frustum* frustum, CombatFrame& combat,
                               std::vector<NpcSkinJob>& jobs, std::vector<uint8_t>& visible,
                               std::vector<size_t>* rows) {
        if (npcs.combat.empty()) return;
        const bool show_weapon = alice.tree_body && alice.body_uploaded &&
            !world.get_bool(camera_actor, "bAliceHidden");
        npcs.combat.capture(world, pawn, frustum, combat, show_weapon);
        const size_t first = npcs.instances.size();
        visible.resize(first + kCombatSlotCount, 0);
        for (size_t i = 0; i < combat.slots.size(); ++i) {
            const auto& draw = combat.slots[i];
            if (draw.mesh < 0) continue;
            const size_t row = first + i;
            NpcSkinJob job;
            job.mesh = &npcs.meshes[size_t(draw.mesh)];
            job.world = draw.world;
            job.component_pose = &draw.pose;
            // Dynamic slots can move between actors, and the ring alternates
            // buffers. Never retain a previous occupant's normals.
            job.write_normals = options.skin_normals;
            if (rows) rows->push_back(row);
            else job.dst = renderer.npc_vertices(row);
            jobs.push_back(job);
            visible[row] = 1;
        }
    };
    auto apply_combat = [&](const CombatFrame& combat) {
        if (npcs.combat.empty()) return;
        for (size_t i = 0; i < combat.slots.size(); ++i)
            renderer.set_npc_dynamic_mesh(npcs.instances.size() + i, combat.slots[i].mesh);
    };

    // Looks up the manifest rows' actors in the live world. Cheap enough to run
    // until every row is bound (the streamed levels adopt their actors by frame
    // ~120 on the checkpoint route); then it stays off.
    // A streamed level's unload frees its actors. The rows let go of them
    // before the free and bind again when the level streams back in.
    uint32_t npc_world_generation = 0;
    auto bind_npcs = [&](World& world, int frame) {
        if (npc_world_generation != world.generation()) {
            npc_world_generation = world.generation();
            npcs.bind_logged = false;
            for (auto& inst : npcs.instances) inst.actor = nullptr;
            world.add_unload_listener([&npcs](const ObjectSet& removed) {
                for (NpcActorState& inst : npcs.instances) {
                    if (!inst.actor || !removed.count(inst.actor)) continue;
                    inst.actor = nullptr;
                    npcs.bind_logged = false;
                }
            });
        }
        if (npcs.instances.empty() || npcs.bind_logged) return;
        if (frame % 30 != 0 || frame > 6000) return;
        int bound = 0;
        std::map<std::string, Object*> by_path;
        for (NpcActorState& inst : npcs.instances) {
            if (inst.meeting) { ++bound; continue; }
            if (!inst.actor) {
                if (by_path.empty()) {
                    for (Object* candidate : world.actors())
                        if (candidate) by_path[candidate->path()] = candidate;
                }
                auto it = by_path.find(inst.actor_path);
                if (it != by_path.end()) inst.actor = it->second;
            }
            if (inst.actor) ++bound;
        }
        if (bound == int(npcs.instances.size())) {
            npcs.bind_logged = true;
            log_line(log, "game npc: %d/%u actors bound at frame %d", bound,
                     unsigned(npcs.instances.size()), frame);
        } else if (frame % 300 == 0) {
            log_line(log, "game npc: %d/%u actors bound at frame %d", bound,
                     unsigned(npcs.instances.size()), frame);
        }
    };

    std::vector<double> tick_ms, skin_ms, submit_ms, wait_ms, frame_ms;
    std::vector<double> pipeline_snapshot_ms, pipeline_join_ms, pipeline_cycle_ms;
    unsigned long long pipeline_begin_us = 0;
    // Per-frame skin work, for the exit line: what the dispatch had to cover and
    // how evenly the lanes split it (no clock reads inside the dispatch).
    double skin_body_vertices = 0, skin_row_vertices = 0;
    double skin_imbalance = 0, skin_imbalance_max = 0;
    size_t skin_frames = 0;
    std::vector<double> display_wait, finish_wait, vertex_done, fragment_done;
    // Live pad only: samples dropped from the front of the frame / GPU vectors
    // (labels add them back so frame numbers stay absolute). 0 on autopilot.
    size_t trimmed_frames = 0, trimmed_timing = 0;
    auto timing_log = [&](const char* label, size_t from, size_t to) {
        const auto d = percentiles(display_wait, from, to);
        const auto g = percentiles(finish_wait, from, to);
        const auto v = percentiles(vertex_done, from, to);
        const auto f = percentiles(fragment_done, from, to);
        log_line(log, "game GPU %s frames %u..%u: display_queue_finish ms %.2f/%.2f/%.2f "
            "gxm_finish %.2f/%.2f/%.2f submit_to_vertex_done %.2f/%.2f/%.2f "
            "submit_to_fragment_done %.2f/%.2f/%.2f (min/median/p99; CPU-observed "
            "notification latency, not hardware GPU duration; unavailable=-1)", label,
            unsigned(from + trimmed_timing + 1), unsigned(to + trimmed_timing), d.min,d.median,d.p99,g.min,g.median,g.p99,
            v.min,v.median,v.p99,f.min,f.median,f.p99);
    };
    uint32_t last_timing_serial = 0;
    auto collect_timing = [&]() {
        if (renderer.submitted_frames() == last_timing_serial) return;
        last_timing_serial = renderer.submitted_frames();
        display_wait.push_back(renderer.display_wait_ms());
        finish_wait.push_back(renderer.finish_wait_ms());
        vertex_done.push_back(renderer.gpu_timing().valid() ? renderer.gpu_timing().vertex_ms() : -1);
        fragment_done.push_back(renderer.gpu_timing().valid() ? renderer.gpu_timing().fragment_ms() : -1);
        if (fragment_done.size() % 300 == 0)
            timing_log("window", fragment_done.size() - 300, fragment_done.size());
    };

    tick_ms.reserve(4096);
    skin_ms.reserve(4096);
    submit_ms.reserve(4096);
    wait_ms.reserve(4096);
    frame_ms.reserve(4096);

    // The live pad needs analog sampling: in the default digital mode the
    // sticks read as centred (128) and only the buttons report.
    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
    ScenarioOptions opt = options.scenario;
    if (!options.autopilot) {
        opt.route.clear();
        opt.inputs.clear();
        opt.live_pad = true;
    }
    // Live pad `ticks 0`: unlimited play, until START+SELECT is held 1 s.
    const bool live_unlimited = !options.autopilot && opt.ticks == 0;
    if (live_unlimited) {
        opt.ticks = INT_MAX;
        if (opt.root_profile) {
            log_line(log, "game: root_profile needs a finite ticks count; off for ticks 0");
            opt.root_profile = false;
        }
    }
    if (options.max_frames > 0) opt.ticks = std::min(opt.ticks, options.max_frames);
    const int frame_cap = opt.ticks;

    GameAppStats* out = st;
    int camera_pulls = 0;
    bool directed_last_frame = false;
    int pad_errors = 0;
    int frames_stopped = 0;
    unsigned long long last_frame_us = now_us();
    unsigned long long start_us = last_frame_us;
    Camera camera;
    bool camera_ready = false;
    float first_fov_horizontal = kDefaultFovHorizontal;
    float simulation_dt = opt.dt;
    PadSample live_sample;
    double next_pad_log = 0.;
    std::unique_ptr<FILE, decltype(&std::fclose)> pad_record(
        options.pad_record && !options.autopilot ? std::fopen(AMR_VITA_DATA_ROOT "/pad.txt", "wb") : nullptr,
        &std::fclose);
    if (options.pad_record && !options.autopilot && !pad_record) {
        log_line(log, "game: could not open requested pad transcript");
        render_owner.call([&] { renderer.shutdown(); });
        return 1;
    }
    unsigned long long replay_epoch_us = 0;
    bool alice_load_attempted = false;
    uint32_t alice_world_generation = 0;
    bool alice_is_london = false;

    auto pawn_tree = [](World& world, Object* pawn) {
        const Property* mesh = world.prop_of(pawn, "Mesh");
        Object* component = nullptr;
        if (mesh && (mesh->pk == PropKind::Component || mesh->pk == PropKind::Object) &&
            pawn->props)
            std::memcpy(&component, pawn->props + mesh->offset, sizeof component);
        return animtree_runtime(world, component);
    };
    // Choose the drawn body once, after the world exists: the live AnimTree's
    // mesh (SK_AliceL for the London checkpoint) is uploaded and drawn, and the
    // .vsk file only supplies the .van fallback when the tree really fails.
    auto choose_body = [&](const ScenarioFrame& frame) {
        if (alice.body_uploaded || !alice.have_mesh) return;
        Object* pawn = frame.game ? frame.game->pawn : nullptr;
        AnimTreeRuntime* tree = pawn_tree(*frame.world, pawn);
        if (tree && tree->valid() && tree->mesh() && frame.linker) {
            AliceMesh tree_mesh;
            std::string err;
            if (alice_mesh_from_skel(*frame.linker, *tree->mesh(), &tree_mesh, &err) &&
                render_owner.call([&] { return renderer.upload_character(tree_mesh, alice.texture_dir, log); })) {
                alice.render_body = std::move(tree_mesh);
                if (pipeline) {
                    // Only the immutable skin inputs; no VM material pointers.
                    alice.render_skel.bones = tree->mesh()->bones;
                    alice.render_skel.vertices = tree->mesh()->vertices;
                }
                alice.tree_body = true;
                alice.tree_body_uploaded = true;
                alice.active = "animtree";
            } else {
                log_line(log, "game: AnimTree mesh upload failed: %s", err.c_str());
            }
        }
        if (!alice.tree_body) {
            if (!render_owner.call([&] { return renderer.upload_character(alice.mesh, alice.texture_dir, log); })) {
                log_line(log, "game: character upload failed: %s", renderer.error());
                return;
            }
            alice.render_body = alice.mesh;
            alice.active = "van";
        }
        alice.body_uploaded = true;
        renderer.set_character_visible(true);
        // The outfit bind maps must use the body actually drawn.
        for (OutfitState& outfit : alice.outfits) outfit_attach(alice.render_body, &outfit);
        if (alice.tree_body) {
            const SkelMesh* m = tree->mesh();
            log_line(log, "game alice pose source animtree: %s, idles %s, runs %s, "
                          "%llu vertices, %llu indices, %llu materials",
                     m ? m->name.c_str() : "?",
                     alice.have_idle ? "loaded" : "no", alice.have_run ? "loaded" : "no",
                     static_cast<unsigned long long>(alice.render_body.vertices.size()),
                     static_cast<unsigned long long>(alice.render_body.indices.size()),
                     static_cast<unsigned long long>(alice.render_body.materials.size()));
        } else {
            log_line(log, "game alice pose source van: no AnimTree runtime; "
                          "AliceW_Idle/AliceW_Run chosen by speed");
        }
    };

    // Wall cycle, comparable across pipeline 0/1: begin-to-begin interval minus
    // the pacing sleep taken inside that interval (REVIEW-DA-FABLE finding 2).
    std::vector<double> wall_ms;
    wall_ms.reserve(4096);
    unsigned long long wall_last_begin_us = 0, wall_last_sleep_us = 0;
    // Live pad state. `pad` is the last valid sample (neutral before the
    // first): a failed peek keeps it instead of inventing a release/press.
    SceCtrlData pad{};
    pad.lx = pad.ly = pad.rx = pad.ry = 128;
    PadSample controller;              // after quit-chord filtering or replay
    bool quit_chord_latched = false;   // START+SELECT seen; masked until both released
    bool quit_holding = false;         // both held right now
    unsigned long long quit_hold_start_us = 0;
    // Fixed live step: the wall deadline of the next tick.
    const unsigned long long live_period_us =
        static_cast<unsigned long long>(double(live_fixed_dt) * 1.0e6 + 0.5);
    unsigned long long live_deadline_us = 0;
    int live_rebases = 0;
    // The player the live button path was armed on, and for which world.
    LocalPlayer* live_player = nullptr;
    uint32_t live_generation = 0;
    int live_settle_frames = 0;
    bool live_input_unlocked = false;
    opt.frames.ui_input = [&](const ScenarioFrame& frame) {
        if (options.autopilot) return true;
        if (live_fixed) {
            // Pace before sampling, so the pad is as fresh as possible. A frame
            // later than one period (startup, a load, a hitch) rebases the
            // deadline instead of bursting ticks to catch up.
            const unsigned long long now = now_us();
            if (!live_deadline_us || now > live_deadline_us + live_period_us) {
                if (live_deadline_us) ++live_rebases;
                live_deadline_us = now;
            } else if (now < live_deadline_us) {
                sceKernelDelayThread(static_cast<unsigned int>(live_deadline_us - now));
                wall_last_sleep_us = now_us() - now;
            }
            live_deadline_us += live_period_us;
        }
        SceCtrlData sample{};
        const bool pad_ok = sceCtrlPeekBufferPositive(0, &sample, 1) > 0;
        if (pad_ok) pad = sample;
        else ++pad_errors;
        // Clean quit: START+SELECT held together for 1 s of wall time. A failed
        // peek preserves the last sample for ordinary input but resets the quit
        // timer so stale reads cannot complete the chord. From the first frame
        // both are down until a valid read sees both up, neither reaches UI/gameplay.
        constexpr uint32_t kChord = SCE_CTRL_START | SCE_CTRL_SELECT;
        const uint32_t chord_held = pad.buttons & kChord;
        const unsigned long long now = now_us();
        if (pad_ok && chord_held == kChord) {
            if (!quit_holding) {
                quit_holding = true;
                quit_hold_start_us = now;
                if (!quit_chord_latched)
                    log_line(log, "game: START+SELECT held at frame %d; hold 1 s to quit",
                             frame.frame);
            }
            quit_chord_latched = true;
            if (now - quit_hold_start_us >= kQuitHoldUs) {
                log_line(log, "game: START+SELECT held %.2f s at frame %d, stopping",
                         double(now - quit_hold_start_us) / 1.0e6, frame.frame);
                frames_stopped = frame.frame;
                if (frame.player) frame.player->release_live_keys();
                return false;
            }
        } else {
            quit_holding = false;
            if (pad_ok && !chord_held) quit_chord_latched = false;
        }
        // The hardware quit chord remains available during a replay. Every
        // other control comes from one source for both UI and gameplay.
        bool start = false;
        if (recorded.empty()) {
            const uint32_t held = quit_chord_latched ? pad.buttons & ~kChord : pad.buttons;
            controller.lx = pad.lx; controller.ly = pad.ly;
            controller.rx = pad.rx; controller.ry = pad.ry;
            controller.buttons = live_pad_buttons(held);
            start = (held & SCE_CTRL_START) != 0;
        } else {
            if (size_t(frame.frame) >= recorded.size()) return false;
            controller = recorded[size_t(frame.frame)];
        }
        const uint32_t ui_held = pad_ui_buttons(controller.buttons, controller.lx, controller.ly,
                                                controller.rx, controller.ry, start);
        frame.world->ui().set_buttons(ui_held);
        return true;
    };
    particles::VisualFrame particle_frame;
    std::optional<particles::VisualSimulator> particle_sim(std::in_place);
    auto begin = [&](const ScenarioFrame& frame, float* dt) -> bool {
        {
            const unsigned long long t = now_us();
            if (wall_last_begin_us)
                wall_ms.push_back(double(t - wall_last_begin_us - wall_last_sleep_us) / 1000.0);
            wall_last_begin_us = t;
            wall_last_sleep_us = 0;
        }
        if (frame.frame >= frame_cap) {
            if (!options.autopilot && frame.player) frame.player->release_live_keys();
            return false;
        }
        if (options.scenario.stream_probe == "warm") {
            if (frame.frame == 60) host.phase_done("warm_initial", 0, host.heap());
            if (frame.frame == 180) host.phase_done("warm_reentry", 0, host.heap());
        }
        const bool new_world = frame.world && alice_world_generation != frame.world->generation();
        const bool upload_alice = frame.world && frame.game && frame.game->pawn &&
            (new_world || !alice_load_attempted);
        // call() drains the prior render job, then the owner retires the GPU.
        // Also invalidate an NPC-only ring if a pawn appears after world entry.
        if ((new_world && alice_world_generation) || upload_alice)
            render_owner.call([&] { renderer.reset_character(); });
        if (new_world) {
            particle_sim.emplace();
            particle_frame.batches.clear();
            particle_frame.vertices.clear();
            particle_frame.pixels = 0;
            alice_world_generation = frame.world->generation();
            alice_load_attempted = alice_is_london = false;
            alice.have_mesh = alice.have_idle = alice.have_run = false;
            alice.body_uploaded = alice.tree_body = alice.tree_body_uploaded = false;
            alice.time = 0.f;
            alice.running = false;
            alice.active = "none";
            alice.outfits.clear();
            next_pad_log = 0.;
        }
        if (upload_alice) {
            alice_load_attempted = true;
            const AliceOutfit outfit = alice_outfit_for_world(
                *frame.world, frame.game->pawn, frame.game->game);
            alice_is_london = outfit == AliceOutfit::London;
            log_line(log, "game alice costume %s: bInLondon %d, AliceArcheTypeID %d",
                     alice_outfit_name(outfit),
                     frame.world->get_bool(frame.game->pawn, "bInLondon") ? 1 : 0,
                     frame.game->game
                         ? int(frame.world->get_byte(frame.game->game, "AliceArcheTypeID"))
                         : -1);
            if (!load_alice(alice_is_london) && alice_is_london) {
                log_line(log, "game: London costume missing, falling back to Wonderland");
                alice_is_london = false;
                load_alice(false);
            }
            choose_body(frame);
        }
        if (!npcs.attempted) {
            npcs.attempted = true;
            load_npcs();
            log_render_memory("actors_ready");
        }
        if (frame.world) bind_npcs(*frame.world, frame.frame);
        if (options.autopilot && options.pace_autopilot) {
            if (frame.frame == 0) replay_epoch_us = now_us();
            const auto target = replay_epoch_us + static_cast<unsigned long long>(
                double(frame.frame) * double(options.scenario.dt) * 1.0e6);
            const auto before = now_us();
            if (target > before) {
                sceKernelDelayThread(static_cast<unsigned int>(target - before));
                wall_last_sleep_us = now_us() - before;
            }
        }
        const unsigned long long now = now_us();
        if (options.autopilot) {
            *dt = options.scenario.dt;
        } else {
            if (live_fixed) {
                *dt = live_fixed_dt;  // paced in ui_input; never a catch-up step
            } else {
                float real = float(double(now - last_frame_us) / 1.0e6);
                if (real < kMinFrameDt) real = kMinFrameDt;
                if (real > kMaxFrameDt) real = kMaxFrameDt;
                *dt = real;
            }
            if (frame.player) {
                // Arm the full-button path on every new player or world (death
                // reload, chapter travel); keys held across it need a re-press.
                const uint32_t generation = frame.world ? frame.world->generation() : 0;
                if (frame.player != live_player || generation != live_generation) {
                    frame.player->release_live_keys();
                    frame.player->use_live_buttons(true);
                    live_player = frame.player;
                    live_generation = generation;
                    live_settle_frames = 0;
                    live_input_unlocked = false;
                    log_line(log, "game: live pad armed at frame %d (world generation %u)",
                             frame.frame, unsigned(generation));
                }
                const uint32_t buttons = controller.buttons;
                if (live_settle_frames < kLiveInputSettleFrames) {
                    // Startup / reload lock: 30 full settled gameplay ticks with
                    // neutral sticks. Run apply_pad with neutral input on gameplay
                    // ticks so live camera and braking initialize on tick 0, then
                    // block any held buttons until a fresh press after unlock.
                    live_sample = PadSample{};
                    live_sample.dt = *dt;
                    if (frame.gameplay_tick) {
                        frame.player->apply_pad(live_sample);
                        if (frame.game && frame.game->pawn) ++live_settle_frames;
                    }
                    frame.player->apply_live_keys(buttons, false);
                } else {
                    if (!live_input_unlocked) {
                        live_input_unlocked = true;
                        log_line(log, "game: live input unlocked at frame %d", frame.frame);
                    }
                    live_sample = PadSample{*dt, controller.lx, controller.ly, controller.rx, controller.ry,
                                            (buttons & kLivePadSquare) != 0, false};
                    live_sample.buttons = buttons;
                    // Gameplay ticks take sticks + buttons; paused / UI-captured
                    // ticks deliver no press and release every held key.
                    const auto action = frame.gameplay_tick ? frame.player->apply_pad(live_sample)
                                                            : ContextActionResult{};
                    if (!frame.gameplay_tick) frame.player->apply_live_keys(buttons, false);
                    if (action.changed)
                        log_line(log, "game: context %s accepted %d dispatched %d script_ok %d started %d",
                                 action.pressed ? "press" : "release", action.accepted,
                                 action.dispatched, action.script_ok, action.context_started);
                }
                if (pad_record) std::fprintf(pad_record.get(), "%.9g %d %d %d %d %d 0x%x\n",
                    double(*dt), live_sample.lx,live_sample.ly,live_sample.rx,live_sample.ry,
                    int(live_sample.context_down), unsigned(live_sample.buttons));
            }
        }
        simulation_dt = *dt;
        last_frame_us = now;
        if (pipeline) {
            pipeline_begin_us = now_us();
            if (frame.frame < 4 || frame.frame % 300 == 0)
                log_line(log, "pipeline tick begin f%d render busy %d (lead at most 1)",
                    frame.frame, int(render_owner.busy()));
        }
        return true;
    };

    auto update_particles = [&](const std::vector<particles::VisualCommand>& commands,
                                const Camera& camera, bool camera_ready, int frame) {
        if (!options.scenario.particle_vis && !options.scenario.particle_vis_probe) return;
        const uint64_t start = now_us();
        if (options.scenario.particle_vis) {
            particle_sim->advance(commands,[&](const auto& a, const auto& b) {
                alice.skin_workers.run_auxiliary(a,b);
            });
        }
        particle_frame.vertices.clear();
        particle_frame.batches.clear();
        particle_frame.pixels = 0;
        if (camera_ready && particle_draw) {
            const auto view = renderer.particle_view(camera);
            if (options.scenario.particle_vis_probe)
                particles::build_particle_probe(view,options.scenario.particle_probe,particle_frame);
            else particle_sim->build(view,particle_frame);
        }
        const auto stats = particle_sim->stats();
        if (frame % 300 == 0 || (options.scenario.particle_blade_probe && stats.swing_samples)) {
            log_line(log,"particles f%d live %u shed %u draws %u prep_us %u blade_samples %u",
                     frame,unsigned(stats.live),unsigned(stats.shed),unsigned(particle_frame.batches.size()),
                     unsigned(now_us()-start),unsigned(stats.swing_samples));
        }
    };
    const bool contact_enabled = options.contact_shadow && w1_scene;
    log_line(log, "render: player contact shadow %d", int(contact_enabled && options.alice_draw));
    auto ground_contact = [](Vec3 loc, float sole, float radius) -> ContactShadow {
        CollisionWorld* cw = movement_collision_for(loc);
        if (!cw) return {};
        const Vec3 end{loc.x, loc.y, sole - kContactReach};
        SweepHit hit;
        if (!cw->line_trace(loc, end, Vec3{0,0,0}, &hit)) return {};
        const float point[3] = {hit.location.x, hit.location.y, hit.location.z};
        const float normal[3] = {hit.normal.x, hit.normal.y, hit.normal.z};
        return project_contact(point, normal, sole, radius);
    };
    auto mesh_contact = [&](const Mat4& basis, float radius) {
        // The meeting tracks and the Doom pawn's mesh origin are at foot
        // height. The simulation pawn stays behind during the meeting.
        const float sole = basis.m[14];
        return ground_contact({basis.m[12], basis.m[13], sole + 64.f}, sole, radius);
    };
    auto pawn_contact = [&](World& world, Object* pawn) -> ContactShadow {
        const Vec3 loc = world.get_vec(pawn, "Location");
        const Property* field = world.prop_of(pawn, "CollisionComponent");
        Object* component = nullptr;
        if (field && pawn->props && (field->pk == PropKind::Component || field->pk == PropKind::Object))
            std::memcpy(&component, pawn->props + field->offset, sizeof component);
        const float h = component ? world.get_float(component, "CollisionHeight") : 0.f;
        const float r = component ? world.get_float(component, "CollisionRadius") : 0.f;
        const float sole = loc.z - (h > .5f ? h : kDefaultCollisionHalfHeight);
        return ground_contact(loc, sole, r > .5f ? r : kDefaultCollisionRadius);
    };
    struct RenderSnapshot {
        Camera camera;
        MeetingFrame meeting;
        ContactFrame contact;
        std::vector<particles::VisualCommand> particle_commands;
        std::vector<SceneBindingState> bindings;
        std::vector<BoneXform> body_pose, fallback_pose;
        std::vector<NpcSkinJob> jobs;
        CombatFrame combat;
        std::vector<UiView> ui;
        std::string language;
        std::vector<size_t> rows;
        std::vector<uint8_t> visible;
        Mat4 body_world;
        int frame = 0, culled = 0;
        bool body = false, tree = false, fallback = false, ready = false;
        float speed = 0;
        double tick = 0;
        const char* pose = "none";
    } snapshots[2];
    int meeting_alice = 0, meeting_cat = 0;
    // At shutdown the output thread can keep submitting silence while the game
    // serializes the replay. Sample during play to separate those two effects.
    struct OutputSample {
        int tick;
        unsigned long long us;
        AudioOutStats stats;
    };
    std::vector<OutputSample> output_samples;
    const bool cadence = options.presentation.log == PresentationOptions::Log::Cadence;
    if (cadence) output_samples.reserve(Renderer::kCadenceFrames / 30 + 2);
    auto pipeline_windows = [&] {
        const size_t n = skin_ms.size();
        if (!pipeline || !n || n % 300) return;
        const auto t = percentiles(tick_ms, n-300, n);
        const auto s = percentiles(skin_ms, n-300, n);
        const auto sub = percentiles(submit_ms, n-300, n);
        const auto w = percentiles(wait_ms, n-300, n);
        const auto f = percentiles(frame_ms, n-300, n);
        const auto snapshot = percentiles(pipeline_snapshot_ms, n-300, n);
        const auto join = percentiles(pipeline_join_ms, n-300, n);
        const auto cycle = percentiles(pipeline_cycle_ms, n-300, n);
        log_line(log, "pipeline frames %u..%u: tick %.2f/%.2f/%.2f skin %.2f/%.2f/%.2f "
            "submit %.2f/%.2f/%.2f wait %.2f/%.2f/%.2f CPU-work-max %.2f/%.2f/%.2f "
            "(min/median/p99; max(tick,render), excludes pacing and snapshot)", unsigned(n-299+trimmed_frames), unsigned(n+trimmed_frames),
            t.min,t.median,t.p99,s.min,s.median,s.p99,sub.min,sub.median,sub.p99,
            w.min,w.median,w.p99,f.min,f.median,f.p99);
        log_line(log, "pipeline game frames %u..%u snapshot %.3f/%.3f/%.3f join %.3f/%.3f/%.3f "
            "cycle %.3f/%.3f/%.3f ms (min/median/p99; tick+join+snapshot, excludes pacing)",
            unsigned(n-299+trimmed_frames),unsigned(n+trimmed_frames),snapshot.min,snapshot.median,snapshot.p99,
            join.min,join.median,join.p99,cycle.min,cycle.median,cycle.p99);
    };
    auto end = [&](const ScenarioFrame& frame, double tick_ms_value) -> bool {
        const int tick = frame.frame + 1;
        if (cadence && (tick == 1 || tick % 30 == 0 || tick == opt.ticks) &&
            output_samples.size() < output_samples.capacity())
            output_samples.push_back({tick, now_us(), audio_out_stats()});
        const auto join_start = pipeline ? now_us() : 0;
        render_owner.wait(); // tick N already overlapped render N-1; bound lead to one
        const double join_ms = pipeline ? double(now_us()-join_start)/1000. : 0.;
        pipeline_windows();
        if (!options.autopilot) {
            // The render owner is idle here (joined above), so its vectors can move.
            trimmed_frames += trim_telemetry(tick_ms, {&tick_ms, &skin_ms, &submit_ms, &wait_ms,
                &frame_ms, &pipeline_snapshot_ms, &pipeline_join_ms, &pipeline_cycle_ms, &wall_ms});
            trimmed_timing += trim_telemetry(fragment_done,
                {&display_wait, &finish_wait, &vertex_done, &fragment_done});
        }
        if (pipeline) pipeline_join_ms.push_back(join_ms);
        World& world = *frame.world;
        Object* pawn = frame.game ? frame.game->pawn : nullptr;
        const unsigned long long frame_start = now_us();
        tick_ms.push_back(tick_ms_value);
        // Streaming can clear every AnimTree runtime during world.tick.
        // Look up Alice after the tick and keep the pointer on the game thread.
        AnimTreeRuntime* tree = alice.tree_body_uploaded
            ? pawn_tree(world, pawn) : nullptr;

        Matinee* matinee = w1_scene && world.kismet() ? world.kismet()->matinee() : nullptr;
        Matinee::DirectorSample shot;
        Object* target = nullptr;
        Vec3 position{};
        if (matinee) matinee->director_view(position, &target, &shot);

        if (!options.autopilot && frame.player) {
            PlayerCameraPOV pov;
            if (!frame.player->camera_pov(&pov)) {
                log_line(log, "game: invalid script camera POV at frame %d", frame.frame);
                return false;
            }
            camera.x = pov.location.x; camera.y = pov.location.y; camera.z = pov.location.z;
            camera.yaw = ue_rotator_to_radians(pov.rotation.yaw);
            camera.pitch = ue_rotator_to_radians(pov.rotation.pitch);
            camera.fov_y = camera_vertical_fov(pov.fov, 960.f / 544.f);
            camera.znear = 16.f; camera.zfar = 20000.f;
            first_fov_horizontal = pov.fov;
            camera_ready = true;
            Object* cam = frame.player->player_camera();
            renderer.set_character_visible(!world.get_bool(pawn, "bHidden") &&
                                           !world.get_bool(cam, "bAliceHidden"));
            if (world.time() >= next_pad_log) {
                log(frame.player->pad_diagnostic(frame.frame, live_sample).c_str());
                next_pad_log = world.time() + 1.;
            }
            if (AudioRuntime* audio = audio_instance())
                audio->set_listener(pov.location, camera.yaw, camera.pitch);
        } else {
            // Camera: the control rotation and the pawn's eye, then the preset
            // offset pulled in by a level trace so walls are never crossed.
            float yaw = 0.0f, pitch = 0.0f;
            float eye = 64.0f;
            float fov_horizontal = kDefaultFovHorizontal;
            float closest = kDefaultClosest;
            if (pawn) {
                eye = world.get_float(pawn, "BaseEyeHeight");
                if (!(eye > 0.0f)) eye = 64.0f;
                const Rot3 prot = world.get_rot(pawn, "Rotation");
                yaw = ue_rotator_to_radians(prot.yaw);
                int view_pitch_min = int(world.get_float(pawn, "ViewPitchMin"));
                int view_pitch_max = int(world.get_float(pawn, "ViewPitchMax"));
                if (view_pitch_max <= view_pitch_min) {
                    view_pitch_min = kDefaultViewPitchMin;
                    view_pitch_max = kDefaultViewPitchMax;
                }
                int pitch_rot = 0;
                if (frame.game->player_controller) {
                    pitch_rot = world.get_rot(frame.game->player_controller, "Rotation").pitch;
                }
                if (pitch_rot < view_pitch_min) pitch_rot = view_pitch_min;
                if (pitch_rot > view_pitch_max) pitch_rot = view_pitch_max;
                pitch = ue_rotator_to_radians(pitch_rot);
            }
            if (frame.game && frame.game->player_camera) {
                Object* cam = frame.game->player_camera;
                const float f = world.get_float(cam, "DefaultFOV");
                if (f > 1.0f) fov_horizontal = f;
                const float c = world.get_float(cam, "ClosestCameraThreshold");
                if (c > 1.0f) closest = c;
            }
            first_fov_horizontal = fov_horizontal;
            if (pawn) {
                const Vec3 loc = world.get_vec(pawn, "Location");
                const Vec3 pivot{loc.x, loc.y, loc.z + eye};
                Vec3 desired = camera_offset_position(pivot, yaw, pitch, kViewOffsetBack,
                                                       kViewOffsetRight, kViewOffsetUp);
                // Autopilot otherwise keeps following Alice throughout a cut.
                // Take the live Director's transform without changing the POV
                // cache used for movement and streaming. Live pad already runs
                // the cooked camera scripts above.
                bool directed = false;
                if (target && world.is_live(target)) {
                    const float angle = world.get_float(target, "FOVAngle");
                    if (angle > 1.f && angle < 179.f) {
                        const Rot3 rot = world.get_rot(target, "Rotation");
                        desired = position;
                        yaw = ue_rotator_to_radians(rot.yaw);
                        pitch = ue_rotator_to_radians(rot.pitch);
                        fov_horizontal = angle;
                        directed = true;
                    }
                }
                if (directed != directed_last_frame) {
                    log_line(log, "render director f%d active %d", frame.frame, int(directed));
                    directed_last_frame = directed;
                }
                CollisionWorld* cw = directed ? nullptr : movement_collision_for(pivot);
                if (directed) {
                    renderer.set_character_visible(!world.get_bool(pawn, "bHidden"));
                } else if (w1_scene && cw) {
                    const auto view = w1_follow_view(*cw, pivot, yaw, pitch, kViewOffsetBack,
                                                     kViewOffsetRight, kViewOffsetUp);
                    desired = view.position;
                    pitch = view.pitch;
                    renderer.set_character_visible(!view.hide_player);
                    if (view.fraction < 1.f) ++camera_pulls;
                } else if (cw) {
                    SweepHit hit;
                    if (cw->line_trace(pivot, desired, Vec3{0, 0, 0}, &hit)) {
                        float t = hit.time - 0.03f;
                        if (t < 0.0f) t = 0.0f;
                        desired = Vec3{pivot.x + (desired.x - pivot.x) * t,
                                       pivot.y + (desired.y - pivot.y) * t,
                                       pivot.z + (desired.z - pivot.z) * t};
                        if (camera_pulls == 0)
                            log_line(log,
                                     "game camera first pull at frame %d: t %.3f at "
                                     "(%.1f %.1f %.1f) normal (%.2f %.2f %.2f) %s; "
                                     "pivot (%.1f %.1f %.1f)",
                                     frame.frame, double(hit.time), hit.location.x, hit.location.y,
                                     hit.location.z, double(hit.normal.x), double(hit.normal.y),
                                     double(hit.normal.z), collision_source_name(hit.source),
                                     pivot.x, pivot.y, pivot.z);
                        ++camera_pulls;
                    }
                }
                // ClosestCameraThreshold keeps the near plane out of the character.
                const float dx = desired.x - pivot.x, dy = desired.y - pivot.y,
                            dz = desired.z - pivot.z;
                const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
                if (!w1_scene && dist > 1e-3f && dist < closest) {
                    const float s = closest / dist;
                    desired = Vec3{pivot.x + dx * s, pivot.y + dy * s, pivot.z + dz * s};
                }
                camera.x = desired.x;
                camera.y = desired.y;
                camera.z = desired.z;
                camera.yaw = yaw;
                camera.pitch = pitch;
                camera.fov_y = camera_vertical_fov(fov_horizontal, 960.0f / 544.0f);
                camera.znear = 16.0f;
                camera.zfar = 20000.0f;
                camera_ready = true;
                // Stable frame IDs make a timed capture comparable to host replay.
                if (frame.frame == 0 || (frame.frame + 1) % 30 == 0) {
                    const Vec3 offset{camera.x - pivot.x, camera.y - pivot.y, camera.z - pivot.z};
                    log_line(log, "render pose f%d pawn (%.2f %.2f %.2f) camera (%.2f %.2f %.2f) "
                             "yaw/pitch (%.6f %.6f) fovy %.6f near/far %.1f/%.1f boom %.2f",
                             frame.frame, loc.x, loc.y, loc.z, camera.x, camera.y, camera.z,
                             camera.yaw, camera.pitch, camera.fov_y, camera.znear, camera.zfar,
                             std::sqrt(offset.x*offset.x + offset.y*offset.y + offset.z*offset.z));
                }
                if (AudioRuntime* audio = audio_instance())
                    audio->set_listener(Vec3{camera.x, camera.y, camera.z}, camera.yaw, camera.pitch);
            }

        }

        RenderSnapshot& snap = snapshots[unsigned(frame.frame) & 1];
        auto& meeting = snap.meeting;
        meeting.alice.clear();
        meeting.cat.clear();
        if (matinee && shot.data && npcs.cat_mesh >= 0) {
            sample_meeting(*matinee, shot, npcs.meeting, alice.render_body,
                           npcs.meshes[size_t(npcs.cat_mesh)], &meeting);
        }
        const bool meeting_body = !meeting.alice.empty() && alice.tree_body && tree &&
                                  tree->mesh() && meeting.alice.size() == tree->mesh()->bones.size();
        if (meeting_body) {
            renderer.set_character_visible(true);
            ++meeting_alice;
        }
        if (!meeting.cat.empty()) ++meeting_cat;
        ContactFrame contact;
        if (contact_enabled && options.alice_draw && pawn)
            contact.slots[0] = meeting_body ? mesh_contact(meeting.alice_world, kDefaultCollisionRadius)
                                            : pawn_contact(world, pawn);
        auto meeting_job = [&](size_t row, const Frustum& view, std::vector<NpcSkinJob>& jobs,
                               std::vector<uint8_t>& visible, std::vector<size_t>* rows) {
            if (meeting.cat.empty()) return;
            const size_t mesh = size_t(npcs.instances[row].mesh);
            const auto sphere = npc_world_sphere(npcs.bounds[mesh], meeting.cat_world);
            if (camera_ready && !sphere_in_frustum(view, sphere.center, sphere.radius)) return;
            if (!renderer.npc_vertices(row) ||
                renderer.npc_vertex_capacity(row) < npcs.meshes[mesh].vertices.size()) return;
            NpcSkinJob job;
            job.mesh = &npcs.meshes[mesh];
            job.world = meeting.cat_world;
            // Both Cat meshes use the same feet. Only the body casts.
            if (contact_enabled && options.npc_draw && mesh == size_t(npcs.cat_mesh))
                contact.add(mesh_contact(job.world, 40.f));
            job.component_pose = &meeting.cat;
            job.write_normals = options.skin_normals;
            if (rows) rows->push_back(row);
            else job.dst = renderer.npc_vertices(row);
            jobs.push_back(job);
            visible[row] = 1;
        };
        auto complete_contacts = [&](const CombatFrame& combat) {
            if (!contact_enabled) return;
            if (options.npc_draw && !npcs.combat.empty()) {
                for (size_t i = 0; i < kCombatPawnSlots && contact.count < ContactFrame::capacity; ++i) {
                    if (combat.slots[i].mesh < 0) break;
                    contact.add(mesh_contact(combat.slots[i].world, 50.f));
                }
            }
            if (opt.root_profile && frame.frame % 300 == 0)
                log_line(log, "render contact f%d opacity %.3f npcs %d", frame.frame,
                         double(contact.slots[0].opacity), contact.count - 1);
        };
        if (pipeline) {
            snap.body_pose.clear(); snap.fallback_pose.clear(); snap.jobs.clear(); snap.rows.clear();
            snap.body = snap.tree = snap.fallback = false; snap.culled = 0;
            snap.frame = frame.frame; snap.tick = tick_ms_value;
            snap.camera = camera; snap.ready = camera_ready;
            if (options.scenario.particle_vis && world.particle_life())
                world.particle_life()->take_visual_commands(snap.particle_commands);
            const Streaming* stream = streaming_instance();
            const StreamingState* streaming = stream ? &stream->state() : nullptr;
            snap.bindings = renderer.capture_scene(world, streaming);
            const Vec3 vel = pawn ? world.get_vec(pawn, "Velocity") : Vec3{0,0,0};
            snap.speed = std::sqrt(vel.x*vel.x + vel.y*vel.y + vel.z*vel.z);
            const Frustum frustum = frustum_from_camera(camera, 960.f/544.f);
            snap.visible.assign(npcs.instances.size(), 0);
            for (size_t i = 0; i < npcs.instances.size(); ++i) {
                const auto& inst = npcs.instances[i];
                if (inst.meeting) {
                    meeting_job(i, frustum, snap.jobs, snap.visible, &snap.rows);
                    continue;
                }
                if (!inst.actor || inst.mesh < 0 ||
                    (streaming && !inst.level.empty() && !streaming->is_visible(inst.level)) ||
                    world.get_bool(inst.actor, "bHidden") || world.get_bool(inst.actor, "bHiddenGame")) continue;
                const auto& mesh = npcs.meshes[size_t(inst.mesh)];
                if (!renderer.npc_vertices(i) || renderer.npc_vertex_capacity(i) < mesh.vertices.size()) continue;
                float scale = world.get_float(inst.actor, "DrawScale");
                if (!(scale > 0)) scale = 1;
                const Mat4 matrix = alice_actor_matrix_scaled(world.get_vec(inst.actor, "Location"),
                    world.get_rot(inst.actor, "Rotation").yaw, scale);
                const auto sphere = npc_world_sphere(npcs.bounds[size_t(inst.mesh)], matrix);
                if (camera_ready && !sphere_in_frustum(frustum, sphere.center, sphere.radius)) {
                    ++snap.culled; continue;
                }
                NpcSkinJob job; job.mesh = &mesh; job.world = matrix;
                job.bind = &npcs.bind_pose; job.write_normals = options.skin_normals;
                if (inst.anim >= 0 && size_t(inst.anim) < npcs.anims.size()) {
                    job.clip = &npcs.anims[size_t(inst.anim)];
                    job.time = float(world.time()) * inst.rate;
                    if (job.clip->duration > 1e-4f) job.time += inst.phase * job.clip->duration;
                }
                snap.jobs.push_back(job); snap.rows.push_back(i); snap.visible[i] = 1;
            }
            snapshot_combat(world, pawn, frame.game ? frame.game->player_camera : nullptr,
                            camera_ready ? &frustum : nullptr, snap.combat,
                            snap.jobs, snap.visible, &snap.rows);
            complete_contacts(snap.combat);
            snap.contact = contact;
            snap.culled += int(snap.combat.culled_pawns);
            snap.body = pawn && alice.have_mesh && alice.body_uploaded && renderer.character_vertices();
            if (snap.body) {
                snap.body_world = meeting_body ? meeting.alice_world : combat_alice_body_matrix(world, pawn);
                if (meeting_body) {
                    snap.body_pose.swap(meeting.alice);
                    snap.tree = true; alice.active = "meeting"; ++out->pose_van_frames;
                } else if (alice.tree_body && tree && tree->render_bones(&snap.body_pose, true)) {
                    snap.tree = true; alice.active = "animtree"; ++out->pose_animtree_frames;
                } else {
                    if (alice.tree_body)
                        log_line(log, "game alice: AnimTree pose failed at frame %d; "
                                      "using the .van fallback", frame.frame);
                    alice.tree_body = false; alice.active = "van";
                    const bool running = snap.speed > 20.f;
                    if (running != alice.running) { alice.running = running; alice.time = 0; ++alice.switches; }
                    const AliceAnim* anim = running && alice.have_run ? &alice.run :
                        !running && alice.have_idle ? &alice.idle : alice.have_run ? &alice.run :
                        alice.have_idle ? &alice.idle : nullptr;
                    if (anim) {
                        alice.time += simulation_dt * std::min(2.f,std::max(.5f,snap.speed/340.f));
                        alice_pose(alice.mesh, *anim, alice.time, true, true, &snap.fallback_pose);
                        snap.fallback = true; ++out->pose_van_frames;
                    }
                    if (!tree || !tree->component_bones(&snap.body_pose)) snap.body_pose.clear();
                }
            }
            snap.ui = world.ui().runtime().views();
            snap.language = world.ui().language();
            snap.pose = alice.active;
            pipeline_snapshot_ms.push_back(double(now_us()-frame_start)/1000.);
            // No World/Object/VM/Streaming/AnimTree reads below this handoff.
            render_owner.submit([&, snapshot = &snap] {
                auto& s = *snapshot;
                const auto render_start = now_us();
                if (!renderer.prepare_skin_slot(unsigned(s.frame) & 1))
                    throw std::runtime_error("pipeline skin ring allocation failed");
                apply_combat(s.combat);
                double wait = double(now_us()-render_start)/1000.;
                const auto skin_start = now_us();
                for (size_t i=0; i<s.jobs.size(); ++i) s.jobs[i].dst = renderer.npc_vertices(s.rows[i]);
                // Synthetic compute only: immutable NPC mesh, disjoint cached
                // destinations, same dispatch/barrier, no actor or draw added.
                const size_t real_jobs=s.jobs.size();
                const int copies=std::max(0,std::min(32,options.skin_stress));
                if(copies && !npcs.meshes.empty()) {
                    const auto& mesh=npcs.meshes.front();
                    alice.stress_vertices.resize(size_t(copies));
                    for(auto& vertices:alice.stress_vertices) {
                        vertices.resize(mesh.vertices.size());
                        NpcSkinJob job; job.mesh=&mesh; job.world=alice_actor_matrix({0,0,0},0);
                        job.dst=vertices.data(); job.write_normals=options.skin_normals;
                        if(!npcs.anims.empty()) { job.clip=&npcs.anims.front(); job.time=float(s.frame)/30.f; }
                        s.jobs.push_back(job);
                    }
                    if(s.frame==1) log_line(log,"skin stress: %d copies, %u extra vertices, cached output, not drawn",
                        copies,unsigned(mesh.vertices.size()*copies));
                }
                bool dispatched = false;
                if (s.body) {
                    auto dst = renderer.character_vertices();
                    const size_t count = std::min(alice.render_body.vertices.size(), renderer.character_vertex_capacity());
                    if (s.fallback) {
                        // The .van mesh can be smaller than the tree body that sized `count`.
                        const size_t van_count = std::min(count, alice.mesh.vertices.size());
                        alice_skin_palette(alice.mesh, s.fallback_pose, s.body_world, &alice.palette);
                        std::vector<float> normals;
                        if (options.skin_normals) alice_normal_palette(alice.palette, &normals);
                        alice_skin_vertices_range(alice.mesh, alice.palette, normals, dst, 0, van_count, options.skin_normals);
                    }
                    for (size_t part=0; part<alice.outfits.size(); ++part) {
                        alice.outfits[part].dst = renderer.character_part_vertices(part);
                        alice.outfits[part].dst_capacity = renderer.character_part_capacity(part);
                    }
                    // Each slot receives fresh normals: alternating frame parity
                    // would otherwise leave one slot permanently stale.
                    alice.skin_workers.draw(s.tree ? &alice.render_skel : nullptr, s.body_pose,
                        alice.render_body, s.body_world, dst, count, &alice.outfits,
                        options.skin_normals, &s.jobs);
                    dispatched = true;
                }
                if (!dispatched && !s.jobs.empty()) alice.skin_workers.skin_npcs(s.jobs);
                renderer.set_npc_visible(s.visible);
                const int skinned = int(real_jobs);
                if (!npcs.instances.empty() || !npcs.combat.empty()) {
                    if (skinned) ++out->npc_draw_frames;
                    ++npcs.stat_frames; npcs.stat_skinned += skinned; npcs.stat_culled += s.culled;
                    npcs.stat_skinned_min = std::min(npcs.stat_skinned_min, skinned);
                    npcs.stat_skinned_max = std::max(npcs.stat_skinned_max, skinned);
                    npcs.stat_culled_max = std::max(npcs.stat_culled_max, s.culled);
                    if (skinned<16) ++npcs.hist_skinned[skinned];
                    if (s.culled<16) ++npcs.hist_culled[s.culled];
                }
                for (size_t i=0;i<s.jobs.size();++i) {
                    const auto& job=s.jobs[i];
                    skin_row_vertices += double(job.mesh->vertices.size());
                    if (i<real_jobs && job.write_normals) ++npcs.normal_frames;
                }
                if (s.body) {
                    skin_body_vertices += double(renderer.character_vertex_capacity());
                    for (const auto& part : alice.outfits) if (part.ok) skin_body_vertices += double(part.count());
                }
                size_t lo = alice.skin_workers.lane_load(0), hi = lo;
                for (unsigned lane=1; lane<alice.skin_workers.participants(); ++lane) {
                    lo = std::min(lo,alice.skin_workers.lane_load(lane));
                    hi = std::max(hi,alice.skin_workers.lane_load(lane));
                }
                skin_imbalance += double(hi-lo); skin_imbalance_max = std::max(skin_imbalance_max,double(hi-lo));
                ++skin_frames;
                const double skin = double(now_us()-skin_start)/1000.;
                update_particles(s.particle_commands,s.camera,s.ready,s.frame);
                const auto wait_start = now_us();
                renderer.wait_previous_frame(); // retire N-1 before rewriting single UI/scene streams
                collect_timing();
                wait += double(now_us()-wait_start)/1000.;
                const auto submit_start = now_us();
                if (s.ready) {
                    char overlay[256];
                    overlay[0] = '\0';
                    if (options.hud_debug) std::snprintf(overlay,sizeof overlay,
                        "F%d PIPE1 LAG1 SLOT%d\nTICK %.1f SKIN %.1f SUBMIT %.1f WAIT %.1f\n"
                        "POS %.0f %.0f %.0f SPEED %.0f\nPOSE %s DRAWS %d", s.frame,s.frame&1,
                        s.tick,skin,submit_ms.empty()?0.:submit_ms.back(),wait,
                        s.camera.x,s.camera.y,s.camera.z,double(s.speed),s.pose,renderer.stats().draws);
                    renderer.apply_scene_snapshot(s.bindings);
                    renderer.draw_frame(s.camera,options.hud_debug ? overlay : nullptr,
                                        particle_draw?&particle_frame:nullptr,
                                        options.scenario.particle_vis_probe,&s.ui,&s.language,&s.contact);
                }
                const double submit = double(now_us()-submit_start)/1000.;
                skin_ms.push_back(skin); wait_ms.push_back(wait); submit_ms.push_back(submit);
                frame_ms.push_back(std::max(s.tick, double(now_us()-render_start)/1000.));
            });
            pipeline_cycle_ms.push_back(double(now_us()-pipeline_begin_us)/1000.);
            return true;
        }

        // Pose: the live AnimTree first, the .van fallback otherwise. Both
        // produce component-space vertices; the actor matrix places them at the
        // feet with the mesh's own -90 degree RotOrigin.
        double early_wait_ms = 0;
        if (options.wait_before_skin) {
            const auto start = now_us();
            renderer.wait_previous_frame();
            early_wait_ms = double(now_us() - start) / 1000.0;
            collect_timing();
        }
        const unsigned long long skin_start = now_us();
        const bool combat_double_bank = !npcs.combat.empty();
        if (combat_double_bank && !renderer.prepare_skin_slot(unsigned(frame.frame) & 1))
            throw std::runtime_error("combat skin ring allocation failed");
        alice.skinned = false;
        // Normals are the expensive half of a skinned vertex on the Vita. They
        // rotate on alternate frames per instance (the positions are written
        // every frame), which halves the per-frame cost and spreads it over the
        // instances; the first frame of an instance and the frame after a clip
        // change always write them, and a frame is at most one tick behind.
        // With two banks an every-other-frame update would only refresh one bank.
        const bool alice_normal_turn = options.skin_normals &&
            (combat_double_bank || (frame.frame & 1) == 0 || frame.frame < 2);
        // NPC actors: skin each bound instance into its own dynamic buffer. The
        // actor transform is read live; the clip is sampled on the world clock
        // with the manifest's phase, so the room is animated, not a static pose.
        // Instances whose conservative bind sphere is outside the frame's
        // frustum are neither posed nor skinned nor drawn this frame (their
        // buffer keeps last frame's bytes, which no pixel reads; the frame they
        // come back they are skinned again before the draw).
        // The list is built first so Alice, her outfits and the level's actors
        // all leave through one lane dispatch (one barrier) below.
        int npc_culled = 0;
        npcs.visible.assign(npcs.instances.size(), 0);
        npcs.jobs.clear();
        Frustum npc_frustum{};
        if (!npcs.instances.empty() || !npcs.combat.empty())
            npc_frustum = frustum_from_camera(camera, 960.0f / 544.0f);
        if (!npcs.instances.empty()) {
            const Streaming* stream = streaming_instance();
            const StreamingState* streaming = stream ? &stream->state() : nullptr;
            if (npcs.visible_prev.size() != npcs.instances.size())
                npcs.visible_prev.assign(npcs.instances.size(), 0);
            if (npcs.last_clip.size() != npcs.instances.size())
                npcs.last_clip.assign(npcs.instances.size(), -2);
            for (size_t i = 0; i < npcs.instances.size(); ++i) {
                const NpcActorState& inst = npcs.instances[i];
                if (inst.meeting) {
                    meeting_job(i, npc_frustum, npcs.jobs, npcs.visible, nullptr);
                    continue;
                }
                if (!inst.actor || inst.mesh < 0) continue;
                if (streaming && !inst.level.empty() && !streaming->is_visible(inst.level)) continue;
                if (world.get_bool(inst.actor, "bHidden") ||
                    world.get_bool(inst.actor, "bHiddenGame"))
                    continue;
                AliceDrawVertex* dst = renderer.npc_vertices(i);
                const size_t cap = renderer.npc_vertex_capacity(i);
                if (!dst || cap == 0) continue;
                const AliceMesh& mesh = npcs.meshes[size_t(inst.mesh)];
                if (cap < mesh.vertices.size()) continue;
                float scale = world.get_float(inst.actor, "DrawScale");
                if (!(scale > 0.0f)) scale = 1.0f;
                const Vec3 loc = world.get_vec(inst.actor, "Location");
                const Rot3 rot = world.get_rot(inst.actor, "Rotation");
                const Mat4 world_matrix = alice_actor_matrix_scaled(loc, rot.yaw, scale);
                if (camera_ready) {
                    const NpcSphere sphere =
                        npc_world_sphere(npcs.bounds[size_t(inst.mesh)], world_matrix);
                    if (!sphere_in_frustum(npc_frustum, sphere.center, sphere.radius)) {
                        ++npc_culled;
                        continue;
                    }
                }
                NpcSkinJob job;
                job.mesh = &mesh;
                job.world = world_matrix;
                job.dst = dst;
                job.bind = &npcs.bind_pose;
                if (inst.anim >= 0 && size_t(inst.anim) < npcs.anims.size()) {
                    const AliceAnim& anim = npcs.anims[size_t(inst.anim)];
                    float t = float(world.time()) * inst.rate;
                    if (anim.duration > 1e-4f) t += inst.phase * anim.duration;
                    job.clip = &anim;
                    job.time = t;
                }
                // A row that was not drawn last frame, or that switched clip,
                // has stale normal bytes: write them whatever the turn is.
                const bool fresh = npcs.visible_prev[i] == 0 || npcs.last_clip[i] != inst.anim;
                job.write_normals = options.skin_normals &&
                    (combat_double_bank || fresh || ((frame.frame + int(i)) & 1) == 0);
                npcs.visible[i] = 1;
                npcs.jobs.push_back(job);
            }
        }
        snapshot_combat(world, pawn, frame.game ? frame.game->player_camera : nullptr,
                        camera_ready ? &npc_frustum : nullptr, npcs.combat_frame,
                        npcs.jobs, npcs.visible, nullptr);
        complete_contacts(npcs.combat_frame);
        apply_combat(npcs.combat_frame);
        npc_culled += int(npcs.combat_frame.culled_pawns);
        const std::vector<NpcSkinJob>* npc_jobs = npcs.jobs.empty() ? nullptr : &npcs.jobs;
        if (pawn && alice.have_mesh && alice.body_uploaded && renderer.character_vertices()) {
            const Mat4 world_matrix = meeting_body ? meeting.alice_world : combat_alice_body_matrix(world, pawn);
            AliceDrawVertex* out_verts = renderer.character_vertices();
            const size_t count = std::min(alice.render_body.vertices.size(),
                                          renderer.character_vertex_capacity());
            bool drawn = false;
            if (meeting_body) {
                alice.body_pose.swap(meeting.alice);
                drawn = true;
                alice.active = "meeting";
                ++out->pose_van_frames;
            } else if (alice.tree_body && tree &&
                tree->render_bones(&alice.body_pose, true)) {
                drawn = true;
                alice.active = "animtree";
                ++out->pose_animtree_frames;
            } else if (alice.tree_body) {
                log_line(log, "game alice: AnimTree pose failed at frame %d; "
                              "using the .van fallback",
                         frame.frame);
                alice.active = "van";
                alice.tree_body = false;
            }
            if (!drawn && alice.have_mesh) {
                const Vec3 vel = world.get_vec(pawn, "Velocity");
                const float speed = std::sqrt(vel.x * vel.x + vel.y * vel.y + vel.z * vel.z);
                const bool running = speed > 20.0f;
                if (running != alice.running) {
                    alice.running = running;
                    alice.time = 0.0f;
                    ++alice.switches;
                }
                const AliceAnim* anim = nullptr;
                if (running && alice.have_run) anim = &alice.run;
                else if (!running && alice.have_idle) anim = &alice.idle;
                else if (alice.have_run) anim = &alice.run;
                else if (alice.have_idle) anim = &alice.idle;
                if (anim) {
                    // The clip's baked root speed is ~340 uu/s; scale playback
                    // with the pawn so the feet do not slide at full speed.
                    const float rate = std::min(2.0f, std::max(0.5f, speed / 340.0f));
                    alice.time += simulation_dt * rate;
                    alice_pose(alice.mesh, *anim, alice.time, true, true, &alice.pose);
                    alice_skin_palette(alice.mesh, alice.pose, world_matrix, &alice.palette);
                    alice.fallback_vertices.resize(alice.mesh.vertices.size());
                    std::vector<float> normal_rot;
                    if (options.skin_normals && alice.mesh.bind_normals.size() >= alice.mesh.vertices.size() * 4)
                        alice_normal_palette(alice.palette, &normal_rot);
                    alice_skin_vertices_range(alice.mesh, alice.palette, normal_rot,
                        alice.fallback_vertices.data(), 0, alice.mesh.vertices.size(), options.skin_normals);
                    for (size_t i = 0; i < count && i < alice.fallback_vertices.size(); ++i)
                        if (options.skin_normals) out_verts[i] = alice.fallback_vertices[i];
                        else {
                            std::memcpy(&out_verts[i], &alice.fallback_vertices[i], 16);
                            std::memcpy(reinterpret_cast<char*>(&out_verts[i]) + 20,
                                        reinterpret_cast<const char*>(&alice.fallback_vertices[i]) + 20, 4);
                        }
                    ++out->pose_van_frames;
                }
            }

            // Outfits: the body's component-space pose drives the skirt, bow
            // and ribbon. If the tree is unavailable the bind pose is used.
            if (!drawn) {
                if (!tree || !tree->component_bones(&alice.body_pose))
                    alice.body_pose.clear();
            }
            // Skin each piece straight into the renderer's buffer for it: the
            // game loop used to copy every skinned outfit vertex (24 B) out of
            // the piece's own vector after the skin.
            for (size_t part = 0; part < alice.outfits.size(); ++part) {
                OutfitState& outfit = alice.outfits[part];
                outfit.dst = renderer.character_part_vertices(part);
                outfit.dst_capacity = outfit.dst ? renderer.character_part_capacity(part) : 0;
            }
            alice.skin_workers.draw(drawn ? tree->mesh() : nullptr, alice.body_pose,
                                    alice.render_body, world_matrix, out_verts, count,
                                    &alice.outfits, alice_normal_turn, npc_jobs);
            alice.skinned = true;
        }
        // The rows the frustum kept were skinned by the same dispatch as Alice
        // when she was drawn this frame; otherwise they skin on their own.
        if (!npcs.jobs.empty() && !alice.skinned)
            alice.skin_workers.skin_npcs(npcs.jobs);
        if (!npcs.instances.empty() || !npcs.combat.empty()) {
            // The renderer draws exactly the rows skinned above.
            renderer.set_npc_visible(npcs.visible);
            for (size_t i = 0; i < npcs.instances.size(); ++i) {
                npcs.visible_prev[i] = npcs.visible[i];
                npcs.last_clip[i] = npcs.instances[i].anim;
            }
            for (const NpcSkinJob& job : npcs.jobs)
                if (job.write_normals) ++npcs.normal_frames;
            const int skinned = int(npcs.jobs.size());
            if (skinned > 0) ++out->npc_draw_frames;
            ++npcs.stat_frames;
            npcs.stat_skinned += skinned;
            npcs.stat_culled += npc_culled;
            npcs.stat_skinned_min = std::min(npcs.stat_skinned_min, skinned);
            npcs.stat_skinned_max = std::max(npcs.stat_skinned_max, skinned);
            npcs.stat_culled_max = std::max(npcs.stat_culled_max, npc_culled);
            if (skinned < 16) ++npcs.hist_skinned[skinned];
            if (npc_culled < 16) ++npcs.hist_culled[npc_culled];
        }

        {
            double body_vertices = 0, row_vertices = 0;
            if (alice.skinned) {
                body_vertices += double(std::min(alice.render_body.vertices.size(),
                                                 renderer.character_vertex_capacity()));
                for (const OutfitState& outfit : alice.outfits)
                    if (outfit.ok) body_vertices += double(outfit.count());
            }
            for (const NpcSkinJob& job : npcs.jobs)
                if (job.mesh) row_vertices += double(job.mesh->vertices.size());
            skin_body_vertices += body_vertices;
            skin_row_vertices += row_vertices;
            const unsigned lanes = alice.skin_workers.participants();
            if (lanes > 1 && alice.skinned && !npcs.jobs.empty()) {
                size_t lo = alice.skin_workers.lane_load(0), hi = lo;
                for (unsigned lane = 1; lane < lanes; ++lane) {
                    const size_t load = alice.skin_workers.lane_load(lane);
                    lo = std::min(lo, load);
                    hi = std::max(hi, load);
                }
                const double imbalance = double(hi - lo);
                skin_imbalance += imbalance;
                skin_imbalance_max = std::max(skin_imbalance_max, imbalance);
            }
            ++skin_frames;
        }
        skin_ms.push_back(double(now_us() - skin_start) / 1000.0);

        // The probe can use the existing serial renderer for matched controls.
        update_particles({},camera,camera_ready,frame.frame);

        // Render: wait for the previous frame, then submit the scene, Alice and
        // the debug text.
        double wait_value = 0.0, submit_value = 0.0;
        if (camera_ready) {
            const char* pose = alice.active;
            char overlay[192];
            const double frame_total =
                double(now_us() - frame_start) / 1000.0 + tick_ms_value;
            float speed = 0.0f;
            if (pawn) {
                const Vec3 vel = world.get_vec(pawn, "Velocity");
                speed = std::sqrt(vel.x * vel.x + vel.y * vel.y + vel.z * vel.z);
            }
            overlay[0] = '\0';
            if (options.hud_debug) std::snprintf(overlay, sizeof overlay,
                          "F%d FPS %.1f %.1fMS\nTICK %.1f SKIN %.1f SUBMIT %.1f WAIT %.1f\n"
                          "POS %.0f %.0f %.0f SPEED %.0f\nPOSE %s DRAWS %d",
                          frame.frame, frame_total > 0.0 ? 1000.0 / frame_total : 0.0, frame_total,
                          tick_ms_value, skin_ms.back(),
                          submit_ms.empty() ? 0.0 : submit_ms.back(),
                          wait_ms.empty() ? 0.0 : wait_ms.back(), camera.x, camera.y, camera.z,
                          double(speed), pose, renderer.stats().draws);
            const unsigned long long wait_start = now_us();
            if (!options.wait_before_skin) { renderer.wait_previous_frame(); collect_timing(); }
            wait_value = early_wait_ms + double(now_us() - wait_start) / 1000.0;
            const unsigned long long submit_start = now_us();
            const Streaming* stream = streaming_instance();
            renderer.synchronize_scene(world, stream ? &stream->state() : nullptr);
            const auto ui = world.ui().runtime().views();
            renderer.draw_frame(camera,options.hud_debug ? overlay : nullptr,
                                particle_draw?&particle_frame:nullptr,
                                options.scenario.particle_vis_probe,&ui,&world.ui().language(),&contact);
            submit_value = double(now_us() - submit_start) / 1000.0;
        }
        wait_ms.push_back(wait_value);
        submit_ms.push_back(submit_value);
        frame_ms.push_back(double(now_us() - frame_start) / 1000.0 + tick_ms_value);

        const int frame_no = frame.frame + 1;
        if (frame_no % 300 == 0) {
            const size_t from = frame_no >= 300 ? size_t(frame_no - 300) : 0;
            // Index into the (live-trimmed) vectors; 0 trimmed on autopilot.
            const size_t at = from >= trimmed_frames ? from - trimmed_frames : 0;
            const Percentiles t = percentiles(tick_ms, at, tick_ms.size());
            const Percentiles s = percentiles(skin_ms, at, skin_ms.size());
            const Percentiles sub = percentiles(submit_ms, at, submit_ms.size());
            const Percentiles w = percentiles(wait_ms, at, wait_ms.size());
            const Percentiles f = percentiles(frame_ms, at, frame_ms.size());
            log_line(log,
                     "game frames %d..%d: tick ms %.2f/%.2f/%.2f skin %.2f/%.2f/%.2f "
                     "submit %.2f/%.2f/%.2f gpu wait %.2f/%.2f/%.2f frame %.2f/%.2f/%.2f "
                     "(min/median/p99), %.1f fps",
                     int(from + 1), frame_no, t.min, t.median, t.p99, s.min, s.median,
                     s.p99, sub.min, sub.median, sub.p99, w.min, w.median, w.p99, f.min,
                     f.median, f.p99, f.median > 0.0 ? 1000.0 / f.median : 0.0);
        }
        return true;
    };

    opt.frames.begin = begin;
    opt.frames.end = end;
    log_line(log, "game mode: %s, ticks %d%s, dt %.6f, autopilot %s, scene %s, alice %s",
             options.autopilot ? "fixed-step autopilot"
                 : live_fixed ? "live pad + paced fixed step" : "live pad + frame time", opt.ticks,
             live_unlimited ? " (unlimited, START+SELECT 1 s quits)" : "",
             double(opt.dt), options.pace_autopilot ? "paced" : options.autopilot ? "yes" : "no", options.scene_path.c_str(),
             alice.have_mesh ? "yes" : "no");

    if (pipeline) log_line(log, "pipeline 1: render owner thread, snapshots 2, skin slots 2, latency 1 frame; "
        "normals every frame; CPU-work-max excludes snapshot/pacing; compare wall throughput too");
    // The world startup blocks for seconds; this banner stays on screen until
    // the first game frame replaces it.
    render_owner.call([&] {
        renderer.present_loading_banner("LOADING ALICE...");
        renderer.reset_frame_metrics();
    });
    const unsigned long long run_start = now_us();
    ScenarioStats scenario_stats;
    int rc = 1;
    try { rc = run_scenario(host, opt, &scenario_stats); }
    catch (...) { render_owner.wait(); throw; }
    render_owner.wait();
    pipeline_windows();
    const double seconds = double(now_us() - run_start) / 1.0e6;
    if (npcs.cat_mesh >= 0)
        log_line(log, "render meeting: Alice %d frames, Cat %d frames", meeting_alice, meeting_cat);
    render_owner.call([&] { renderer.wait_previous_frame(); collect_timing(); });
    log_render_memory("render_end");
    // The opt-in resident-byte report (memory 1), labeled after startup and
    // at end, as the headless path prints it. The APT1 receipt is one of its rows.
    if (log) {
        for (const std::string& line : scenario_stats.memory_after_startup) log(line.c_str());
        for (const std::string& line : scenario_stats.memory_end) log(line.c_str());
    }
    // drain final frame once; no stale/first-frame zero sample
    if (!fragment_done.empty()) timing_log("summary", 0, fragment_done.size());

    if (trimmed_frames || trimmed_timing)
        log_line(log, "game live telemetry: summaries cover the last %u frames "
                      "(%u older frames and %u GPU samples dropped to bound memory)",
                 unsigned(tick_ms.size()), unsigned(trimmed_frames), unsigned(trimmed_timing));
    if (live_fixed)
        log_line(log, "game live pacing: fixed %.6f s step, %d deadline rebases (startup excluded)",
                 double(live_fixed_dt), live_rebases);
    // Trimmed live sessions have no startup frames left to skip.
    const size_t steady_from = trimmed_frames ? 0 : 30;
    if (!options.scenario.startup_profile && tick_ms.size() > steady_from) {
        const auto steady_tick = percentiles(tick_ms, steady_from, tick_ms.size());
        const auto steady_frame = percentiles(frame_ms, steady_from, frame_ms.size());
        const auto steady_submit = percentiles(submit_ms, steady_from, submit_ms.size());
        log_line(log, "game steady ticks %u..%u tick %.3f/%.3f/%.3f frame %.3f/%.3f/%.3f "
                 "submit %.3f/%.3f/%.3f ms (p50/p95/p99)",
                 unsigned(steady_from + trimmed_frames + 1),
                 static_cast<unsigned>(tick_ms.size() + trimmed_frames), steady_tick.median, steady_tick.p95, steady_tick.p99,
                 steady_frame.median, steady_frame.p95, steady_frame.p99,
                 steady_submit.median, steady_submit.p95, steady_submit.p99);
    }
    if (trimmed_frames && options.timing_window_first > 0) {
        log_line(log, "game window ticks %d..%d skipped: live telemetry was trimmed",
                 options.timing_window_first, options.timing_window_last);
    } else if (options.timing_window_first > 0 && size_t(options.timing_window_first) <= tick_ms.size()) {
        const size_t from = size_t(options.timing_window_first - 1);
        const size_t to = std::min(tick_ms.size(), size_t(options.timing_window_last));
        const auto wt = percentiles(tick_ms, from, to);
        const auto wf = percentiles(frame_ms, from, to);
        const auto ws = percentiles(submit_ms, from, to);
        log_line(log, "game window ticks %u..%u tick %.3f/%.3f/%.3f frame %.3f/%.3f/%.3f "
                 "submit %.3f/%.3f/%.3f ms (p50/p95/p99); frame max %.3f ms",
                 unsigned(from + 1), unsigned(to), wt.median, wt.p95, wt.p99,
                 wf.median, wf.p95, wf.p99, ws.median, ws.p95, ws.p99, wf.max);
    }
    const Percentiles t = percentiles(tick_ms, 0, tick_ms.size());
    const Percentiles s = percentiles(skin_ms, 0, skin_ms.size());
    const Percentiles sub = percentiles(submit_ms, 0, submit_ms.size());
    const Percentiles w = percentiles(wait_ms, 0, wait_ms.size());
    const Percentiles f = percentiles(frame_ms, 0, frame_ms.size());
    {
        const size_t n = wall_ms.size(), from = trimmed_frames ? 0 : n > 300 ? 300 : 0;
        const Percentiles wc = percentiles(wall_ms, from, n);
        log_line(log, "game wall cycle frames %u..%u: %.2f/%.2f/%.2f/%.2f ms "
                      "(min/median/p99/max; begin-to-begin minus pacing sleep; pipeline %d)",
                 unsigned(from + trimmed_frames + 1), unsigned(n + trimmed_frames), wc.min, wc.median, wc.p99, wc.max,
                 int(pipeline));
        log_line(log, "game wall cycle p95 %.2f ms; worst tick %.2f ms", wc.p95, t.max);
    }
    log_line(log, "game frames %d in %.2f s (%.1f fps from the median frame); tick ms "
                  "%.2f/%.2f/%.2f "
                  "skin %.2f/%.2f/%.2f submit %.2f/%.2f/%.2f gpu wait %.2f/%.2f/%.2f "
                  "frame %.2f/%.2f/%.2f (min/median/p99)",
             scenario_stats.ticks_done, seconds,
             f.median > 0.0 ? 1000.0 / f.median : 0.0, t.min,
             t.median, t.p99, s.min, s.median, s.p99, sub.min, sub.median, sub.p99, w.min,
             w.median, w.p99, f.min, f.median, f.p99);
    if (pipeline) log_line(log, "pipeline throughput %d frames %.3f s (startup/pacing included); "
        "frame summary is CPU-work-max, not serial elapsed time", scenario_stats.ticks_done, seconds);
    if (pipeline) {
        size_t snapshot_bytes = sizeof snapshots;
        for (const auto& snap : snapshots) {
            snapshot_bytes += snap.bindings.capacity()*sizeof(SceneBindingState) +
                (snap.body_pose.capacity()+snap.fallback_pose.capacity())*sizeof(BoneXform) +
                snap.jobs.capacity()*sizeof(NpcSkinJob) + snap.rows.capacity()*sizeof(size_t) + snap.visible.capacity();
        }
        size_t mesh_bytes = alice.render_skel.vertices.capacity()*sizeof(SkelVertex) +
            alice.render_skel.bones.capacity()*sizeof(SkelBone);
        for (const auto& bone : alice.render_skel.bones) mesh_bytes += bone.name.capacity()+1;
        log_line(log, "pipeline CPU storage: snapshots %llu B, immutable skin mesh %llu B "
            "(capacity estimate, allocator overhead excluded); render stack 262144 B; CDRAM 0",
            static_cast<unsigned long long>(snapshot_bytes),static_cast<unsigned long long>(mesh_bytes));
    }
    log_line(log, pipeline ? "game alice: pose frames animtree %d, van %d, clip switches %d; "
                  "camera pulls %d, pad errors %d; normals every frame (two slots)%s" :
                  "game alice: pose frames animtree %d, van %d, clip switches %d; "
                  "camera pulls %d, pad errors %d; normal word on every other frame "
                  "(positions every frame)%s",
             out->pose_animtree_frames, out->pose_van_frames, alice.switches, camera_pulls,
             pad_errors,
             frames_stopped ? " (stopped by START+SELECT)" : "");
    if (npcs.stat_frames > 0) {
        const int n = npcs.stat_frames;
        auto median_of = [n](const int* hist) {
            for (int k = 0, seen = 0; k < 16; ++k) {
                seen += hist[k];
                if (seen * 2 >= n) return k;
            }
            return 15;
        };
        const int median_skinned = median_of(npcs.hist_skinned);
        const int median_culled = median_of(npcs.hist_culled);
        log_line(log, "game npc skin: %d frames, skinned/frame %.2f (median %d, min %d, max %d), "
                      "culled/frame %.2f (median %d, max %d), %u rows, %u lanes; "
                      "normal word on %d of %d row-frames (%s)",
                 n, double(npcs.stat_skinned) / n, median_skinned, npcs.stat_skinned_min,
                 npcs.stat_skinned_max, double(npcs.stat_culled) / n, median_culled,
                 npcs.stat_culled_max, unsigned(npcs.instances.size()),
                 alice.skin_workers.participants(), npcs.normal_frames, npcs.stat_skinned,
                 pipeline ? "every frame for two slots" :
                 "alternate frames per row, always on a row's first frame or after a clip switch");
    }
    if (skin_frames) {
        const double n = double(skin_frames);
        log_line(log, "game skin split: %llu frames, body+outfits %.0f vertices/frame, "
                      "rows %.0f vertices/frame, %u lanes, one dispatch per frame "
                      "(Alice chunks + whole rows on one least-loaded assignment); "
                      "lane spread mean %.0f, max %.0f vertices",
                 static_cast<unsigned long long>(skin_frames), skin_body_vertices / n,
                 skin_row_vertices / n, alice.skin_workers.participants(),
                 skin_imbalance / n, skin_imbalance_max);
    }
    log_line(log, "game camera: fov %.0f deg horizontal, offset (%.0f %.0f %.0f), "
                  "last (%.1f %.1f %.1f) yaw %.2f pitch %.2f deg",
             double(first_fov_horizontal), double(kViewOffsetBack), double(kViewOffsetRight),
             double(kViewOffsetUp), camera.x, camera.y, camera.z,
             double(camera.yaw * 180.0 / kPi), double(camera.pitch * 180.0 / kPi));
    out->frames = scenario_stats.ticks_done;
    out->seconds = seconds;
    out->fps = f.median > 0.0 ? 1000.0 / f.median : 0.0;
    out->frame_min_ms = f.min;
    out->frame_median_ms = f.median;
    out->frame_p99_ms = f.p99;
    out->frame_max_ms = f.max;
    out->have_pawn = scenario_stats.have_pawn;
    out->pawn_location = scenario_stats.pawn_location;
    out->pawn_rotation = scenario_stats.pawn_rotation;
    if (scenario_stats.have_pawn)
        log_line(log, "game final pawn location (%.2f, %.2f, %.2f) rotation (%d, %d, %d)",
                 scenario_stats.pawn_location.x, scenario_stats.pawn_location.y,
                 scenario_stats.pawn_location.z, scenario_stats.pawn_rotation.pitch,
                 scenario_stats.pawn_rotation.yaw, scenario_stats.pawn_rotation.roll);

    render_owner.call([&] { renderer.shutdown(); });
    for (const auto& point : output_samples) {
        const auto& a = point.stats;
        using Count = unsigned long long;
        log_line(log, "audio cadence tick %d us %llu open %d rate %d submitted %llu played %llu "
                      "dropped %llu shortage %llu reprime %llu queued %llu errors %d",
                 point.tick, point.us, int(a.opened), a.rate, Count(a.frames_submitted),
                 Count(a.frames_played), Count(a.frames_dropped), Count(a.shortage_frames),
                 Count(a.reprime_frames), Count(a.frames_queued), a.output_errors);
    }
    return rc;
}

}  // namespace vita
}  // namespace amr
