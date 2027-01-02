#include "vita/scene_app.h"
#include "core/engine_clock.h"
#ifdef ME_AUTO_PLAYER
#include "automation/menu_hint.h"
#include "automation/vita_route.h"
#endif

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <malloc.h>
#include <new>
#include <stdexcept>
#include <utility>
#include <vector>

#include <psp2/ctrl.h>
#include <psp2/kernel/processmgr.h>

#ifdef ME_VITA
#include <psp2/kernel/sysmem.h>
#include <psp2/power.h>
#include "vita/me_level_display.h"
#include "core/kismet.h"
#include "core/thread_layout.h"
#include "core/me_world.h"
#include "core/particle_life.h"
#include "vita/particle_pictures.h"
#include "core/particle_look.h"
#include "core/perf.h"
#include "core/spawn_cost.h"
#include "vita/frame_pipeline.h"
#include "vita/frame_probe.h"
#include "vita/gpu_scenes.h"
#include "vita/heap_log.h"
#include "vita/probes.h"
#include "vita/lock_waits.h"
#include "vita/me_audio_bridge.h"
#include "vita/me_characters.h"
#include "vita/sp00_celeste_fallback.h"
#include "vita/picture_below.h"
#include "vita/me_hud_gxm.h"
#include "core/me_texts.h"
#include "vita/me_menu_draw.h"
#include "vita/menu_pictures.h"
#include "vita/screen_picture.h"
#include "vita/me_pad_replay.h"
#include "vita/me_scene_material.h"
#include "vita/me_sp01_vita.h"
#endif
#include "vita/camera.h"
#include "vita/render.h"
#ifdef ME_VITA
#include "vita/scene_texture_stream.h"
#include "vita/scene_prefetch.h"
#endif
#include "vita/scene_file.h"

namespace amr {
namespace vita {
namespace {

constexpr float kDeadzone = 0.18f;
constexpr float kMoveSpeed = 800.0f;   // UE units (cm) per second
constexpr float kLookSpeed = 2.4f;     // radians per second at full deflection
constexpr float kPi = 3.14159265358979323846f;


unsigned long long now_us() {
    return amr::engine_clock_us();
}

float axis(unsigned char value) {
    float v = (float(value) - 128.0f) / 127.0f;
    if (std::fabs(v) < kDeadzone) return 0.0f;
    return v;
}

void log_line(LogFn log, const char* fmt, ...) {
    if (!log) return;
    char buf[512];  // tick_run includes the longest read and its file name
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    log(buf);
}

#ifdef ME_VITA
// The waits of the game thread for a lock of the C library. No line without a wait.
void log_lock_waits(LogFn log, unsigned frame, const char* part, const LockWaits& w) {
    if (w.count || w.caught)
        log_line(log, "lock_wait frame=%u part=%s ms=%.3f heap_ms=%.3f waits=%u longest_ms=%.3f lock=%s holder=%s caught=%u",
                 frame, part, w.us/1000., w.heap_us/1000., w.count, w.longest_us/1000.,
                 w.longest_heap ? "heap" : "other", w.holder ? w.holder : "-", w.caught);
}

bool live_view_me(const SceneAppOptions& options, SceneBindingPlan& plan, Renderer& renderer,
                  Camera& camera, LogFn log, size_t* sp01_last_resolved,
                  FramePipeline* lane = nullptr, FrameRecord* cost = nullptr) {
    PlayerCameraPOV view;
    std::string error;
    auto& world = options.me_sp01 ? options.me_sp01->story().scene.world : options.me_world->world;
    for (const auto& text : world.take_script_errors()) log_line(log, "script error: %s", text.c_str());
    if (options.me_sp01) {
        {
            perf::FrameTimer timer(cost ? &cost->timers.view : nullptr);
            if (!options.me_sp01->player_view(view, error)) {
                log_line(log, "SP01 live view failed: %s", error.c_str());
                return false;
            }
        }
        const auto* snapshot = lane ? options.me_sp01->capture_snapshot(plan, *lane, error, cost)
                                    : &options.me_sp01->sync_bindings(plan);
        if (!snapshot) {
            log_line(log, "SP01 live pose capture failed: %s", error.c_str());
            return false;
        }
        const auto& bindings = *snapshot;
        const size_t resolved = size_t(std::count_if(
            bindings.begin(), bindings.end(), [](const auto& b) { return b.resolved; }));
        if (sp01_last_resolved && resolved != *sp01_last_resolved) {
            *sp01_last_resolved = resolved;
            if (resolved < bindings.size()) {
                log_line(log, "SP01 live scene bindings %u/%u resolved (unloaded/hidden movers skipped)",
                         unsigned(resolved), unsigned(bindings.size()));
            }
        }
        renderer.apply_scene_snapshot(bindings);
        camera.znear = options.me_sp01->near_clip();
    } else {
        auto& session = *options.me_world;
        {
            perf::FrameTimer timer(cost ? &cost->timers.view : nullptr);
            if (!session.player_view(view, error)) {
                log_line(log, "SP00 live view failed: %s", error.c_str());
                return false;
            }
        }
        const auto& bindings = [&]() -> const auto& {
            perf::FrameTimer timer(cost ? &cost->timers.full : nullptr);
            return plan.sync(session.world, nullptr);
        }();
        if (bindings.size() != 29 || std::any_of(bindings.begin(), bindings.end(),
                                                [](const auto& binding) { return !binding.resolved; })) {
            log_line(log, "SP00 live unresolved or stale scene bindings (%u)", unsigned(bindings.size()));
            return false;
        }
        renderer.apply_scene_snapshot(bindings);
        camera.znear = session.near_clip();
    }
    camera_set_view(camera, view.location, view.rotation, view.fov, 960.f / 544.f);
    if (const auto* me = (options.me_sp01 ? options.me_sp01->story().scene.world : options.me_world->world).vm().me_state)
        renderer.set_display(me->display_gamma, me->display_contrast);  // the video page of the options
    camera.zoom = view.zoom();
    renderer.select_me_post(camera);
    return true;
}
#endif

}  // namespace

bool set_scene_sampling_mode(LogFn log) {
#ifdef ME_VITA
    const int wide = sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG_WIDE);
    if (wide >= 0) return true;
    log_line(log, "pad: analog wide failed 0x%08X, trying analog", unsigned(wide));
#endif
    const int rc = sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
    if (rc < 0) log_line(log, "pad: analog failed 0x%08X", unsigned(rc));
    return rc >= 0;
}

#ifdef ME_VITA
// Observed completion of the frame that the renderer has just waited for.
static void gpu_cost(const Renderer& renderer, FrameRecord& cost) {
    const auto& gpu = renderer.gpu_timing();
    if (!gpu.valid()) return;
    cost.gpu_vertex = uint32_t(gpu.vertex_ms() * 1000.);
    cost.gpu_fragment = uint32_t(gpu.fragment_ms() * 1000.);
}
#endif

int run_scene_app(const SceneAppOptions& options, LogFn log, SceneAppStats* stats) {
    const bool scripted = !options.views.empty();
    if (options.view_frames <= options.warmup_frames || options.view_frames > 10000 || options.warmup_frames < 0) {
        log_line(log,"scene: invalid hold/warmup counts"); return 1;
    }
    SceneData scene;
    std::string why;
    const unsigned long long load_start = now_us();
    bool streamed = false;
    bool full_verify = true;
    bool prefetched = false;
    SceneLods prepared_lods;
#ifdef ME_VITA
    streamed = options.me_sp01 && !options.level_pack.empty();
    full_verify = options.qualification || (!options.me_world && !options.me_sp01);
    if (options.me_geometry && options.lod.enabled)
        prefetched = options.me_geometry->take(options.scene_path, full_verify, scene, prepared_lods);
#endif
    if (!streamed && !prefetched && !load_scene_file(options.scene_path, &scene, &why)) {
        log_line(log, "scene: %s", why.c_str());
        return 1;
    }
    const double load_ms = double(now_us() - load_start) / 1000.0;
    log_line(log, "scene_vsc_ms=%.3f prefetched=%d", load_ms, int(prefetched));
    log_line(log,
             "scene %s: %u vertices %u indices %u draws %u materials %u textures; "
             "baked %s, Z-up %s",
             options.scene_path.c_str(), unsigned(scene.vertices.size()),
             unsigned(scene.indices.size()), unsigned(scene.draws.size()),
             unsigned(scene.materials.size()), unsigned(scene.textures.size()),
             (scene.flags & kSceneBakedWorldTransforms) ? "yes" : "no",
             (scene.flags & kSceneZUp) ? "yes" : "no");
    log_line(log, "scene bounds (%.0f %.0f %.0f)..(%.0f %.0f %.0f), load %.1f ms",
             scene.bounds_min[0], scene.bounds_min[1], scene.bounds_min[2],
             scene.bounds_max[0], scene.bounds_max[1], scene.bounds_max[2], load_ms);
    log_line(log, "scene materials: %u two-sided, %u masked, %u translucent",
             unsigned(scene.two_sided_draws()), unsigned(scene.masked_draws()),
             unsigned(scene.translucent_draws()));

#ifdef ME_VITA
    if (options.me_world) restore_me_opacity(scene, options.me_world->world.linker());
    if (options.me_sp01) restore_me_opacity(scene, options.me_sp01->story().scene.world.linker());
    SceneBindingPlan plan(scene.bindings);
    MeRunnerMaterials runner_materials(scene);
    MeMaterialStates material_states(scene);
    MeWornMaterials worn_materials(scene);
#endif
    const auto init_start = now_us();
    log_line(log, "scene_setup_ms=%.3f", (init_start - load_start) / 1000. - load_ms);
    Renderer renderer;
#ifdef ME_VITA
    renderer.set_texture_stream(options.me_textures);
#endif
    renderer.set_qualification(options.qualification, options.spatial_cull, options.draw_percent, options.global_batch);
    renderer.set_render_scale(options.render_scale);
    renderer.set_hsr_opaque(options.hsr_opaque);
    renderer.set_lightmap_format(options.lightmap_format);
    renderer.set_grade_mode(options.grade_mode);
    renderer.set_display_gamma(options.display_gamma);
    renderer.set_post_impl(options.post_impl, options.scene_path);
    if (options.me_post) renderer.set_me_post(*options.me_post);
    bool vsync = options.vsync;
#ifdef ME_VITA
    if (options.gpu_frames && options.gpu_frames->on()) {
        renderer.measure_scenes(options.gpu_frames, options.gpu_empty_scene);
        vsync = false;
    }
#endif
    renderer.set_presentation(vsync, options.display_buffers, options.vsync_interval);
    size_t cadence_frames = Renderer::kCadenceFrames;
#ifdef ME_VITA
    if (const auto* replay = options.me_replay) cadence_frames = replay->size() - replay->cursor();
#endif
    renderer.set_present_options(options.presentation, cadence_frames);
    if (!renderer.init(960, 544, log, options.loading_frame, streamed)) {
        log_line(log, "scene: renderer init failed: %s", renderer.error());
        return 1;
    }
    log_line(log, "renderer_init_ms=%.3f", (now_us() - init_start) / 1000.);
#ifdef ME_VITA
    // Her light, with the colour of the place below her when small_pictures is on.
    PictureBelow below;
    const auto light_player = [&](const PlayerShade& light) {
        auto shade = light;
        if (shade.lit && small_pictures) {
            const auto picture = renderer.small_picture();
            const bool waited = below.waits;
            const float eye[3] = {shade.at.x, shade.at.y, shade.at.z};
            below.tick(shade.time, eye, picture, [&](const SecondView& view, uint64_t id) {
                return renderer.ask_small_picture(view, id);
            });
            if (waited && !below.waits)
                log_line(log, "player_picture us=%u colour=%.3f,%.3f,%.3f", picture.us,
                         double(below.to[0]), double(below.to[1]), double(below.to[2]));
            float colour[3];
            below.colour(shade.time, colour);
            shade.below(colour);
        }
#ifdef ME_AUTO_PLAYER
        if (options.route && options.route->pending() && shade.lit) {
            const auto& s = shade.arms;
            log_line(log, "arm_light picture=%s time=%.6f at=%.3f,%.3f,%.3f ambient=%.6f,%.6f,%.6f "
                     "lamp=%.6f,%.6f,%.6f dir=%.6f,%.6f,%.6f second=%.6f,%.6f,%.6f",
                     options.route->picture_path(), double(shade.time), double(shade.at.x), double(shade.at.y), double(shade.at.z),
                     double(s.ambient[0]), double(s.ambient[1]), double(s.ambient[2]),
                     double(s.lamp[0]), double(s.lamp[1]), double(s.lamp[2]),
                     double(s.direction.x), double(s.direction.y), double(s.direction.z),
                     double(s.second[0]), double(s.second[1]), double(s.second[2]));
        }
#endif
        renderer.set_player_shade(shade.lit ? &shade.arms : nullptr, shade.lit ? &shade.legs : nullptr);
    };
#endif
    const auto lod_start = now_us();
#ifdef ME_VITA
    if (streamed) {
        if (!renderer.begin_levels(options.lod, options.texture_dir, log)) {
            log_line(log, "stream pipelines failed: %s", renderer.error());
            return 1;
        }
        if (gpu_pipeline) renderer.enable_pipeline();
    } else
#endif
    if (prefetched) {
        renderer.adopt_live_lod(options.lod, std::move(prepared_lods));
    } else if (!renderer.configure_lod(options.lod, options.scene_path, scene, full_verify)) {
        log_line(log, "scene: LOD failed: %s", renderer.error());
        return 1;
    }
    log_line(log, "scene_vsl_ms=%.3f full_verify=%d", (now_us() - lod_start) / 1000., int(full_verify));
    const auto& lod_indices = renderer.lods().indices;
    const auto& reserve = SceneStorage::reserve_count();
    const auto& relative = renderer.lods().relative;
    log_line(log, "scene_storage vertices=%s:%u indices=%s:%u lod_indices=%s:%u reserve_taken=%u reserve_full=%u",
             SceneStorage::owner(scene.vertices), unsigned(scene.vertices.size() * sizeof(SceneVertex)),
             SceneStorage::owner(scene.indices), unsigned(scene.indices.size() * sizeof(uint16_t)),
             relative.empty() ? SceneStorage::owner(lod_indices) : SceneStorage::owner(relative),
             unsigned(lod_indices.size() * sizeof(uint32_t) + relative.size() * sizeof(uint16_t)),
             reserve.taken.load(), reserve.full.load());
    const auto upload_start = now_us();
    if (!streamed && !renderer.upload_scene(std::move(scene), options.texture_dir, log)) {
        log_line(log, "scene: upload failed: %s", renderer.error());
        renderer.shutdown();
        return 1;
    }
    const RenderStats& rs = renderer.stats();
    const auto upload_us = now_us() - upload_start;
    log_line(log, "textures_ms=%.3f upload_ms=%.3f", rs.textures_us / 1000.,
             (upload_us - rs.textures_us) / 1000.);
    double characters_ms = 0;
    log_line(log,
             "render totals: %d textures %u B, vertex %u B, index %u B, cdram %u B, "
             "user %u B, shaders %d B, draws/frame %d, triangles %d",
             rs.textures, unsigned(rs.texture_bytes), unsigned(rs.vertex_bytes),
             unsigned(rs.index_bytes), unsigned(rs.cdram_bytes), unsigned(rs.user_bytes),
             rs.shader_bytes, rs.draws, rs.triangles);

    Camera camera;
    if (options.far_clip > camera.znear) camera.zfar = options.far_clip;
#ifdef ME_VITA
    const bool live_me = options.me_world != nullptr || options.me_sp01 != nullptr;
    const char* live_tag = options.me_sp01 ? "SP01" : "SP00";
    MeHudGxm hud_stream;
    MeCharacters cast;
    auto* hud = options.me_hud;
    auto* menus = options.me_sp01 ? options.me_sp01->story().menus() : options.me_world ? options.me_world->menus() : nullptr;
    MenuDraw menu_draw(options.me_menu_pack, hud ? me_language_code(hud->state().language) : "");
    static_assert(me_key::l == SCE_CTRL_LTRIGGER && me_key::r == SCE_CTRL_RTRIGGER &&
                  me_key::start == SCE_CTRL_START && me_key::select == SCE_CTRL_SELECT &&
                  me_key::all == (SCE_CTRL_START | SCE_CTRL_SELECT | SCE_CTRL_UP | SCE_CTRL_RIGHT |
                                  SCE_CTRL_DOWN | SCE_CTRL_LEFT | SCE_CTRL_LTRIGGER | SCE_CTRL_RTRIGGER |
                                  SCE_CTRL_TRIANGLE | SCE_CTRL_CIRCLE | SCE_CTRL_CROSS | SCE_CTRL_SQUARE));
    MePad<SceCtrlData> live_pad;
    int previous_move = -1;
    int previous_track = -1;
    uint64_t moving_us = 0, moving_frames = 0;
    bool was_moving = false;
    bool have_position = false;
    Vec3 last_position{};
    MeStallMonitor stalls;
    double clipped_ms = 0;
    int fixed_frames = 0;
    unsigned stationary = 0;
    std::string previous_prompt, previous_subtitle, prev_sp01_checkpoint;
    uint64_t logged_underruns = audio_out_stats().underruns, logged_dropped = audio_out_stats().frames_dropped;
    unsigned long long next_gap_log = 0;
    std::vector<uint8_t> sp00_visible;
    bool first_person_visible = true;
    bool showing_zone_load = false;
    size_t prefetch_packages = SIZE_MAX;
    Sp01VitaCharacters::NpcSkinSlot sp01_skin_rows, copy_rows[2];
    std::vector<Sp01VitaCharacters::TakenRow> sp01_rows;
    size_t sp01_undrawn = 0;
    std::vector<uint8_t> sp01_npc_vis;
    size_t sp01_prev_visible_npcs = 0;
    double hud_ms = 0;
#ifdef ME_AUTO_PLAYER
    HintReader hint_reader;
#endif
    size_t sp01_last_resolved = SIZE_MAX;
    LevelDisplay display;
    const auto* chapter = streamed ? &options.me_sp01->chapter() : nullptr;
    auto stream_memory = [&](const char* phase) {
        SceKernelFreeMemorySizeInfo mem{};
        mem.size = sizeof mem;
        const int rc = sceKernelGetFreeMemorySize(&mem);
        log_line(log, "stream_memory phase=%s rc=%d cdram_free=%d phycont_free=%d user_free=%d zone_blocks=%u",
                 phase, rc, mem.size_cdram, mem.size_phycont, mem.size_user, unsigned(SceneStorage::active_blocks()));
        return rc < 0 ? 0 : mem.size_cdram;
    };
    ArrivalBudget budget;
    FrameRoom frame_room;
    uint64_t stream_end = 0, joined_for = 0;
    PadRoom pad_room;
    bool pad_waits = false;  // the frame before was plain play
    uint64_t pad_frames = 0, pad_us = 0;
    struct StreamWork { unsigned frame, world, tick, stream, target, units; };
    std::vector<StreamWork> stream_work;
    std::vector<unsigned> first_rooms;
    struct Need { bool load = false, volume = false, asked = false; uint64_t since = 0; LevelDemand demand; };
    struct DemandSample { size_t level; unsigned frame; LevelDemand timing; };
    std::vector<DemandSample> demands;
    std::vector<Need> needs;
    std::string last_checkpoint;
    // Counts of the picture shown since the last line. The gate refuses anything but zero.
    auto log_materials = [&](int zone) {
        const auto seen = renderer.take_material_audit();
        if (!seen.frames) return;
        log_line(log, "scene_materials zone=E%d frames=%llu draws=%llu no_material=%llu no_texture=%llu first=%s",
                 zone, (unsigned long long)seen.frames, (unsigned long long)seen.draws,
                 (unsigned long long)seen.no_material, (unsigned long long)seen.no_texture,
                 seen.lacks() ? seen.first.c_str() : "-");
    };
    bool draw_effects = false;
    unsigned published_frame = 0;
    std::function<void()> settle_draw = [] {};  // until the render thread is idle
    auto publish_levels = [&](unsigned frame, uint64_t tick) {
        auto& session = *options.me_sp01;
        auto& resident = *renderer.resident();
        const int zone = session.target_zone_index();
        const int from = session.active_zone_index();
        auto& story = session.story();
        const auto& levels = story.streaming->state().levels();
        const bool boot = needs.empty();
        const auto& checkpoint = story.active_checkpoint();
        const auto* reached = checkpoint == last_checkpoint ? nullptr : chapter->checkpoint(checkpoint);
        last_checkpoint = checkpoint;
        needs.resize(levels.size());
        for (size_t i = 0; i < levels.size(); ++i) {
            const auto& l = levels[i];
            auto& prev = needs[i];
            const bool load = l.kismet_load || l.volume_load;
            if (!boot && load != prev.load) renderer.begin_exchange(tick);
            const bool entered = l.volume_visible && !prev.volume;
            const bool required = reached && reached->zone < chapter->zones.size() &&
                std::find(chapter->zones[reached->zone].begin(), chapter->zones[reached->zone].end(),
                          l.package) != chapter->zones[reached->zone].end();
            if (prev.demand.observe(tick, load || l.pending, l.visible, entered || required) && !boot)
                demands.push_back({i, frame, prev.demand});
            if (!boot && !prev.since && !l.visible && (entered || required)) {
                prev.since = tick;
                prev.asked = false;
                log_line(log, "stream_late frame=%u level=%s reason=%s", frame, l.package.c_str(),
                         entered ? "volume" : checkpoint.c_str());
            }
            prev.asked |= load || l.pending;
            if (prev.since && (l.visible || (!load && !required && !l.pending))) {
                log_line(log, "stream_wait frame=%u level=%s wait_ms=%.3f result=%s", frame,
                         l.package.c_str(), (now_us()-prev.since)/1000., l.visible ? "ready" : prev.asked ? "cancelled" : "not_requested");
                prev.since = 0;
            }
            prev.load = load;
            prev.volume = l.volume_visible;
        }
        const bool changed = display.sample(*chapter, session, resident);
        const bool waited = resident.wait_ended();
        if (!changed && !waited && !resident.completed() && !resident.reload_due()) return true;
        settle_draw();
        const auto start = now_us();
        const auto before = resident.generation();
        // Covers hidden chunks, cancelled predictions and page reuse before publication too.
        if (renderer.pipelined()) renderer.wait_previous_frame();
        if (!resident.update(display.visible, display.ahead, [&] { renderer.wait_previous_frame(); },
                             why, display.requests)) {
            log_line(log, "stream read failed: %s", why.c_str());
            return false;
        }
        const auto updated = now_us();
        const auto began = ThreadMark::now();
        const auto update_waits = take_lock_waits();
        auto assembled = updated, lit = updated, planned = updated, dressed = updated;
        if (resident.generation() != before) {
            SceneData current;
            std::vector<unsigned> textures;
            resident.assemble(current, textures);
            assembled = now_us();
            restore_me_opacity(current, session.story().scene.world.linker());
            lit = now_us();
            plan.replace(current.bindings);
            planned = now_us();
            runner_materials = MeRunnerMaterials(current);
            material_states = MeMaterialStates(current);
            worn_materials = MeWornMaterials(current);
            dressed = now_us();
            if (!renderer.bind_levels(std::move(current), textures)) {
                log_line(log, "stream bind failed: %s", renderer.error());
                return false;
            }
        }
        const auto bound = now_us();
        const auto bind_time = ThreadMark::now();
        const auto bind_waits = take_lock_waits();
        if (from != zone && !session.commit_zone_swap(zone, plan, why)) {
            log_line(log, "stream validate failed: %s", why.c_str());
            return false;
        }
        const auto committed = now_us();
        const auto commit_time = ThreadMark::now();
        const auto commit_waits = take_lock_waits();
        if (resident.generation() != before || from != zone) {
            // settle_draw() joined the render owner before the level update.
            // Append pictures of newly decoded templates before submission.
            if (draw_effects) {
                try {
                    if (auto* life = story.scene.world.particle_life())
                        renderer.publish_particle_textures(particle_pictures(*life, story.scene.world.linker()), log);
                } catch (const std::bad_alloc&) {
                    log_line(log, "particles: out of memory publishing zone, keeping resident pictures");
                }
            }
            published_frame = frame;
            log_materials(from);
            renderer.mark_publication(from, zone);
            log_line(log, "stream_publish frame=%u from=E%d to=E%d visible=%u wait_ms=%.3f",
                     frame, from, zone, unsigned(resident.visible().size()), (now_us()-start)/1000.);
            log_line(log, "stream_publish_parts frame=%u update_ms=%.3f bind_ms=%.3f commit_ms=%.3f files_ms=%.3f",
                     frame, (updated-start)/1000., (bound-updated)/1000., (committed-bound)/1000.,
                     from != zone ? session.swap_timing().files_ms : 0.);
            const auto parts = resident.generation() != before ? renderer.bind_times() : Renderer::BindTimes{};
            const auto turned = from != zone ? session.swap_timing() : std::decay_t<decltype(session.swap_timing())>{};
            log_line(log, "stream_publish_bind frame=%u assemble_ms=%.3f opacity_ms=%.3f plan_ms=%.3f looks_ms=%.3f "
                     "tables_ms=%.3f shaders_ms=%.3f images_ms=%.3f names_ms=%.3f run_ms=%.3f preempted=%u moved=%u",
                     frame, (assembled-updated)/1000., (lit-assembled)/1000., (planned-lit)/1000.,
                     (dressed-planned)/1000., (bound-dressed)/1000., parts.shaders_us/1000., parts.images_us/1000.,
                     parts.tables_us/1000., (bind_time.run_us-began.run_us)/1000.,
                     bind_time.preempted-began.preempted, bind_time.moved-began.moved);
            log_line(log, "stream_publish_commit frame=%u sync_ms=%.3f weapons_ms=%.3f sounds_ms=%.3f run_ms=%.3f "
                     "preempted=%u moved=%u", frame, turned.sync_ms, turned.weapons_ms, turned.sounds_ms,
                     (commit_time.run_us-bind_time.run_us)/1000., commit_time.preempted-bind_time.preempted,
                     commit_time.moved-bind_time.moved);
            log_line(log, "stream_publish_clock frame=%u start_us=%llu bind_us=%llu commit_us=%llu end_us=%llu core=%d",
                     frame, (unsigned long long)start, (unsigned long long)updated, (unsigned long long)bound,
                     (unsigned long long)committed, commit_time.core);
            log_lock_waits(log, frame, "update", update_waits);
            log_lock_waits(log, frame, "bind", bind_waits);
            log_lock_waits(log, frame, "commit", commit_waits);
            stream_memory("published");
            const auto& pools = resident.pools();
            log_line(log, "stream_usage frame=%u heap=%u vertex=%u index=%u texture=%u light=%u lod=%u",
                     frame, logged_heap().used, unsigned(pools.used(levels::Vertex)),
                     unsigned(pools.used(levels::Index)), unsigned(pools.used(levels::Texture)),
                     unsigned(pools.used(levels::Light)), unsigned(pools.used(levels::Lod)));
        }
        return true;
    };
    std::vector<particles::VisualCommand> effect_commands;
    particles::VisualFrame effect_frame;
    const auto particle_world = [&]() -> World& {
        return options.me_sp01 ? options.me_sp01->story().scene.world : options.me_world->world;
    };
    if (live_me) {
        if (scripted || options.qualification ||
            (!streamed && !live_view_me(options, plan, renderer, camera, log, &sp01_last_resolved))) return 1;
        const auto hud_start = now_us();
        if (!hud || !options.me_audio || !hud_stream.init(renderer, streamed) || !hud_stream.sync(*hud)) {
            log_line(log, "%s HUD init failed", live_tag);
            return 1;
        }
        renderer.me_hud = &hud_stream;
        log_line(log, "hud_init_ms=%.3f", (now_us() - hud_start) / 1000.);
        log_line(log, "%s live HUD %s textured=%d batches=%u%s%s", live_tag,
                 me_language_code(hud->state().language),
                 int(hud_stream.textured_ui()), unsigned(hud_stream.batch_count()),
                 hud_stream.ui_error().empty() ? "" : " err=", hud_stream.ui_error().c_str());
        const auto character_start = now_us();
        const auto dir = options.me_sp01 ? options.me_sp01->character_directory()
                                         : (options.texture_dir + "/characters");
        set_skin_impl(SkinImpl::Neon);
        if (options.me_sp01) {
            auto& sp01_cast = options.me_sp01->characters();
            // The meshes go to the GPU once, and this renderer draws every zone.
            sp01_cast.keep_weapons(streamed);
            if (sp01_cast.upper.vertices.empty() && !options.me_sp01->load_characters(why)) {
                log_line(log, "SP01 characters load failed: %s", why.c_str());
                return 1;
            }
            const auto dynamic_caps = sp01_cast.draw_capacities();
            const size_t max_npc_verts = dynamic_caps.empty() ? 0 : dynamic_caps.front();
            if (!renderer.upload_character(sp01_cast.upper, dir, log) ||
                !renderer.upload_character_parts(sp01_cast.parts, dir, log) ||
                (!dynamic_caps.empty() && !renderer.upload_npc_meshes(sp01_cast.npcs, {}, dir, log, dynamic_caps))) {
                log_line(log, "SP01 characters failed: %s %s", why.c_str(), renderer.error());
                return 1;
            }
            if (const auto* street = sp01_cast.people(); street && !renderer.upload_crowd(*street, dir, log))
                log_line(log, "SP01 people in the street are not drawn: %s", renderer.error());
            if (const auto* marks = sp01_cast.marks(); marks && !renderer.upload_marks(dir, *marks, log))
                log_line(log, "SP01 marks of shots are not drawn");
            renderer.set_character_visible(true);
            sp01_rows.assign(dynamic_caps.size(), {});
            sp01_npc_vis.assign(dynamic_caps.size(), 0);
            if (!sp01_npc_vis.empty()) renderer.set_npc_visible(sp01_npc_vis);
            log_line(log, "SP01 live rigs upper=%u lower=%u npc_meshes=%u dynamic_slots=%u max_npc_verts=%u",
                     unsigned(sp01_cast.upper.vertices.size()),
                     unsigned(sp01_cast.parts[0].vertices.size()),
                     unsigned(sp01_cast.npcs.size()),
                     unsigned(dynamic_caps.size()),
                     unsigned(max_npc_verts));
        } else {
            const bool loaded = [&] {
                Sp00CelesteFallback fallback(dir);
                return cast.load(options.me_world->world, dir, why);
            }();
            if (!loaded ||
                !renderer.upload_character(cast.upper, dir, log) ||
                !renderer.upload_character_parts(cast.parts, dir, log) ||
                !renderer.upload_npc_meshes(cast.npcs, cast.instance_meshes, dir, log)) {
                log_line(log, "SP00 characters failed: %s %s", why.c_str(), renderer.error());
                return 1;
            }
            renderer.set_character_visible(true);
            sp00_visible = cast.visible;
            renderer.set_npc_visible(sp00_visible);
            if (!cast.weapon_warning().empty())
                log_line(log, "SP00 weapon visuals disabled: %s", cast.weapon_warning().c_str());
            log_line(log, "SP00 live rigs upper=%u lower=%u celeste=%u",
                     unsigned(cast.upper.vertices.size()), unsigned(cast.parts[0].vertices.size()),
                     unsigned(cast.npcs[0].vertices.size()));
        }
        // Allocate the second vertex buffer while the loading frame still
        // owns the display. Slot zero is now reserved for the first submit.
        if (!renderer.prepare_skin_slot(0)) {
            log_line(log, "%s skin ring allocation failed", live_tag);
            return 1;
        }
        characters_ms = (now_us() - character_start) / 1000.;
        const auto free_video = stream_memory(streamed ? "before_pools" : "zone_ready");
        if (streamed) {
            const auto video_limit = levels::level_video_limit(std::max(0, free_video),
                options.limit_video ? 80 * levels::MiB : UINT32_MAX);
            log_line(log, "stream_budget video=%u phy_lights=%u", unsigned(video_limit), options.phy_lights);
            if (!renderer.open_levels(options.level_pack, video_limit, options.phy_lights)) {
                log_line(log, "stream open failed: %s", renderer.error());
                return 1;
            }
            options.me_sp01->story().streaming->set_owner_log(log);
            if (options.me_sp01->story().streaming->sliced())
                options.me_sp01->story().streaming->set_slice_time(budget.target_us);
            if (!publish_levels(1, now_us()) ||
                !live_view_me(options, plan, renderer, camera, log, &sp01_last_resolved)) return 1;
            if (options.restore_started) log_line(log, "stream_restore_wait_ms=%.3f",
                                                  (now_us()-options.restore_started)/1000.);
        }
        // Optional pictures and the smoke surface get only what is left after
        // skin, level pools and the initial publication, before the first frame.
        try {
            if (auto* life = particle_world().particle_life(); life && particles::looks().size()) {
                draw_effects = renderer.init_particle_looks(AMR_VITA_DATA_ROOT "/particles/textures",
                                                            particle_pictures(*life, particle_world().linker()), log);
                if (!draw_effects) log_line(log, "%s particles are not drawn: %s", live_tag, renderer.error());
            }
        } catch (const std::bad_alloc&) {
            log_line(log, "%s particles disabled: out of memory at load", live_tag);
        }
    } else
#endif
    if (scripted) {
        const auto& start = options.views.front();
        camera.x = start.x; camera.y = start.y; camera.z = start.z;
        camera.yaw = start.yaw * kPi / 180;
        camera.pitch = start.pitch * kPi / 180;
        camera.fov_y = camera_vertical_fov(start.hfov, 960.f / 544.f);
    } else camera_at_player_start(&camera);
    log_line(log, "camera start (%.0f %.0f %.0f) yaw %.2f deg pitch %.2f deg, fov %.0f, "
                  "near %.0f far %.0f UE units",
             camera.x, camera.y, camera.z, camera.yaw * 180.0f / kPi,
             camera.pitch * 180.0f / kPi, camera.fov_y * 180.0f / kPi, camera.znear,
             camera.zfar);

    if (!set_scene_sampling_mode(log)) return 1;
    const auto boot_start = options.loading_frame && options.loading_frame->start_us
                                ? options.loading_frame->start_us : load_start;
    std::vector<double> frame_ms;
    frame_ms.reserve(options.autoexit && options.max_frames > 0 ? size_t(options.max_frames)
                                                               : 4096);
    double interval_ms = 16.7;
    int frames = 0;
    int pad_errors = 0;
#ifdef ME_VITA
    perf::RootTick phases{};
    uint64_t swap_trigger = 0, banner_end = 0;
    DeviceRecord::Shown device_frame;
    // Diagnostics stay off the critical path: both lanes write to a stable
    // slot of the probe, without a queue or logging.
    FrameProbe no_probe;
    FrameProbe& probe = live_me && options.frame_probe ? *options.frame_probe : no_probe;
    const uint64_t probe_first = probe.count();
    DeviceRecord no_record;
    DeviceRecord& record = live_me && options.device_record ? *options.device_record : no_record;
    record.open_scene(options.me_sp01 ? options.me_sp01->chapter_id() : "SP00",
                      options.me_sp01 ? options.me_sp01->story().active_checkpoint() : std::string());
    auto save_probe = [&](uint64_t end) {
        const auto checkpoint = options.me_sp01 ? options.me_sp01->story().active_checkpoint() : std::string();
        if (!probe.write(options.frame_probe_path, options.scene_path, checkpoint, end))
            log_line(log, "frame probe: cannot write %s", options.frame_probe_path.c_str());
        if (auto* gpu = live_me ? options.gpu_frames : nullptr; gpu && gpu->on()) {
            const bool written = gpu->write(options.gpu_frames_path, options.scene_path, checkpoint);
            log_line(log, "gpu_measure %s: noted %llu lost %llu, clocks now arm %d bus %d gpu %d xbar %d", written ? "written" : "NOT WRITTEN",
                     (unsigned long long)gpu->count(), (unsigned long long)gpu->lost(), scePowerGetArmClockFrequency(),
                     scePowerGetBusClockFrequency(), scePowerGetGpuClockFrequency(), scePowerGetGpuXbarClockFrequency());
        }
        if (log) record.write([&](const std::string& line) { log(line.c_str()); });
        perf::spawn_lines([&](const char* line) { log_line(log, "%s", line); });
    };
    perf::RootTick previous_phases{};
    uint64_t tick_us = 0, sync_us = 0, skin_us = 0, draw_us = 0, join_us = 0;
    uint64_t draw_sel_us = 0, draw_lod_us = 0, draw_sort_us = 0, draw_submit_us = 0, draw_end_us = 0;
    double previous_wait_ms = 0;
    unsigned present_interval = options.vsync_interval;
#endif
    struct Observation { unsigned serial; double vertex, fragment; };
    std::vector<Observation> observations;
    if (options.gpu_deferred) observations.reserve(scripted ? options.views.size()*size_t(options.view_frames) : 10000);
    unsigned last_observed = 0;
    auto observe = [&]() {
        const auto& gpu = renderer.gpu_timing();
        if (!options.qualification || !gpu.valid() || gpu.serial() == last_observed) return;
        last_observed = gpu.serial();
        if (options.gpu_deferred) observations.push_back({gpu.serial(), gpu.vertex_ms(), gpu.fragment_ms()});
        else log_line(log,"scene gpu frame %u submit_to_vertex_done %.3f submit_to_fragment_done %.3f ms CPU-observed notification latency", gpu.serial(),gpu.vertex_ms(),gpu.fragment_ms());
    };
    std::vector<double> view_ms, intervals;
    size_t view=0;
    auto summary = [&](const char* name, std::vector<double> values) {
        if(values.empty()) return;
        std::sort(values.begin(),values.end());
        log_line(log,"scene view %u %s samples %u min %.3f median %.3f p99 %.3f max %.3f",
            unsigned(view), name, unsigned(values.size()),values.front(),values[values.size()/2],
            values[size_t(std::ceil(values.size()*.99))-1],values.back());
    };
    bool done = false;
#ifdef ME_VITA
    // Destroy the owner first on every exit, including an exception from the VM.
    SceneFramePipeline render_owner(live_me && !options.serial_lanes, options.hold_first ? live_me : options.me_sp01 &&
        options.me_sp01->story().active_checkpoint() == "Rooftop_Action", options.snapshot_serial);
    settle_draw = [&] { render_owner.wait(); };
    uint64_t early_frames = 0, early_us = 0;  // snapshots made while the picture before waited for the display
    auto record_interval = [&](double ms) {
        if (frame_ms.size() < 4096) frame_ms.push_back(ms);
        else frame_ms[size_t(frames - 1) % frame_ms.size()] = ms;
    };
#endif
    log_line(log, "characters_ms=%.3f total_boot_ms=%.3f", characters_ms, (now_us() - boot_start) / 1000.);
#ifdef ME_VITA
    if (live_me && !options.me_audio->start_live_output()) return 1;
    bool sound_held = options.hold_first && live_me;
    if (sound_held) options.me_audio->hold_output(true);
    if (live_me && options.me_textures && !options.me_next_textures.empty() &&
        options.me_textures->start(options.me_next_textures))
        log_line(log, "render: prefetching next zone textures");
    if (options.me_scene_ready) *options.me_scene_ready = true;
    constexpr unsigned long long heap_log_us = 60000000ULL;
    unsigned long long next_heap_log = now_us() + heap_log_us;
#endif
    unsigned long long last = now_us(), last_tick = last;
    const unsigned long long start = last;
    while (!done) {
        if(options.qualification && now_us()-load_start > 210000000ULL) {
            log_line(log,"scene: qualification exceeded 210 s wall cap");renderer.shutdown();return 1;
        }
        SceCtrlData pad{};
#ifdef ME_VITA
        // The game would wait for the renderer after its tick. It waits here first, then the pad is as young as it can be.
        uint64_t pad_wait = 0;
        if (std::exchange(pad_waits, false)) {
            if (const auto wait = pad_room.wait()) {
                const auto from = now_us();
                sceKernelDelayThread(wait);
                pad_wait = now_us() - from;
                ++pad_frames;
                pad_us += pad_wait;
            }
        }
        float replay_dt = 0.f;
        if (menu_pictures) {
            if (const auto name = menu_pictures->take(now_us()); !name.empty()) {
                render_owner.wait();
                const char* failed = write_screen_picture((std::string(AMR_VITA_DATA_ROOT "/") + name).c_str());
                log_line(log, "menu picture %s: %s", name.c_str(), failed ? failed : "written");
            }
        }
        if (live_me) {
#ifdef ME_AUTO_PLAYER
            if (options.route) {
                if (options.route->pending() && frames) {
                    render_owner.wait();
                    options.route->screenshot();
                }
                if (options.route->done()) break;
                constexpr unsigned chord = SCE_CTRL_START | SCE_CTRL_SELECT;
                if (sceCtrlPeekBufferPositive(0,&pad,1)>0 && (pad.buttons & chord)==chord) break;
                pad.buttons = 0;
                replay_dt = 1.f/30;
            } else
#endif
            if (options.me_replay) {
                // Keep the physical abort chord available throughout a replay.
                constexpr unsigned chord = SCE_CTRL_START | SCE_CTRL_SELECT;
                if (sceCtrlPeekBufferPositive(0, &pad, 1) > 0 && (pad.buttons & chord) == chord) {
                    log_line(log, "ME replay aborted at frame=%d", frames);
                    break;
                }
                if (!live_pad.input.poll(pad, [&](SceCtrlData* out, int) {
                        return int(options.me_replay->next(*out, replay_dt));
                    })) {
                    log_line(log, "ME replay finished frames=%u", options.me_replay->cursor());
                    break;
                }
            } else if (!live_pad.input.poll(pad, [](SceCtrlData* history, int count) {
                    return sceCtrlPeekBufferPositive(0, history, count);
                })) ++pad_errors;
        } else
#endif
        if (sceCtrlPeekBufferPositive(0, &pad, 1) <= 0) {
            ++pad_errors;
            std::memset(&pad, 0, sizeof pad);
            pad.lx = pad.ly = pad.rx = pad.ry = 128;
        }
        bool stop = (pad.buttons & SCE_CTRL_START) != 0;
#ifdef ME_VITA
        if (hud) stop = stop && (pad.buttons & SCE_CTRL_SELECT);
#endif
        if (stop) {
            log_line(log, "scene: START pressed, stopping");
            break;
        }
#ifdef ME_VITA
        // Inspect the authored full-strength LOI tint without simulating the
        // tutorial controller's distance, hint or checkpoint state.
        if (!live_me) renderer.set_runner_vision((pad.buttons & SCE_CTRL_SQUARE) != 0);
#endif
        const unsigned long long tick = now_us();
#ifdef ME_VITA
        const unsigned long long begun = tick - pad_wait;  // the time step does not shake with the wait
#else
        const unsigned long long begun = tick;
#endif
        const double wall_ms = double(begun - last) / 1000.0;
        float dt = float(wall_ms / 1000.0);
        if (dt > 0.1f) dt = 0.1f;
        if (dt < 0.0005f) dt = 0.0005f;
        last = begun;

#ifdef ME_VITA
        // Tells a slow leak from data that is loaded once.
        if (heap_log && live_me && tick >= next_heap_log) {
            next_heap_log = tick + heap_log_us;
            const auto heap = logged_heap();
            log_line(log, "play_heap frame=%d uordblks=%u arena=%u", frames + 1, heap.used, heap.arena);
        }
        FrameRecord* const last_cost = frames ? probe.at(probe.count() - 1) : nullptr;
        FrameRecord* const cost = live_me ? probe.begin() : nullptr;
        if (cost) {
            cost->start = tick;
            cost->frame = uint32_t(frames + 1);
            count_lock_waits();
            take_lock_waits();
        }
        if (last_cost) last_cost->interval = uint32_t(tick - last_cost->start);
        const auto io_start = cost ? begin_tick_io() : IoCounters{};
        const auto thread_start = cost ? ThreadMark::now() : ThreadMark{};
        ThreadMark thread_joined;
        uint64_t joined_at = 0, published_at = 0, dressed_at = 0, viewed_at = 0;
        if (live_me) {
            if (cost || streamed) previous_phases = phases;
            if (frames) record_interval(wall_ms);
            if (replay_dt > 0.f) {
                ++fixed_frames;
                dt = replay_dt;
            } else if (frames && wall_ms > 50.) {
                clipped_ms += wall_ms - 50.;
            }
            const auto previous_menu = hud->state().menu;
            // Our own pause stands in when the page of the game had no room.
            const bool plain = menus && previous_menu != MeHudMenu::None;
            const bool was_paused = (menus && menus->paused()) || previous_menu != MeHudMenu::None;
            auto menu_key = [&](MeHudKey key) {
                const auto action = options.me_sp01 ? options.me_sp01->press_hud(key)
                                                    : options.me_world->press_hud(key);
                if (action == MeHudAction::OptionChanged && hud->profile())
                    options.me_audio->set_master_volume(hud->profile()->audio_volume / 100.0f);
                if ((action == MeHudAction::QuitToMenu || action == MeHudAction::Restart) &&
                    options.me_exit_action) {
                    *options.me_exit_action = action;
                    done = true;
                }
            };
            if (menus && !plain) {
                // An order of the last frame: every scene is closed, the world goes away.
                if (const auto order = menus->take_order()) {
                    log_line(log, "%s menu order go=%d chapter=%s checkpoint=%s", live_tag, int(order.go),
                             me_chapter_id(order.chapter), order.checkpoint.c_str());
                    if (options.me_order) *options.me_order = order;
#ifdef ME_AUTO_PLAYER
                    if (options.route && options.me_sp01) options.route->leave(*options.me_sp01, order);
#endif
                    done = true;
                } else {
                    MeMenuPad pad;
                    const auto& input = live_pad.input;
                    pad.buttons = input.last.buttons | input.pressed;  // a short press counts too
                    pad.lx = (int(input.last.lx) - 128) / 128.f;
                    pad.ly = (128 - int(input.last.ly)) / 128.f;
                    pad.dt = dt;
#ifdef ME_AUTO_PLAYER
                    if (options.route) pad.buttons |= hint_reader.button(*menus);
#endif
                    menus->keys(pad);
                    live_pad.input.menu_consumed |= menus->taken();
                    if (menus->take_plain_pause()) menu_key(MeHudKey::Start);
                }
            } else {
                live_pad.menu(was_paused, menu_key);
            }
            if (done) {
                options.me_audio->set_paused(true);
                break;
            }
            const bool paused = (menus && menus->paused()) || hud->state().menu != MeHudMenu::None;
            if (paused != was_paused) {
                options.me_audio->set_paused(paused);
                log_line(log, "%s live pause=%d", live_tag, int(paused));
            }
            const auto* me = (options.me_sp01 ? options.me_sp01->story().scene.world : options.me_world->world).vm().me_state;
            const auto sample =
#ifdef ME_AUTO_PLAYER
                options.route && !(menus && menus->paused() && (options.me_sp01 || menus->hint_open())) ? (options.me_sp01 ? options.route->next(*options.me_sp01) : options.route->next(*options.me_world)) :
#endif
                live_pad.gameplay(dt, paused, was_paused, hud->profile(), me && me->input && me->input->sticks_swapped());
            perf::TickTimers timers(cost ? &cost->timers : nullptr);
            if (paused) {
                hud_ms += double(sample.dt) * 1000.;
                const auto elapsed = uint32_t(hud_ms);
                hud_ms -= elapsed;
                hud->tick(elapsed);
                perf::RootTickScope scope(&phases);
                perf::RootZone<perf::RootAudio> audio;
                if (!options.me_audio->pump(sample.dt)) return 1;
            } else {
                if (options.me_sp01) {
                    if (perf::root_border) pmu().begin_tick(uint32_t(frames));
                    if (auto& stream = options.me_sp01->story().streaming; streamed && !options.stream_fixed && stream->sliced())
                        stream->set_tick_end(frame_room.end(begun, present_interval), budget.target_us);
                    perf::RootTickScope scope(&phases);
                    if (!options.me_sp01->tick_pad(sample)) return 1;
                    if (perf::root_border) pmu().end_tick();
                    if (options.me_sp01_zone_swap && (streamed ? options.me_sp01->chapter_transition_pending()
                                                              : options.me_sp01->pending_zone_swap())) {
#ifdef ME_AUTO_PLAYER
                        if (options.route && options.me_sp01->chapter_transition_pending())
                            options.route->chapter_transition(*options.me_sp01);
#endif
                        *options.me_sp01_zone_swap = true;
                        done = true;
                        swap_trigger = now_us();
                        log_line(log, "SP01 Pt1->Pt2 zone swap triggered at frame=%d arrival_tick_ms=%.3f",
                                 frames + 1, (swap_trigger - tick) / 1000.);
                        break;
                    }
                } else {
                    hud_ms += double(sample.dt) * 1000.;
                    const auto elapsed = uint32_t(hud_ms);
                    hud_ms -= elapsed;
                    hud->tick(elapsed);
                    perf::RootTickScope scope(&phases);
                    options.me_world->tick_pad(sample);
                }
            }
            if (menus) menus->step(sample.dt);
            // A sequence may open the completion or objectives panel
            // during the world tick, after the pad menu has been processed.
            const auto menu = hud->state().menu;
            const bool still = (menus && menus->paused()) || menu != MeHudMenu::None;
            if (options.me_audio->paused() != still) options.me_audio->set_paused(still);
            if (menu != previous_menu)
                log_line(log, "%s live menu frame=%d sample=%u from=%d to=%d complete=%d",
                         live_tag, frames + 1, options.me_replay ? options.me_replay->cursor() : 0,
                         int(previous_menu), int(menu), int(menu == MeHudMenu::Complete));
            if (previous_prompt != hud->state().prompt || previous_subtitle != hud->state().subtitle) {
                previous_prompt = hud->state().prompt;
                previous_subtitle = hud->state().subtitle;
                log_line(log, "%s live HUD frame=%d prompt=%.116s voice=%.76s",
                         live_tag, frames + 1, previous_prompt.c_str(), previous_subtitle.c_str());
            }
            const auto simulated = now_us();
            const auto tick_io = cost ? io_delta(io_start) : IoCounters{};
            const auto thread_ticked = cost ? ThreadMark::now() : ThreadMark{};
            const auto tick_waits = cost ? take_lock_waits() : LockWaits{};
            // N+1 may simulate during N's skin and submission. Do not mutate
            // any render-owned snapshot or read renderer stats until it joins.
            // With early_snapshot the job lets go before it waits for the display. A menu, a pause, the end of a zone
            // and the first pictures wait for all of it, and so does a change of levels (publish_levels).
            const bool early = options.early_snapshot && options.me_sp01 && streamed && !sound_held && !done && !paused && !was_paused &&
                               menu == MeHudMenu::None && previous_menu == MeHudMenu::None && !options.me_sp01->chapter_transition_pending();
            if (early) render_owner.wait_released();
            else render_owner.wait();
            if (sound_held && !render_owner.holds_first()) {
                options.me_audio->hold_output(false);
                sound_held = false;
            }
            const auto joined = now_us();
            joined_for = joined - simulated;
            join_us += joined_for;
            // Time only the event logs that actually fire. Periodic
            // diagnostics are emitted after both lanes have drained.
            auto snapshot_log = [&](const char* format, auto... args) {
                const auto begin = cost ? now_us() : 0;
                log_line(log, format, args...);
                if (cost) cost->logging += uint32_t(now_us() - begin);
            };
            if (cost) {
                // A long tick, one that waited, and the two after a show.
                const auto wall = simulated - tick, ran = uint64_t(thread_ticked.run_us - thread_start.run_us);
                if (wall >= 40000 || wall > ran + 3000 || (published_frame && unsigned(frames) < published_frame + 2)) {
                    const auto laps = options.me_sp01 ? options.me_sp01->tick_laps() : Sp01VitaSession::TickLaps{};
                    const auto stream_ns = phases.ns[perf::RootStreaming] - previous_phases.ns[perf::RootStreaming];
                    snapshot_log("tick_run frame=%d at_us=%llu tick_ms=%.3f run_ms=%.3f preempted=%u moved=%u core=%d "
                                 "start_ms=%.3f story_ms=%.3f hud_ms=%.3f events_ms=%.3f sounds_ms=%.3f "
                                 "stream_ms=%.3f io_ms=%.3f io_reads=%llu io_max_us=%llu io_file=%s", frames + 1,
                                 (unsigned long long)tick, wall/1000., ran/1000., thread_ticked.preempted - thread_start.preempted,
                                 thread_ticked.moved - thread_start.moved, thread_ticked.core, laps.start_us/1000.,
                                 laps.story_us/1000., laps.hud_us/1000., laps.events_us/1000., laps.sounds_us/1000.,
                                 stream_ns/1000000., tick_io.read_us/1000., (unsigned long long)tick_io.reads,
                                 (unsigned long long)tick_io.max_us, tick_io.max_file[0] ? tick_io.max_file : "-");
                    log_lock_waits(log, unsigned(frames + 1), "tick", tick_waits);
                }
                thread_joined = ThreadMark::now();
                joined_at = joined;
            }
            if (auto* kismet = options.me_sp01 ? options.me_sp01->story().scene.world.kismet() : nullptr) {
                kismet->slow_op_us = cost ? 10000 : -1;  // for the next tick
                for (const auto& op : kismet->take_slow_ops())
                    snapshot_log("slow_op frame=%d own_ms=%.3f %s%d op=%s", frames + 1, op.own_us/1000.,
                                 op.input < 0 ? "update=" : "input=", std::max(op.input, 0), op.path.c_str());
            }
            // The game stands still here. The frame before this one gets its
            // GPU times later, so it stays for the next write.
            if (cost && paused && !was_paused && frames) save_probe(probe.count() - 2);
            if (streamed && !done) {
                auto& story = options.me_sp01->story();
                const auto work = unsigned((phases.ns[perf::RootStreaming] - previous_phases.ns[perf::RootStreaming])/1000);
                const bool busy = !story.streaming->arrivals_idle();
                if (work >= 1000 || busy)
                    stream_work.push_back({unsigned(frames+1), unsigned(story.scene.world.frame()),
                                           unsigned(simulated-tick), work, story.streaming->slice_time(), story.streaming->slice_units()});
                stream_end = paused ? 0 : story.streaming->finished_at();
                // tools/trial_spread.py reads them: a room that never changes is a fault.
                if (!paused && !options.stream_fixed && story.streaming->sliced() && first_rooms.size() < 100)
                    first_rooms.push_back(story.streaming->room());
                if (!paused && story.streaming->sliced()) {
                    budget.sample(unsigned(simulated-tick), work);
                    if (options.stream_fixed) {
                        story.streaming->set_slice_time(budget.target_us);
                        story.streaming->set_wait_rise(options.stream_wait_flat ? 0 : Streaming::kWaitMostUs);
                    }
                }
                if (!publish_levels(frames + 1, tick)) return 1;
            }
            if (!streamed && options.me_sp01_zone_swap && options.me_sp01) {
                // Capture the Kismet request on the last rendered frame
                // before streaming clears the first set of actors. Keep
                // simulating and submitting all frames during the handoff.
                const bool requested = options.me_sp01->leaving_first_zone();
                // Retry once on departure and again when Pt1 packages leave.
                if (!requested) prefetch_packages = SIZE_MAX;
                else if (!paused && menu == MeHudMenu::None && options.me_prefetch_geometry) {
                    const auto packages = options.me_sp01->story().scene.world.linker().packages().size();
                    if (packages < prefetch_packages) {
                        prefetch_packages = packages;
                        options.me_prefetch_geometry();
                    }
                }
                if (requested != showing_zone_load) {
                    showing_zone_load = requested;
                    renderer.set_zone_loading(requested ? me_loading_banner(hud->state().language) : nullptr);
                    snapshot_log("SP01 zone loading=%d frame=%d", int(requested), frames + 1);
                }
            }
            if (cost) published_at = now_us();
            auto& live_world = options.me_sp01 ? options.me_sp01->story().scene.world : options.me_world->world;
            if (const auto* state = live_world.vm().me_state) {
                runner_materials.capture(state->runner_vision, [&](size_t i, float strength) {
                    if (!material_states.runner(i, strength)) renderer.set_runner_strength(i, strength);
                });
                material_states.capture(state->material_params, live_world.get_float(live_world.world_info(), "TimeSeconds"), [&](size_t i, size_t look) {
                    renderer.set_material_look(i, look);
                }, [&](size_t i, const float* rgb) { renderer.set_material_colour(i, rgb); },
                   [&](size_t a, size_t b, float t) { renderer.crossfade(a, b, t); },
                   [&](size_t i, float scale) { renderer.set_material_opacity(i, scale); });
                renderer.set_film_states(state->material_params, !paused && menu == MeHudMenu::None);
                worn_materials.capture(state->material_params, [&](size_t i, bool on) { renderer.turn_material(i, on); });
                if (scene_lamps) {
                    auto& lamps = live_world.vm().me_state->scene_lamps;
                    lamps.update(live_world);
                    renderer.set_scene_lamps(lamps.live(), lamps.surface());
                }
            }
            if (cost) dressed_at = now_us();
            if (const auto* profile = hud->profile()) {
                const auto next = me_present_interval(profile->perf_mode);
                if (present_interval != next) {
                    present_interval = next;
                    renderer.set_present_interval(next);
                    snapshot_log("%s live present interval=%u at 960x544", live_tag, next);
                }
            }
            if (cost) {
                cost->flags = uint16_t((paused || menu != MeHudMenu::None ? FrameProbe::Paused : 0) |
                                       (options.me_replay ? FrameProbe::Replay : 0));
                cost->tick = uint32_t(simulated - tick);
                cost->join = uint32_t(joined - simulated);
                auto us = [&](perf::RootPhase p) {
                    return uint32_t((phases.ns[p] - previous_phases.ns[p]) / 1000);
                };
                cost->world = us(perf::RootWorld);
                cost->anim = us(perf::RootAnimTree);
                cost->script = us(perf::RootScript);
                cost->collision = us(perf::RootCollision);
                cost->kismet = us(perf::RootKismet);
                cost->audio = us(perf::RootAudio);
                for (int p = 0; p < perf::RootCount; ++p)
                    cost->own[p] = uint16_t(std::min<uint64_t>((phases.own[p] - previous_phases.own[p]) / 2000, 65535));
            }
            const auto view_start = cost ? now_us() : 0;
            if (!live_view_me(options, plan, renderer, camera, log, &sp01_last_resolved,
                              &render_owner.snapshot_lane(), cost)) return 1;
            if (cost) {
                // Charge only exposed view and binding time. Character work overlaps it.
                const auto elapsed = uint32_t(now_us() - view_start);
                const auto capture = cost->player + cost->guards + cost->props + cost->weapons;
                cost->bindings = elapsed - std::min(elapsed, capture);
                viewed_at = now_us();
            }
            if (options.me_sp01) {
                auto& sp01_cast = options.me_sp01->characters();
                renderer.set_aircraft_surface(sp01_cast.aircraft());
                const auto& player_light = sp01_cast.player_light();
                light_player(player_light);
                for (; sp01_undrawn < sp01_cast.undrawn().size(); ++sp01_undrawn)
                    snapshot_log("SP01 cast not drawn: %s", sp01_cast.undrawn()[sp01_undrawn].c_str());
                if (auto* mix = audio_instance())
                    for (const auto& late : mix->take_late())
                        snapshot_log("sound_late frame=%d ms=%.1f ticks=%u start=%d wave=%s", frames + 1,
                                     late.frames / 48., (late.frames + 1599) / 1600, int(late.start), late.wave.c_str());
                if (!sp01_npc_vis.empty()) {
                    const size_t n_slots = sp01_npc_vis.size();
                    size_t visible_now = 0;
                    for (size_t i = 0; i < n_slots; ++i) {
                        const int mesh = sp01_cast.draw_mesh(i);
                        if (mesh >= 0) {
                            bool keep_light = false;
                            if (sp01_cast.take_row(i, sp01_rows[i], &keep_light))
                                renderer.set_npc_dynamic_mesh(i, mesh, keep_light);
                            renderer.set_npc_carry(i, sp01_cast.draw_carry(i));
                            renderer.set_npc_red(i, sp01_cast.draw_red(i));
                            renderer.set_npc_shade(i, sp01_cast.draw_shade(i));
                            size_t body = 0;
                            const auto* shadow = sp01_cast.draw_shadow(i, &body);
                            renderer.set_npc_shadow(i, shadow, body);
                            sp01_npc_vis[i] = 1;
                            ++visible_now;
                        } else {
                            sp01_npc_vis[i] = 0;
                        }
                    }
                    renderer.set_npc_visible(sp01_npc_vis);
                    if (visible_now != sp01_prev_visible_npcs) {
                        sp01_prev_visible_npcs = visible_now;
                        snapshot_log("SP01 live draws visible=%u/%u frame=%d",
                                 unsigned(visible_now), unsigned(n_slots), frames + 1);
                    }
                }
            } else {
                if (!cast.capture(options.me_world->world)) {
                    snapshot_log("SP00 live pose capture failed");
                    return 1;
                }
                const auto& player_light = cast.player_light();
                light_player(player_light);
                for (size_t i = 0; i < cast.visible.size(); ++i) {
                    if (i) renderer.set_npc_red(i, cast.draw_red(i));
                    renderer.set_npc_shade(i, cast.draw_shade(i));
                }
                // Each fall ends somewhere else, so the light is read in the air and again where it lies.
                if (cast.take_dropped_light()) renderer.relight_npc(3);
                if (sp00_visible != cast.visible) {
                    if (sp00_visible[0] != cast.visible[0])
                        snapshot_log("SP00 Celeste visible=%d frame=%d", int(cast.visible[0]), frames + 1);
                    if (cast.visible.size() == 4 &&
                        (sp00_visible[1] != cast.visible[1] || sp00_visible[2] != cast.visible[2] ||
                         sp00_visible[3] != cast.visible[3]))
                        snapshot_log("SP00 weapon player=%d partner=%d frame=%d",
                                 int(cast.visible[1]), int(cast.visible[2]), frames + 1);
                    sp00_visible = cast.visible;
                    renderer.set_npc_visible(sp00_visible);
                }
            }
            const bool show_body = options.me_sp01 ? options.me_sp01->characters().first_person_visible()
                                                   : cast.first_person_visible();
            if (show_body != first_person_visible) {
                first_person_visible = show_body;
                renderer.set_character_visible(show_body);
            }
            const auto hud_start = cost ? now_us() : 0;
            const auto logged = cost ? cost->logging : 0;
            const auto telemetry = options.me_sp01 ? options.me_sp01->story().hud_telemetry()
                                                   : options.me_world->hud_telemetry();
            // With the pictures of the PC, the red border that stood for them goes.
            const bool pictures = renderer.set_hit_picture(telemetry.hit);
            renderer.set_flares(telemetry.flares);
            hud->set_health_ratio(pictures ? 1.f : telemetry.health_ratio);
            hud->set_hit_flash(pictures ? 0.f : telemetry.hit_flash);
            hud->set_reaction_ratio(telemetry.reaction_active ? telemetry.reaction_ratio : 0.f);
            hud->set_screen_fade(telemetry.fade);
            renderer.set_screen_fade(telemetry.fade);
            renderer.set_camera_fade(telemetry.camera_fade);
            hud->set_scope(telemetry.over.scope, renderer.set_over_picture(telemetry.over));
            renderer.set_speed_blur(telemetry.speed_blur);
            renderer.set_display_gamma(telemetry.display_gamma);  // refuses the 0 of "not said"
            hud->set_enemy_targeted(telemetry.enemy_targeted);
            hud->set_pop_up(telemetry.popup);
            hud->set_reticle_mark(telemetry.reticle_mark);
            if (telemetry.reticle >= 0)
                hud->set_reticle(telemetry.reticle ? MeHudState::Reticle::Dot : MeHudState::Reticle::Off);
            bool log_audio = false;
            if (options.me_sp01 && !telemetry.active_checkpoint.empty() &&
                telemetry.active_checkpoint != prev_sp01_checkpoint) {
                prev_sp01_checkpoint = telemetry.active_checkpoint;
                log_audio = true;
                if (!paused && menu == MeHudMenu::None && options.me_prefetch_geometry &&
                    (prev_sp01_checkpoint == "After_Balance_Walk" || prev_sp01_checkpoint == "News_Chopper"))
                    options.me_prefetch_geometry();
                snapshot_log("SP01 live checkpoint frame=%d name=%s",
                         frames + 1, prev_sp01_checkpoint.c_str());
                if (auto* prof = hud->profile(); !menus && prof && !hud->save_dir().empty() &&
                    prof->last_checkpoint_name != prev_sp01_checkpoint) {
                    prof->last_checkpoint_name = prev_sp01_checkpoint;
                    save_me_profile_later(hud->save_dir(), *prof);
                }
            }
            const auto& fade = telemetry.fade;
            const ScreenQuad quad{{fade.color[0], fade.color[1], fade.color[2], fade.amount}};
            const auto* streaming = options.me_sp01 ? options.me_sp01->story().streaming.get() : nullptr;
            if (record.on())
                record.tick(&live_world, streaming ? &streaming->state() : nullptr,
                            options.me_sp01 ? options.me_sp01->story().active_checkpoint() : std::string(),
                            uint32_t(frames + 1), uint32_t(simulated / 1000), quad);
            device_frame = record.shown(quad);
            if (device_frame.record && options.me_sp01) {
                PlayerCameraPOV view;
                std::string none;
                if (options.me_sp01->player_view(view, none))
                    record.count_effects(device_frame, live_world, view, 960.f / 544);
            }
            for (MeProfileReceipt saved; take_me_profile_receipt(saved);) {
                if (saved.ok) hud->notify_saved(1200);
                else hud->notify_save_failed(4000, saved.error);
                snapshot_log("%s", describe(saved).c_str());
            }
            // Each checkpoint, and where sound is missing or refused, at most every five seconds.
            const auto sound = audio_out_stats();
            if (log_audio || ((sound.underruns != logged_underruns || sound.frames_dropped != logged_dropped) &&
                              joined >= next_gap_log)) {
                next_gap_log = joined + 5000000ULL;
                logged_underruns = sound.underruns;
                logged_dropped = sound.frames_dropped;
                snapshot_log("%s audio reserve frame=%d underruns=%llu shortage=%llu reprime=%llu dropped=%llu "
                             "queued=%llu lowest=%d", live_tag, frames + 1, (unsigned long long)sound.underruns,
                             (unsigned long long)sound.shortage_grains, (unsigned long long)sound.reprime_grains,
                             (unsigned long long)sound.frames_dropped, (unsigned long long)sound.frames_queued,
                             options.me_audio->take_lowest_queue());
                if (log_audio) report_threads([&](const char* line) { snapshot_log("%s", line); });
            }
            hud_stream.stage(*hud);
            if (menus) {
                // The thread that draws has joined, or let go (early_snapshot): it reads the list of `stage`, no scene.
                menus->give_back();
                for (const auto& note : menus->take_notes()) {
                    log_line(log, "%s menu %s", live_tag, note.c_str());
                    if (menu_pictures) menu_pictures->hear(note, now_us());
                }
            }
            if (menus) menu_draw.stage(menus->scene_open() ? &menus->runtime() : nullptr, float(simulated / 1000 % 3600000) / 1000.f);
            tick_us += simulated - tick;
            const auto staged = now_us();
            sync_us += staged - joined;
            if (cost) cost->hud = uint32_t(staged - hud_start) - (cost->logging - logged);
            auto& w = options.me_sp01 ? options.me_sp01->story().scene.world : options.me_world->world;
            auto* pc = w.local_player()->controller();
            auto* pawn = w.get_object(pc, "Pawn");
            const int move = pawn ? w.get_byte(pawn, "MovementState") : -1;
            if (options.me_world) {
                const int track = w.get_byte(w.get_object(w.world_info(), "Game"), "ActiveMovementChallenge");
                if (track != previous_track) {
                    snapshot_log("SP00 live challenge frame=%d track=%d", frames + 1, track);
                    previous_track = track;
                    hud->tutorial_challenge_started(uint8_t(track));
                }
                if (move != previous_move && move >= 0)
                    hud->tutorial_move_changed(uint8_t(track), uint8_t(move));
            }
            // Charge a wall interval to the frame that just finished, not
            // to the input sampled at the end of that interval.
            if (was_moving) {
                ++moving_frames;
                moving_us += uint64_t(wall_ms * 1000. + .5);
            }
            // A held crouch can be stationary for minutes; conversely,
            // root motion can move the pawn without reporting velocity.
            const auto pos = pawn ? w.get_vec(pawn, "Location") : last_position;
            const auto dx = pos.x - last_position.x, dy = pos.y - last_position.y, dz = pos.z - last_position.z;
            const float horizontal_sq = dx*dx + dy*dy;
            const float distance_sq = horizontal_sq + dz*dz;
            was_moving = pawn && have_position && !paused && !was_paused &&
                         distance_sq > .01f && distance_sq < 1024.f * 1024.f;
            const bool pending = have_position && pawn && !paused && horizontal_sq < 25.f &&
                                 (std::abs(sample.lx - 128) >= 40 || std::abs(sample.ly - 128) >= 40);
            const bool controlled = pending && !w.get_byte(pc, "bIgnoreMoveInput");
            if (stalls.update(sample, last_position, pos, move,
                              controlled ? w.get_byte(pawn, "Physics") : 0, controlled)) {
                ++stationary;
                const auto vel = w.get_vec(pawn, "Velocity");
                snapshot_log("%s stationary frame=%d pawn=%.1f,%.1f,%.1f state=%d "
                              "stick=%d,%d look=%d,%d btn=%u vel=%.1f,%.1f,%.1f",
                         live_tag, frames + 1, pos.x, pos.y, pos.z, move, pad.lx, pad.ly,
                         pad.rx, pad.ry, unsigned(pad.buttons), vel.x, vel.y, vel.z);
            }
            last_position = pos;
            have_position = pawn != nullptr;
            if (cost) {
                cost->x = pos.x;
                cost->y = pos.y;
                cost->z = pos.z;
            }
            if (move != previous_move) {
                snapshot_log("%s move frame=%d state=%d eye=%.1f,%.1f,%.1f buttons=%u ign=%u "
                              "pawn=%.1f,%.1f,%.1f stick=%d,%d look=%d,%d",
                         live_tag, frames + 1, move, camera.x, camera.y, camera.z, unsigned(sample.buttons),
                         unsigned(w.get_byte(pc, "bIgnoreMoveInput")), pos.x, pos.y, pos.z,
                         pad.lx, pad.ly, pad.rx, pad.ry);
                previous_move = move;
            }
        } else
#endif
        if(scripted) {
            view=size_t(frames/options.view_frames);
            const auto& p=options.views[view];
            camera.x=p.x;camera.y=p.y;camera.z=p.z;
            camera.yaw=p.yaw*kPi/180;camera.pitch=p.pitch*kPi/180;
            camera.fov_y=camera_vertical_fov(p.hfov,960.f/544.f);
            if(frames%options.view_frames==0) {
                log_line(log,"scene view %u begin frame %d hold %d warmup %d pose %.2f %.2f %.2f %.5f %.5f %.1f",
                    unsigned(view),frames+1,options.view_frames,options.warmup_frames,p.x,p.y,p.z,p.yaw,p.pitch,p.hfov);
                view_ms.clear();intervals.clear();
            }
        } else {
        const float look_x = axis(pad.rx) * kLookSpeed * dt;
        const float look_y = axis(pad.ry) * kLookSpeed * dt;
        camera_look(&camera, look_x, look_y);
        const float up = ((pad.buttons & SCE_CTRL_R1) ? 1.0f : 0.0f) -
                         ((pad.buttons & SCE_CTRL_L1) ? 1.0f : 0.0f);
        camera_move(&camera, axis(pad.ly), axis(pad.lx), up, dt, kMoveSpeed);

        }
        // Only the simulation step is capped; slow frames still count in full.
        interval_ms = interval_ms * 0.9 + wall_ms * 0.1;
        const double fps = interval_ms > 0.0 ? 1000.0 / interval_ms : 0.0;

        double drawn_ms = wall_ms;
#ifdef ME_VITA
        if (hud) {
            const auto staged = now_us();
            if (cost) cost->snapshot = uint32_t(staged - tick) - cost->tick - cost->join;
            if (cost && joined_at && (cost->snapshot >= 15000 || published_frame == unsigned(frames + 1))) {
                const auto thread = ThreadMark::now();
                log_line(log, "snapshot_run frame=%d at_us=%llu snapshot_ms=%.3f run_ms=%.3f preempted=%u moved=%u "
                         "publish_ms=%.3f materials_ms=%.3f view_ms=%.3f cast_ms=%.3f", frames + 1,
                         (unsigned long long)joined_at, (staged - joined_at)/1000.,
                         (thread.run_us - thread_joined.run_us)/1000., thread.preempted - thread_joined.preempted,
                         thread.moved - thread_joined.moved, (published_at - joined_at)/1000.,
                         (dressed_at - published_at)/1000., (viewed_at - dressed_at)/1000., (staged - viewed_at)/1000.);
                log_lock_waits(log, unsigned(frames + 1), "snapshot", take_lock_waits());
            }
            // The wait for the renderer is not work of this thread.
            if (stream_end) frame_room.sample(unsigned(staged - stream_end - joined_for));
            stream_end = 0;
            const auto* arrivals = options.pad_late && streamed ? options.me_sp01->story().streaming.get() : nullptr;
            const bool plain_play = arrivals && !done && !sound_held && !(menus && menus->paused()) && hud->state().menu == MeHudMenu::None;
            if (render_owner.busy()) {
                // The picture before still waits for the display. That wait counts as join, as it does without the flag.
                render_owner.wait();
                const auto waited = now_us() - staged;
                ++early_frames;
                early_us += waited;
                join_us += waited;
                joined_for += waited;
                if (cost) cost->join += uint32_t(waited);
            }
            // The effects belong to the job from here to its end. Without a renderer for them the commands go nowhere.
            particles::VisualSimulator* effects = nullptr;
            // Masked light planes also pan on the world clock, even without particles or optional surfaces.
            const double effects_at = live_me ? particle_world().time() : 0;
            if (particles::looks().size())
                if (auto* life = particle_world().particle_life()) {
                    life->take_visual_commands(effect_commands);
                    if (draw_effects) effects = &life->pictures();
                    if (const auto& me = particle_world().vm().me_state; effects && me) effects->pushed_by(me->force_fields.active());
                }
            if (plain_play) {
                pad_room.sample(unsigned(pad_wait + joined_for));
                pad_waits = arrivals->arrivals_idle();  // a level that arrives needs the time itself
            }
            render_owner.submit([effects, effects_at, &effect_commands, &effect_frame, cost, last_cost, device_frame, &render_owner, &renderer, &rs, &cast, &hud_stream, &menu_draw, &skin_us, &draw_us,
                                 &draw_sel_us, &draw_lod_us, &draw_sort_us, &draw_submit_us, &draw_end_us, &previous_wait_ms,
                                 sp01 = options.me_sp01, &sp01_skin_rows, &copy_rows,
                                 copy = options.skin_copy || renderer.pipelined(), serial_list = options.serial_list, camera, frames] {
                const unsigned slot = unsigned(frames) & 1u;
                if (frames && !renderer.prepare_skin_slot(slot))
                    throw std::runtime_error("ME skin ring allocation failed");
                const auto skin_start = now_us();
                bool skinned = false;
                // The list shares nothing with the skin, and skin_multi joins
                // both lanes: draw_frame finds it ready as before.
                const std::function<void()> list = [&renderer, &camera] { renderer.prepare_lod(camera); };
                const bool beside = sp01 && !serial_list;
                if (sp01) {
                    AliceDrawVertex* npc_out[Sp01VitaCharacters::kMaxDraws] = {};
                    const size_t npc_slots = std::min(renderer.npc_instance_count(),
                                                      Sp01VitaCharacters::kMaxDraws);
                    AliceDrawVertex* alternate[Sp01VitaCharacters::kMaxDraws] = {};
                    if (copy) {
                        for (size_t i = 0; i < npc_slots; ++i) npc_out[i] = renderer.npc_vertices(i);
                    } else {
                        for (size_t i = 0; i < npc_slots; ++i) {
                            npc_out[i] = renderer.npc_skin_buffer(i, 0);
                            alternate[i] = renderer.npc_skin_buffer(i, 1);
                        }
                    }
                    if (auto* street = sp01->characters().people()) {
                        street->begin_skin(renderer.crowd_vertices(slot));
                        renderer.set_crowd(slot, street->groups());
                    }
                    if (auto* marks = sp01->characters().marks()) marks->write(slot, renderer.mark_vertices(slot)), renderer.set_marks(slot, *marks);
                    skinned = sp01->characters().skin_multi(
                        renderer.character_vertices(), renderer.character_part_vertices(0),
                        npc_out, npc_slots, copy ? &copy_rows[slot] : &sp01_skin_rows,
                        copy ? nullptr : alternate, beside ? &list : nullptr);
                    if (!copy) {
                        for (size_t i = 0; i < npc_slots; ++i)
                            if (auto* out = sp01_skin_rows.rows[i].output) renderer.select_npc_buffer(i, out);
                    }
                } else {
                    skinned = cast.skin(renderer.character_vertices(), renderer.character_part_vertices(0),
                                        renderer.npc_vertices(0), renderer.npc_vertices(1), renderer.npc_vertices(2),
                                        renderer.npc_vertices(3));
                }
                if (!skinned) throw std::runtime_error("ME live skin failed");
                const auto skinned_at = now_us();
                skin_us += skinned_at - skin_start;
                if (!beside) renderer.prepare_lod(camera);
                bool show_effects = false;
                if (effects) {
                    const auto effects_start = now_us();
                    auto view = renderer.particle_view(camera);
                    view.seconds = effects_at;
                    effects->look_from(view);
                    effects->advance(effect_commands);
                    effects->build(view, effect_frame);
                    const bool blink = particles_blink && frames % 32 == 0;
                    show_effects = !blink && !effect_frame.vertices.empty();
                    if (cost) {
                        cost->particles = uint32_t(now_us() - effects_start);
                        cost->sprites = uint16_t(effect_frame.vertices.size() / 4);
                        cost->covered = uint16_t(std::min(effect_frame.pixels * 100 / (double(view.width) * view.height), 65535.));
                        if (blink) cost->flags |= FrameProbe::NoParticles;
                    }
                }
                uint64_t prepared_at = 0;
                renderer.retire_after_lod(cost ? &prepared_at : nullptr);
                previous_wait_ms += renderer.finish_wait_ms() + renderer.display_wait_ms();
                if (last_cost) gpu_cost(renderer, *last_cost);
                const auto hud_start = now_us();
                if (!hud_stream.flush()) throw std::runtime_error("ME HUD update failed");
                if (!menu_draw.flush(renderer)) throw std::runtime_error("menu: " + menu_draw.error());
                const auto draw_start = now_us();
                renderer.time_hud(draw_start - hud_start);
                renderer.set_device_frame(device_frame);
                renderer.set_surface_time(effects_at);
                // What the next snapshot may change is read before the display queue, which can wait for the screen.
                renderer.on_drawn([&, cost, sp01] {
                    if (cost) {
                        cost->skinned_vertices = sp01
                            ? uint32_t(sp01->characters().upper.vertices.size() +
                                       sp01->characters().parts[0].vertices.size() +
                                       sp01->characters().last_npc_skin_vertices())
                            : uint32_t(cast.skinned_vertices());
                        if (sp01)
                            cost->flags |= uint16_t(std::min<size_t>(255, sp01->characters().last_npc_bodies())
                                                    << FrameProbe::kBodyShift);
                        if (renderer.new_colours()) cost->flags |= FrameProbe::NewColours;
                        if (renderer.new_light_table()) cost->flags |= FrameProbe::NewLightTable;
                        if (renderer.finish_wait_ms() >= 1.) cost->flags |= FrameProbe::GpuWait;
                        cost->draws = uint16_t(rs.scene_draws);
                        cost->triangles = uint32_t(rs.scene_triangles);
                    }
                    render_owner.release();
                });
                renderer.set_measured_frame(cost ? cost->frame : 0);
                renderer.draw_frame(camera, nullptr, show_effects ? &effect_frame : nullptr);
                const auto submitted_at = now_us();
                draw_us += submitted_at - draw_start;
                if (cost) {
                    // With the list beside it, skin holds both and prepare is near zero.
                    cost->skin = uint32_t(skinned_at - skin_start);
                    cost->prepare = uint32_t(prepared_at - skinned_at);
                    cost->wait = uint32_t(draw_start - prepared_at);
                    cost->draw = uint32_t(submitted_at - draw_start);
                }
                const auto dp = renderer.last_draw_phases();
                draw_sel_us += dp.select;
                draw_lod_us += dp.lod;
                draw_sort_us += dp.sort;
                draw_submit_us += dp.submit;
                draw_end_us += dp.end;
            });
        } else
#endif
        {
            char overlay[192];
            std::snprintf(overlay, sizeof overlay,
                          "FPS %.1f %.1fMS\nX %.0f Y %.0f Z %.0f\nDRAWS %d TRIS %d", fps,
                          interval_ms, camera.x, camera.y, camera.z, rs.scene_draws, rs.scene_triangles);
            const auto draw_start = now_us();
            renderer.wait_previous_frame();
            observe();
            renderer.select_me_post(camera);
            renderer.draw_frame(camera, overlay);
            drawn_ms = double(now_us() - draw_start) / 1000.0;
            frame_ms.push_back(drawn_ms);
        }
        if(scripted && frames%options.view_frames>=options.warmup_frames) {
            view_ms.push_back(drawn_ms);
            if(frames%options.view_frames>options.warmup_frames) intervals.push_back(double(tick-last_tick)/1000.0);
        }
        last_tick=tick;
        ++frames;
        if(scripted && frames%options.view_frames==0) {
            summary("frame_ms",view_ms);summary("interval_ms",intervals);
            log_line(log,"scene view %u counts draws %d batches %d triangles %d frame_end %d",
                unsigned(view),rs.scene_draws,rs.scene_draws,rs.scene_triangles,frames);
            if(view+1==options.views.size()) done=true;
        }

#ifdef ME_VITA
        if (!live_me)
#endif
        if ((frames % 60) == 0) {
            log_line(log, "scene frame %d %.2f ms (interval %.2f ms, %.1f fps) pos "
                          "(%.0f %.0f %.0f)",
                     frames, drawn_ms, interval_ms, fps, camera.x, camera.y, camera.z);
        }
        if (!scripted && options.autoexit && frames >= options.max_frames) done = true;
    }

#ifdef ME_VITA
    if (live_me) {
        render_owner.wait();
        renderer.wait_previous_frame();
        log_materials(options.me_sp01 ? options.me_sp01->active_zone_index() : 0);
        if (options.loading_frame && ((options.me_sp01_zone_swap && *options.me_sp01_zone_swap) ||
            (options.me_exit_action && *options.me_exit_action == MeHudAction::Restart)))
            renderer.show_loading(*options.loading_frame, me_loading_banner(hud->state().language));
        banner_end = now_us();
        if (auto* cost = frames ? probe.at(probe_first + uint64_t(frames) - 1) : nullptr) gpu_cost(renderer, *cost);
        if (frames) record_interval(double(banner_end - last) / 1000.);
        log_line(log, "%s input fixed=%d clipped_ms=%.2f stationary=%u longest_s=%.3f pawn=%.2f,%.2f,%.2f",
                 live_tag, fixed_frames, clipped_ms, stationary, stalls.longest,
                 last_position.x, last_position.y, last_position.z);
        if (moving_us)
            log_line(log, "%s motion frames=%llu wall_us=%llu fps=%.2f", live_tag,
                     (unsigned long long)moving_frames, (unsigned long long)moving_us,
                     double(moving_frames) * 1.e6 / double(moving_us));
    }
#endif
    const double seconds = double(now_us() - start) / 1.0e6;
#ifdef ME_VITA
    if (streamed && log) {
        const auto& levels = options.me_sp01->story().streaming->state().levels();
        for (const auto& d : demands) if (d.level < levels.size()) {
            const auto& t = d.timing;
            log_line(log, "stream_demand frame=%u level=%s request_us=%llu ready_us=%llu need_us=%llu margin_ms=%.3f",
                     d.frame, levels[d.level].package.c_str(), (unsigned long long)t.request,
                     (unsigned long long)t.visible, (unsigned long long)t.needed, t.margin()/1000.);
        }
        for (size_t i = 0; i < first_rooms.size(); i += 10) {
            std::string row;
            for (size_t k = i; k < std::min(i + 10, first_rooms.size()); ++k) row += " " + std::to_string(first_rooms[k]);
            log_line(log, "stream_room from=%u us=%s", unsigned(i + 1), row.c_str() + 1);
        }
        for (const auto& w : stream_work)
            log_line(log, "stream_tick frame=%u world=%u tick_us=%u streaming_us=%u target_us=%u units=%u",
                     w.frame, w.world, w.tick, w.stream, w.target, w.units);
        for (const auto& line : options.me_sp01->story().streaming->activation_report())
            if (!line.compare(0, 7, "stream ") || !line.compare(0, 7, "unload ")) log(line.c_str());
    }
#endif
    std::sort(frame_ms.begin(), frame_ms.end());
    if (!frame_ms.empty()) {
        const double median = frame_ms[frame_ms.size() / 2];
        size_t p99i = size_t(std::ceil(0.99 * double(frame_ms.size())));
        if (p99i == 0) p99i = 1;
        if (p99i > frame_ms.size()) p99i = frame_ms.size();
        log_line(log, "scene frames %d in %.2f s, frame ms min %.2f median %.2f p99 %.2f "
                      "max %.2f, %.1f fps; pad errors %d",
                 frames, seconds, frame_ms.front(), median, frame_ms[p99i - 1],
                 frame_ms.back(), seconds > 0.0 ? double(frames) / seconds : 0.0, pad_errors);
        if (stats) {
            stats->frames = frames;
            stats->seconds = seconds;
            stats->min_ms = frame_ms.front();
            stats->median_ms = median;
            stats->p99_ms = frame_ms[p99i - 1];
            stats->max_ms = frame_ms.back();
            stats->fps = seconds > 0.0 ? double(frames) / seconds : 0.0;
        }
    }
#ifdef ME_VITA
    if (!live_me)
#endif
        renderer.wait_previous_frame();
    observe();
    if (options.gpu_deferred) {
        for (const auto& gpu : observations)
            log_line(log,"scene gpu frame %u submit_to_vertex_done %.3f submit_to_fragment_done %.3f ms CPU-observed notification latency",gpu.serial,gpu.vertex,gpu.fragment);
        for (size_t v = 0; v < options.views.size(); ++v) {
            std::vector<double> vertex, fragment;
            for (const auto& gpu : observations) {
                const unsigned f = gpu.serial - 1;
                if (f/options.view_frames == v && f%options.view_frames >= unsigned(options.warmup_frames)) {
                    vertex.push_back(gpu.vertex); fragment.push_back(gpu.fragment);
                }
            }
            view = v; summary("vertex_latency_ms",vertex); summary("fragment_latency_ms",fragment);
        }
    }
#ifdef ME_VITA
    // Both lanes have joined. Keep the report out of the measured
    // duration, including when a replay was interrupted by the user.
    save_probe(probe.count());
    if (live_me && frames) {
        const double scale = frames * 1000.;
        log_line(log, "%s skin %.3f ms sel %.2f prev %.3f ms draw %.3f ms (up %.2f sort %.2f sub %.2f end %.2f) join %.3f ms draws=%d tris=%d",
                 live_tag, skin_us / scale, draw_sel_us / scale, previous_wait_ms / frames, draw_us / scale,
                 draw_lod_us / scale, draw_sort_us / scale, draw_submit_us / scale, draw_end_us / scale,
                 join_us / scale, rs.scene_draws, rs.scene_triangles);
        if (options.early_snapshot)
            log_line(log, "%s early_snapshot frames=%llu of %d waited_after_ms=%.3f", live_tag, (unsigned long long)early_frames,
                     frames, early_us / 1000. / std::max<uint64_t>(early_frames, 1));
        if (options.pad_late)
            log_line(log, "%s pad_late frames=%llu of %d waited_before_ms=%.3f", live_tag, (unsigned long long)pad_frames,
                     frames, pad_us / 1000. / std::max<uint64_t>(pad_frames, 1));
        auto ms = [&](perf::RootPhase phase) { return phases.ns[phase] / (scale * 1000.); };
        log_line(log, "%s live cost %d mean ms tick %.3f world %.3f anim %.3f script %.3f "
                      "collision %.3f kismet %.3f sync %.3f%s",
                 live_tag, frames, tick_us / scale, ms(perf::RootWorld), ms(perf::RootAnimTree),
                 ms(perf::RootScript), ms(perf::RootCollision), ms(perf::RootKismet), sync_us / scale,
                 perf::phase_timers ? "" : " (phase timers off)");
        pmu().report([&](const char* format, auto... values) { log_line(log, format, values...); });
        const auto audio = options.me_audio->stats();
        const auto* mix = audio_instance();
        log_line(log, "%s audio voices=%d nonzero_grains=%llu underruns=%llu errors=%d "
                      "queued=%llu shortage=%llu reprime=%llu steals=%d assets_failed=%d extra=%s "
                      "lowest=%d low_mixes=%llu low_error=%d",
                 live_tag, audio.active_voices, (unsigned long long)audio.output.nonzero_grains,
                 (unsigned long long)audio.output.underruns, audio.output.output_errors,
                 (unsigned long long)audio.output.frames_queued,
                 (unsigned long long)audio.output.shortage_grains,
                 (unsigned long long)audio.output.reprime_grains,
                 mix ? mix->mixer().stats().voice_steals : 0, mix ? mix->stats().errors : 0,
                 std::to_string(audio.extra_frames).c_str(), options.me_audio->take_lowest_queue(),
                 (unsigned long long)audio.low_mixes, audio.mix_low_error);
        report_threads([&](const char* line) { log_line(log, "%s", line); });
    }
    for (size_t i = 0; options.me_replay && i < size_t(frames); ++i) {
        const auto* record = probe.at(probe_first + i);
        if (!record) continue;
        const auto& c = *record;
        log_line(log, "ME costs_us %u %llu %u %u %u %u %u %u %u %u %u %u %u %u %u",
                 unsigned(i + 1), (unsigned long long)c.start, c.tick, c.join, c.snapshot,
                 c.skin, c.prepare, c.wait, c.draw, c.world, c.anim, c.script, c.collision,
                 c.kismet, c.audio);
    }
    if (swap_trigger && log) {
        for (const auto& line : options.me_sp01->story().streaming->activation_report())
            log(line.c_str());
    }
    const auto reports_end = now_us();
    renderer.me_hud = nullptr;
    hud_stream.shutdown();
    menu_draw.close(renderer);
    const auto hud_end = now_us();
    if (options.me_textures && !options.me_next_textures.empty()) {
        const auto filled = options.me_textures->stop();
        log_line(log, "render: next zone prefetch read %u B join_ms=%.3f",
                 unsigned(filled), (now_us() - hud_end) / 1000.);
        if (options.me_sp01_zone_swap && *options.me_sp01_zone_swap)
            renderer.retain_shared_textures();
    }
    const auto shutdown_start = now_us();
#endif
    renderer.shutdown();
#ifdef ME_VITA
    if (swap_trigger)
        log_line(log, "swap_drain_banner_ms=%.3f reports_ms=%.3f hud_stop_ms=%.3f "
                      "texture_stop_retain_ms=%.3f renderer_stop_ms=%.3f",
                 (banner_end - swap_trigger) / 1000., (reports_end - banner_end) / 1000.,
                 (hud_end - reports_end) / 1000., (shutdown_start - hud_end) / 1000.,
                 (now_us() - shutdown_start) / 1000.);
#endif
    return 0;
}

}  // namespace vita
}  // namespace amr
