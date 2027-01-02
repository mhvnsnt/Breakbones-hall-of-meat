// GXM renderer for the converted level: one depth-tested, alpha-tested,
// unlit textured pass over the .vsc draw list, plus a debug text overlay.
//
// Display and scene colour use CDRAM. Added light and the depth it samples
// prefer CDRAM with a mapped main-memory fallback.
//
// Shaders: shaders/tex_v.cg and shaders/tex_f.cg, compiled offline to GXP (see
// shaders/README.md) and loaded from app0:shaders or ux0:data/amr/shaders.
#pragma once
#include "core/me_fade.h"
#include "core/me_mirror.h"
#include "vita/post_lut.h"
#include "vita/post_slots.h"
#include "vita/body_shadow.h"
#include "vita/contact_shadow.h"
#ifdef ME_VITA
#include "vita/light_storage.h"
#include "vita/fall_picture.h"
#include "vita/flare_picture.h"
#include "vita/mirror_file.h"
#include "vita/render_surfaces.h"
#include "vita/hit_picture.h"
#endif

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include "core/particle_half.h"
#include "core/particle_visual.h"
#include <utility>
#include <vector>

#include <psp2/gxm.h>
#include <psp2/kernel/sysmem.h>

#include "core/texture.h"
#include "core/ui_staging.h"
#include "vita/alice_file.h"
#include "vita/me_aircraft.h"
#include "vita/me_crowd_draw.h"
#include "vita/me_mark_draw.h"
#ifdef ME_VITA
#include "vita/lamp_light.h"
#include "vita/me_scene_material.h"
#ifdef ME_VITA
#include "vita/me_screen_films.h"
#include "vita/me_loading_film.h"
#endif
#include "vita/level_resident.h"
#include "vita/particle_smoke.h"
#include "vita/particle_residency.h"
#endif
#include "automation/device_record.h"
#include "vita/camera.h"
#include "vita/gpu_scenes_gxm.h"
#include "vita/gpu_timing.h"
#include "vita/gpu_pipeline.h"
#include "vita/present_timing.h"
#include "vita/presentation_options.h"
#include "vita/npc_light.h"
#include "vita/scene_file.h"
#include "vita/scene_draw_order.h"
#include "vita/scene_materials.h"
#include "vita/scene_lod_stream.h"
#include "vita/scene_qualification.h"

namespace amr {
namespace vita {

using LogFn = void (*)(const char*);
inline bool gpu_pipeline = false;  // gpu_pipeline.flag, streamed play only

// Beams of light (core/me_beam.h), to weigh them on the console. beam_slow.flag: the first programs, and both sides
// of every beam. beam_backs.flag: only the second, so also backs that are known to be dark (vita/beam_sides.h).
inline bool beam_slow = false, beam_backs = false;
inline bool beam_planes_off = false;  // ME omits masked planes by default. beam_planes.flag restores them.
// particle_gpu.flag: one frame of 32 is drawn without its particles. GXM times a whole picture and not a part of it, so the
// difference from the frames beside it is what they cost. The picture blinks: only for a trial.
inline bool particles_blink = false;
inline bool particle_half_smoke = true;  // broad smoke goes through a small picture (core/particle_half.h)

// ME computes light-mapped pixels in half by default (create_half_scene). scene_half_off.flag restores full precision.
inline bool scene_half = false;
// The films of televisions and computers. Off: each shows the picture of its material (screens_off.flag).
inline bool screen_films = true;

// The displayed loading buffer outlives GXM during a level change. The
// next renderer adopts it as its front buffer without a second allocation.
class LoadingFrame {
    friend class Renderer;
    SceUID uid_ = -1;
    void* base_ = nullptr;
    size_t size_ = 0;
#ifdef ME_VITA
    std::unique_ptr<MeLoadingFilm> playing_;  // draws into this picture, also after a renderer has adopted it
#endif
public:
    uint64_t start_us = 0;
#ifdef ME_VITA
    std::function<std::string()> film;  // the file of the film for the load that begins, empty: the page stays
    std::function<ScreenInk()> words;   // of the game's script, over the film and over the page. Empty: our own word on the page
#endif
    LoadingFrame() = default;
    LoadingFrame(const LoadingFrame&) = delete;
    LoadingFrame& operator=(const LoadingFrame&) = delete;
    ~LoadingFrame() { reset(); }
    bool ready() const { return uid_ >= 0; }
    // The picture stays, its film ends: the program is over.
    void still() {
#ifdef ME_VITA
        playing_.reset();
#endif
    }
    // A failed load leaves the frame without a renderer to adopt it.
    void reset() {
#ifdef ME_VITA
        playing_.reset();
#endif
        if (uid_ >= 0) sceKernelFreeMemBlock(uid_);
        uid_ = -1;
    }
};

struct RenderStats {
    uint64_t textures_us = 0;
    int scene_draws = 0, scene_triangles = 0, lamp_draws = 0;
    int draws = 0;
    int triangles = 0;
    int textures = 0;
    size_t texture_bytes = 0;
    size_t vertex_bytes = 0;
    size_t index_bytes = 0;
    size_t cdram_bytes = 0;
    size_t user_bytes = 0;
    int shader_bytes = 0;
};

class Renderer {
public:
    Renderer() = default;
    ~Renderer() { shutdown(); }
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    bool init(int width, int height, LogFn log, LoadingFrame* frame = nullptr, bool streamed = false);
    void show_loading(LoadingFrame& frame, const char* word);  // of me_loading_banner
    // render.cfg `render_scale`: below 1.0 the 3D scene is drawn into a smaller
    // colour+depth target and upscaled once to the display; the overlay text
    // stays at the display resolution. Must be called before init(); 1.0 keeps
    // the direct path (no target, no upscale), which is the default.
    void set_bisect(bool char_light, bool grade, bool npc_draw, bool alice_draw) {
        char_light_ = char_light; grade_ = grade; npc_draw_ = npc_draw; alice_draw_ = alice_draw;
    }
    // Call before init. Two buffers are retained only for the controlled A/B.
    void set_presentation(bool vsync, int buffers, unsigned vsync_interval = 1) {
        vsync_ = vsync;
        display_buffers_ = buffers == 2 ? 2 : 3;
        set_present_interval(vsync_interval);
    }
    // A queued DisplayData holds its own interval. Only update the setting
    // between render jobs, while the submitter is idle.
    void set_present_interval(unsigned vsync_interval) {
        vsync_interval_ = vsync_interval > 1 ? vsync_interval : 1u;
    }
    static constexpr size_t kCadenceFrames = 8192;
    void set_present_options(const PresentationOptions& options, size_t frames = kCadenceFrames) {
        present_options_ = options;
        cadence_frames_ = frames;
    }
    unsigned submitted_frames() const { return frame_index_; }
#ifdef ME_VITA
    // Optional, borrowed display-pass stream. No ownership of HUD resources.
    const class MeHudGxm* me_hud = nullptr;
    struct MeHudGxmResources me_hud_resources() const;
    // The interface of the player's packages, over the HUD (me_ui_gxm.h). Its programs are made when it asks for them.
    const class MeUiGxm* me_ui = nullptr;
    const class MeFilmGxm* me_film = nullptr;  // a film, under the two (me_film_gxm.h)
    struct MeUiResources {
        SceGxmContext* context;
        const SceGxmVertexProgram* vertex;
        const SceGxmFragmentProgram *pictures, *column;  // column: null without shaders/ui_column_f.gxp
        const SceGxmProgramParameter *wvp, *emission, *tint, *cutoff, *column_values[4];
        const SceGxmTexture* white;
        const uint16_t* indices;
        unsigned unit, column_units[3];
        bool retired;
    };
    MeUiResources me_ui_resources() const;
    bool create_me_ui_programs();
    bool draw_me_ui_veil() const;  // false without shaders/ui_veil_f.gxp
    // Presents a standalone 960x544 Mirror's Edge HUD/title frame without an
    // uploaded 3D scene. Caller retires GPU work and flushes me_hud first.
    void present_me_hud_frame();
    void set_zone_loading(const char* word) { zone_loading_ = word; }  // null: no picture
#endif
    const GpuTiming& gpu_timing() const { return gpu_timing_; }
    // gpu_measure.flag, before init: every scene of a frame is timed, nobody waits for the screen, and GpuTiming stays off.
    void measure_scenes(GpuFrames* frames, bool empty) { gpu_frames_ = frames; empty_.wanted = frames && empty; }
    void set_measured_frame(uint32_t frame) { measured_frame_ = frame; }
    void collect_scenes() { gpu_scenes_.collect(); }
    double display_wait_ms() const { return display_wait_ms_; }
    double finish_wait_ms() const { return finish_wait_ms_; }
    struct DrawPhaseUs { uint64_t select = 0, lod = 0, sort = 0, submit = 0, end = 0; };
    DrawPhaseUs last_draw_phases() const { return last_draw_phases_; }
    // Pure-CPU LOD BVH selection. Safe to call before wait_previous_frame()
    // so it overlaps with the previous frame's GPU work; upload() still runs
    // inside draw_frame() after the GPU index buffer retires.
    void prepare_lod(const Camera& camera);
    void retire_after_lod(uint64_t* wait_start);
    bool new_colours() const { return new_colours_; }
    bool new_light_table() const { return new_light_table_; }
    void set_qualification(bool on, bool cull, int percent, bool global_batch = false) {
        global_batch_ = global_batch;
        qualification_ = on;
        spatial_cull_ = cull;
        draw_percent_ = percent;
        if (on && !lod_options_.enabled) prepare_scene_order(scene_draws_);
    }
    void set_scene_audit(const std::string& mode, bool cull, bool flip = false) { scene_audit_ = mode; scene_cull_ = cull; scene_cull_flip_ = flip; }
    bool configure_lod(const SceneLodOptions& options,const std::string& path,const SceneData& scene,
                       bool full_verify = true) {
        lod_options_=options;
        return !options.enabled || load_scene_lods(path+".vsl",path,scene,&lods_,&error_,full_verify);
    }
    const SceneLods& lods() const { return lods_; }
    void adopt_live_lod(const SceneLodOptions& options, SceneLods&& lods) {
        lod_options_ = options;
        lods_ = std::move(lods);
    }
    void set_hsr_opaque(bool enabled) { hsr_opaque_ = enabled; }
    void set_runner_vision(bool enabled) { runner_vision_ = enabled; }
    void set_runner_strength(size_t material, float strength) {
        tables_.set_runner_strength(material, strength);
    }
    // Draws with `material` show the material `look` instead.
    void crossfade(size_t first, size_t second, float weight) { tables_.crossfade(first,second,weight); }
    void set_material_look(size_t material, size_t look) {
        tables_.show(material, look);
    }
#ifdef ME_VITA
    void set_film_states(const MeMaterialParams& params, bool runs) { films_.state(params, runs); }
#endif
    void set_material_opacity(size_t material, float scale) { tables_.set_opacity(material, scale); }
    void set_material_colour(size_t material, const float* rgb) { tables_.set_colour(material, rgb); }
    // The draws of a material that its surface does not wear now are off.
    void turn_material(size_t material, bool on) { tables_.turn(material, on); }
    // The lamps of a scene that give light in this picture. `surface`: the lighting channels of a wall. Only with scene_lamps.
    void set_scene_lamps(const std::vector<me::PlacedLight>& lamps, uint32_t surface) {
        scene_lamps_ = lamps;
        lamp_surface_ = surface;
    }
    void set_me_post(const MePost& post) {
        me_post_enabled_ = true;
        grade_mode_ = "post";
        post_impl_ = "lut";
#ifdef ME_VITA
        post_lut_.room = bloom ? kGlareRoom : 0.f;
#endif
        post_lut_.build_me(post, display_gamma_, exposure_, vertex_exposure_);
    }
    // Simulation thread only, after the previous frame job has joined.
    void select_me_post(const Camera& camera) {
        if (me_post_enabled_) post_lut_.camera.select_camera(camera.x, camera.y, camera.z);
    }
#ifdef ME_VITA
    // The same. Zero costs nothing: the colour pass then keeps its own program.
    void set_screen_fade(const MeScreenFade& fade) { screen_fade_ = fade; }
    void set_camera_fade(const MeCameraFade& fade) { post_lut_.fade = fade; }  // in the colour table: no pass of its own
    // MeSpeedBlur::amount, by the same rule.
    void set_speed_blur(float amount) { speed_.amount = amount; }
    // True when the console draws them (render_hit.cpp).
    bool set_hit_picture(const MeHitPicture& hit);
    // Returns true if the scope will cover the HUD's aiming mark.
    bool set_over_picture(const MeOverPicture& over);
    // One small picture of the scene, from anywhere (second_view.h), with the next frame. False while one waits, and without
    // small_pictures. With the previous frame joined, both.
    bool ask_small_picture(const SecondView& view, uint64_t id);
    SmallPicture small_picture() const;  // the last one, once the GPU has finished it
    void set_flares(const std::vector<MeFlare>& flares);  // the flares of the lens of this frame, nothing without their key
#endif
    void set_lightmap_format(const std::string& format) { lightmap_format_ = format; }
    void set_post_impl(const std::string& impl, const std::string& scene_path) {
        if (impl=="math" || impl=="lut") post_impl_=impl;
        post_volume_ = post_volume_for_scene(scene_path);
    }
    void set_grade_mode(const std::string& mode) { grade_mode_ = mode; }
    void set_display_gamma(float gamma) { if (gamma >= 1.f && gamma <= 4.f) display_gamma_ = gamma; }
    // Brightness and contrast of the options, 0 while no script has set them. With the previous frame joined.
    void set_display(float gamma, float contrast) {
        if (gamma > 0.f) set_display_gamma(gamma);
        if (contrast > 0.f) post_lut_.contrast = contrast;
    }
    // run.cfg `scene_mips`: upload every stored scene level and filter across
    // mips (the default), or keep the base levels and disable the mip filter.
    void set_scene_mips(bool on) { scene_mips_ = on; }
#ifdef ME_VITA
    void set_texture_stream(class SceneTextureStream* stream) { texture_stream_ = stream; }
    void retain_shared_textures() { retain_shared_ = true; }
#endif
    void set_render_scale(float scale) { render_scale_ = scale; }
    float render_scale() const { return render_scale_; }
    void synchronize_scene(World& world, const StreamingState* streaming);
    std::vector<SceneBindingState> capture_scene(World& world, const StreamingState* streaming) const {
        return sync_scene_bindings(tables_.bindings(), world, streaming);
    }
    void apply_scene_snapshot(const std::vector<SceneBindingState>& states) { tables_.set_movers(states); }
    // Owner thread only. A slot is writable only after its last submission
    // finished. Skin may overlap the other slot's GPU work; Finish is still
    // required before draw_frame rewrites the single UI/scene streams.
    bool prepare_skin_slot(unsigned slot);
    AliceDrawVertex* npc_skin_buffer(size_t row, unsigned bank) const;
    void select_npc_buffer(size_t row, AliceDrawVertex* vertices);
    // Uploads the scene and reads "<texture_dir>/irradiance.probes" (written by
    // `amr_meshes --bake-irradiance`). Without that file the characters draw
    // unlit, exactly as before the character light existed.
#ifdef ME_VITA
    void enable_pipeline();
    bool pipelined() const { return bool(pipe_); }
    void time_hud(uint64_t us);
    bool begin_levels(const SceneLodOptions& options, const std::string& texture_dir, LogFn log);
    void begin_exchange(uint64_t tick) { zone_timings_.begin(frame_index_ + 1, tick); }
    void mark_publication(int from, int to);
    bool open_levels(const std::string& path, size_t video_limit, bool phy_lights);
    bool bind_levels(SceneData&& scene, const std::vector<unsigned>& ids);
    struct BindTimes { uint64_t shaders_us = 0, images_us = 0, tables_us = 0; };
    const BindTimes& bind_times() const { return bind_times_; }  // of the last bind_levels
    // Render thread, before draw_frame: what this frame leaves in the record when it is on the screen.
    void set_device_frame(const DeviceRecord::Shown& shown) { device_frame_ = shown; }
    // Runs once, on the render thread, when the next draw_frame has given all its work to the GPU and only the
    // display queue is left, which may wait for the screen. After it draw_frame changes nothing but its own times.
    void on_drawn(std::function<void()> next) { drawn_ = std::move(next); }
    // What the frames since the last call lacked. Call it with no frame in flight.
    SceneMaterialAudit take_material_audit() { return std::exchange(material_audit_, {}); }
    levels::Resident* resident() { return levels_.get(); }
#endif
    bool upload_scene(SceneData scene, const std::string& texture_dir, LogFn log);
    // Render owner only. Retires the previous GPU use before releasing Alice
    // and invalidating the skin ring; NPC mesh/texture uploads survive.
    void reset_character();
    // Uploads Alice's index buffer, material sections and the three .vtex
    // textures, and allocates the dynamic vertex buffer the game loop skins
    // into every frame. `texture_dir` holds "<name>.vtex" files.
    bool upload_character(const AliceMesh& mesh, const std::string& texture_dir, LogFn log);
    // Outfit meshes (skirt, bow, ribbon): their own index buffers, sections,
    // materials and textures. They share the game loop's CPU skinning path.
    bool upload_character_parts(const std::vector<AliceMesh>& meshes,
                                const std::string& texture_dir, LogFn log);
    // The GXM-visible 4,757 x 24 B vertex buffer to write the skinned vertices
    // into (AliceDrawVertex layout). Null before upload_character.
    AliceDrawVertex* character_vertices();
    size_t character_vertex_capacity() const { return character_vertex_count_; }
    AliceDrawVertex* character_part_vertices(size_t part);
    size_t character_part_capacity(size_t part) const;
    size_t character_part_count() const { return character_parts_.size(); }
    // The level's skeletal actors (`amr_npc --convert`, docs/NPC.md): their own
    // index buffers, sections, materials and textures, plus one dynamic vertex
    // buffer per manifest row (`instance_mesh[i]` names the mesh of row i). The
    // game loop skins into npc_vertices(i) every frame;
    // they are drawn after Alice and independently of her visibility.
    bool upload_npc_meshes(const std::vector<AliceMesh>& meshes,
                           const std::vector<int>& instance_mesh,
                           const std::string& texture_dir, LogFn log,
                           const std::vector<size_t>& dynamic_capacity = {});
    // `keep_light` when only the level of detail changes: the character has not moved.
    void set_npc_dynamic_mesh(size_t instance, int mesh, bool keep_light = false);
    void set_aircraft_surface(const MeAircraftSurface& surface) { aircraft_ = surface; }
    AliceDrawVertex* npc_vertices(size_t instance);
    size_t npc_vertex_capacity(size_t instance) const;
    size_t npc_instance_count() const { return npc_instance_vertices_.size(); }
    // Per-row draw gate, one byte per manifest row: the game loop skins a row
    // and sets 1, culls it and sets 0. Rows are never drawn stale.
    void set_npc_visible(const std::vector<uint8_t>& visible);
    // Moves the world space vertices of a row at draw time. Null draws them where they are.
    void set_npc_carry(size_t instance, const Mat4* carry);
    // How strong Runner Vision is on a row, 0 to 1: the light of a weapon and the colour of a body.
    void set_npc_red(size_t instance, float amount);
    // Null: the constant light of before.
    void set_npc_shade(size_t instance, const CharacterShade* shade);
    // The shadow that a row throws on the floor. Rows with the same `body` make one shadow. Null: none.
    void set_npc_shadow(size_t instance, const BodyShadow* shadow, size_t body = 0);
    // Her arms and her legs. Null: the constant light.
    void set_player_shade(const CharacterShade* arms, const CharacterShade* legs);
    // Read the light of a row again at its next draw.
    void relight_npc(size_t instance) { if (instance < npc_lights_ready_.size()) npc_lights_ready_[instance] = 0; }
    // The people in the street, crowd_render.cpp. Nothing is taken before upload_crowd().
    // When it fails they are not drawn, and the game goes on.
    bool upload_crowd(const MeCrowdDraw& street, const std::string& texture_dir, LogFn log);
    AliceDrawVertex* crowd_vertices(unsigned bank) const { return crowd_vertices_[bank & 1]; }
    void set_crowd(unsigned bank, const std::vector<MeCrowdDraw::Group>& groups);
    // The marks of shots, mark_render.cpp: MeMarkDraw writes the vertices. Streamed scenes reserve the banks in ui_mem_.
    bool upload_marks(const std::string& texture_dir, const MeMarkDraw& marks, LogFn log);
    SceneVertex* mark_vertices(unsigned bank) const { return mark_vertices_[bank & 1]; }
    // After write(), on the thread that draws.
    void set_marks(unsigned bank, const MeMarkDraw& marks);
    void set_character_visible(bool visible) { character_visible_ = visible; }
    // The baked-irradiance probe grid the character lights sample, or null when
    // the deploy has no irradiance.probes file.
    const LightProbeGrid* light_probes() const { return probes_.empty() ? nullptr : &probes_; }
    // Retires the previous GPU use of the single dynamic streams; queue mode
    // also drains display callbacks. draw_frame skips its own wait this frame.
    void wait_previous_frame();
    // Also prewarms the W1 core Vorpal trail and combat contact textures into
    // the 2 MiB particle cache (bounded, see particle_render.cpp), so the first
    // swing never reads the card. "<texture_dir>/prewarm.txt" (one relative
    // .vtex path per line) replaces the built-in list when present.
    bool init_particles(const std::string& texture_dir, LogFn log);
#ifdef ME_VITA
    // Mirror's Edge: sprites with a cooked look (core/particle_look.h). False leaves the game without particles.
    // After the initial load, only publish with the render owner idle.
    void publish_particle_textures(const std::vector<std::string>& files, LogFn log);
    bool init_particle_looks(const std::string& texture_dir, const std::vector<std::string>& soon, LogFn log);
#endif
    particles::VisualView particle_view(const Camera& camera) const;
    bool load_ui(const std::string& path);
    // Native UI readiness, render owner only (the AUI1 index is published by the
    // UI I/O worker; polling never blocks). After load_ui():
    //   ui_ready():  the SHA-256 verified layout is published, its pinned
    //                HUD/font pages are in memory AND have been uploaded into
    //                the CDRAM atlas and bound as GXM textures; the HUD can
    //                draw. The upload happens inside draw_frame() or
    //                present_loading_banner(), so poll with one of them.
    //   ui_failed(): load_ui() threw, the image/index/pinned stage failed, or
    //                the CDRAM atlas allocation / a pinned HUD page upload or
    //                texture bind failed. Permanent until the next load_ui();
    //                use for `require_ui 1`.
    //   ui_error():  the fatal reason when ui_failed(), else the latest movie
    //                staging error, else "". Never null; valid until the next
    //                load_ui() or frame (copy it before leaving the render owner).
    // Neither is true before load_ui() or while the worker is still indexing.
    bool ui_ready() const;
    bool ui_failed() const;
    const char* ui_error() const;
    // Arms the UI prewarm: as soon as the layout publishes, the pinned HUD pages
    // and the weaponFound (Vorpal Blade chalkboard) pages for `language` are
    // uploaded into the 3 MiB CDRAM atlas and kept resident while the active
    // movie leaves room, so neither the first HUD frame nor the chalkboard waits
    // on a card read or a bulk upload. Non-blocking: progress happens inside
    // draw_frame() and present_loading_banner(); re-arms itself after a large
    // menu forces the sticky pages out. Safe to call before ui_ready(). Calling
    // it with a different language re-arms it for that language (the previous
    // language's chalkboard pages stop being sticky). Best-effort: a failure
    // only sets ui_prewarm_failed(); it never sets ui_failed().
    void prewarm_ui_pages(const std::string& language = "INT");
    // True once the prewarm finished for the language last given to
    // prewarm_ui_pages() (and no menu has evicted the sticky pages since).
    bool ui_prewarmed() const {
        return ui_prewarm_ == UiPrewarm::Done && ui_prewarm_done_lang_ == ui_prewarm_language_;
    }
    // The prewarm gave up (staging error, atlas allocation or placement) for
    // the current load_ui()/language; prewarm_ui_pages() or load_ui() retries.
    bool ui_prewarm_failed() const { return ui_prewarm_ == UiPrewarm::Failed; }
    // One complete frame on the native 960x544 display target: black, with
    // `text` centred line by line ('\n' separates lines; A-Z 0-9 and basic
    // punctuation). Independent of render_scale and of the scene/LOD/particle
    // uploads, so it is valid any time after init(), including before the
    // scene is ready: init() creates the font, clear quad, UI streams and the
    // tex_v/tex_f programs it needs. Advances the HUD upload and the UI
    // prewarm. Banners do not advance submitted_frames() and do not record
    // into presentation timing/histograms. A frame whose scene begin/end or
    // display-queue add fails is logged and does not rotate buffers.
    // Render owner only.
    void present_loading_banner(const char* text);
    // Render-owner only: drain any pending startup banner and zero frame-wait
    // accounting so gameplay/autopilot benchmarks start clean.
    void reset_frame_metrics();
    void set_surface_time(double time) { surface_time_=time; }
    void draw_frame(const Camera& camera, const char* overlay_text,
                    const particles::VisualFrame* particles = nullptr, bool particle_probe = false,
                    const std::vector<UiView>* ui = nullptr, const std::string* language = nullptr,
                    const ContactFrame* contact = nullptr);
    void shutdown();

    const RenderStats& stats() const { return stats_; }
    const char* error() const { return error_.c_str(); }

private:
    SceneLodOptions lod_options_;
    SceneLods lods_;
    SceneLodStream lod_stream_;
    SceneLodStream::Writes lod_writes_;
    bool lod_prepared_ = false;
    bool qualification_=false, spatial_cull_=true, global_batch_=false;
    int draw_percent_=100;
    std::vector<SceneBounds> scene_bounds_;
    QualificationOrder qualification_order_;
    GpuTiming gpu_timing_;
    GpuScenes gpu_scenes_;
    GpuFrames* gpu_frames_ = nullptr;
    uint32_t measured_frame_ = 0;
    bool create_empty_scene(LogFn log);
    void end_scene(GpuScene::Id id, bool last = false, const SceGxmNotification* vertex = nullptr, const SceGxmNotification* fragment = nullptr);
    std::string scene_audit_ = "normal";
    bool scene_cull_ = true, scene_cull_flip_ = false;
    bool runner_vision_ = false;
    float exposure_ = 1, vertex_exposure_ = 1;
    bool scene_mips_ = true;
    bool hsr_opaque_ = false, active_hsr_ = false;
    SceGxmFragmentProgram* fragment_decal_ = nullptr;  // frame * (colour + alpha)
    std::string lightmap_format_ = "rgb9e5";
    std::string grade_mode_ = "fragment";
    float display_gamma_ = kDisplayGamma;
    std::string post_impl_ = "math";
    PostVolume post_volume_ = PostVolume::London;
    PostLut post_lut_;
    bool char_light_ = true, grade_ = true, npc_draw_ = true, alice_draw_ = true;
    double display_wait_ms_ = 0, finish_wait_ms_ = 0;
    struct MemBlock {
        SceUID uid = -1;
        void* base = nullptr;
        size_t size = 0;
        bool mapped = false, cdram = false;
    };
    struct Program {
        void* data = nullptr;
        uint32_t size = 0;
        const SceGxmProgram* gxm = nullptr;
        SceGxmShaderPatcherId id = nullptr;
    };
    struct { Program program; SceGxmFragmentProgram* fs = nullptr; } decal_light_[2];  // on the light of the frame; 1: brightens
    struct Texture {
        SceGxmTexture gxm{};
        int width = 0;
        int height = 0;
        int mips = 0;
        uint32_t bytes = 0;
        bool srgb = false;
    };
    struct CharacterPart {
        AliceDrawVertex* vertices = nullptr;
        uint16_t* indices = nullptr;
        size_t vertex_count = 0;
        std::vector<AliceSection> sections;
        std::vector<AliceMaterial> materials;
        std::vector<int> material_texture;
    };
    struct NpcMesh {
        uint16_t* indices = nullptr;
        size_t index_count = 0;
        size_t vertex_count = 0;
        uint16_t* shadow = nullptr;  // fewer triangles over the same vertices, body_shadow.h
        size_t shadow_count = 0;
        std::vector<AliceSection> sections;
        std::vector<AliceMaterial> materials;
        std::vector<int> material_texture;
#ifdef ME_VITA
        bool reflective_paint = false;
        SceGxmTexture paint_cube{};
        int eye_shadow = -1;
        std::vector<int> loi_glow;  // the row of each material, loi_glow_row; empty when the mesh has none
#endif
    };

    bool alloc_block(MemBlock* block, size_t size, SceKernelMemBlockType type,
                     unsigned int attribs, const char* name, LogFn log);
    bool alloc_surface(MemBlock& block, size_t bytes, bool prefer_video, const char* name, LogFn log);
    void free_block(MemBlock* block);
    bool load_program(const char* name, const std::string& shader_dir, bool vertex,
                      Program* out, LogFn log);
    bool create_pipelines(LogFn log);
    void prepare_particle_textures(const particles::VisualFrame& frame);
    void admit_particle_texture(const std::string& relative_path);
    void prewarm_particle_textures();
    void draw_particles(const particles::VisualFrame& frame, const float wvp[16], bool probe);
    bool create_particle_buffers(size_t quads, LogFn log);
    bool create_particle_vertices(const Program& program, SceGxmVertexProgram** out);
#ifdef ME_VITA
    bool stage_particle_looks(const particles::VisualFrame& frame, const Camera& camera);
    bool bind_particle_look(const particles::VisualBatch& batch, const Texture& texture, const float wvp[16], int kind, float bright = 1);
    bool init_half_smoke(LogFn log);
    void draw_half_smoke(const SceGxmFragmentProgram* fs, size_t quad, const float wvp[16], const particles::HalfPart* part = nullptr, const particles::Look* look = nullptr);
    void draw_smoke_picture(const particles::VisualFrame& frame, const float wvp[16]);
    bool draw_particle_looks(const particles::VisualFrame& frame, const float wvp[16], float distance);
#endif
    void draw_contacts(const ContactFrame& contacts, const float wvp[16]);
    void draw_body_shadows(const float wvp[16], const Camera& camera);
    void mark_bodies(bool on);
    bool build_textures(const SceneData& scene, const std::string& texture_dir, LogFn log);
    // Font atlas, white texel, clear/upscale quads and the UI vertex/index
    // streams (ui_mem_). Called by init(); idempotent.
    bool build_ui(LogFn log, bool streamed = false);
    // The unlit tex_v/tex_f programs, their uniforms and the opaque/blend
    // fragment variants: everything present_loading_banner() and draw_text()
    // bind. Called by init() and again (no-op) by create_pipelines().
    bool create_ui_pipeline(LogFn log);
    // Picks the GXM layout for one base mip: compressed DXT mips are Morton
    // swizzled (the console rejects linear DXT), G8/RGBA stay linear.
    bool init_texture(const TextureMip& mip, uint8_t container_format,
                      const uint8_t* src, size_t src_bytes, void* dst, size_t dst_size,
                      Texture* out, const char* label, LogFn log);
    // Uploads every level of a container's stored chain at `dst`: each DXT
    // level is swizzled on its own, levels follow each other on 16-byte
    // boundaries, and the sampler is built with the chain's level count and the
    // mip filter. *used receives the bytes written.
    static bool set_transfer(Texture& tex, uint8_t flags);
    bool describe_texture(Texture* out, void* dst, SceGxmTextureFormat format, unsigned width,
                          unsigned height, unsigned levels, unsigned bytes, bool swizzle,
                          const char* label, LogFn log);
    bool upload_texture_chain(const TextureData& data, const VitaTextureChain& chain, void* dst,
                              size_t dst_size, size_t* used, Texture* out, const char* label,
                              LogFn log);
    // `center_width` > 0 centres each line within [x, x + center_width).
    void draw_text(float x, float y, float scale, const char* text, float r, float g, float b,
                   float center_width = 0.0f);
    // One textured quad over the whole display, sampling the scene target with
    // linear filtering (the render-scale upscale). Reuses the UI stream.
    void draw_upscale_quad();
    void set_identity_wvp();
    void set_ui_wvp();
    // `prewarm_cap` bounds the prewarm's CPU->CDRAM upload bytes in one frame
    // (including any compaction copies needed to place a page). It is a hard cap
    // checked before every subsequent page: a page whose placement would cross
    // it waits for the next frame. The first page of a frame (with any
    // compaction it needs) is always allowed so an oversized page or fragmented
    // atlas cannot starve the prewarm. Required (drawn or pinned HUD) pages are
    // not capped.
    void prepare_ui(const std::vector<UiView>* ui, const std::string* language,
                    size_t prewarm_cap = 512 * 1024);
    // Uploads the pinned HUD pages into the CDRAM atlas once per load_ui()
    // (they stay sticky); a CDRAM or bind failure becomes ui_failed().
    void upload_ui_hud();
    void fail_ui(const std::string& reason);
    void draw_native_ui();
    std::unique_ptr<UiStaging> ui_staging_;
    MemBlock ui_atlas_mem_;
    std::vector<UiDraw> ui_draws_;
    struct UiPage {
        SceGxmTexture texture{};
        size_t offset = 0;
        bool ready = false;
    };
    bool bind_ui_page(uint16_t id);
    bool ensure_ui_atlas();
    // Places one page in the atlas (first fit, compaction when fragmented) and
    // binds it. The caller guarantees resident + page fit the atlas budget.
    bool place_ui_page(uint16_t id, const uint8_t* pixels, size_t* bytes_copied = nullptr);
    // Returns true while the prewarm owns the staging worker's movie slot this
    // frame (the caller then must not request another movie).
    bool advance_ui_prewarm(UiAsset active, size_t upload_cap);
    std::vector<UiPage> ui_pages_;
    std::vector<uint16_t> ui_needed_, ui_resident_;
    bool ui_atlas_error_logged_ = false;
    bool ui_overflow_logged_ = false;
    // Off: never armed. Failed: armed, gave up for this load/language.
    enum class UiPrewarm : uint8_t { Off, Pending, Requested, Done, Failed };
    UiPrewarm ui_prewarm_ = UiPrewarm::Off;
    std::string ui_prewarm_language_ = "INT";
    std::string ui_prewarm_done_lang_;   // language of the last completed prewarm
    bool ui_hud_uploaded_ = false;       // pinned HUD pages placed + bound in CDRAM
    bool ui_banner_error_logged_ = false;
    std::vector<uint16_t> ui_sticky_;    // prewarmed pages kept resident when room allows
    std::string ui_load_error_;
    bool ui_target_logged_ = false;
    bool set_vertex_matrix(const float m[16], bool lit = false, bool vertex_light = false,
                           float emission = 0.f);
    // Character draws: one vertex uniform block (WVP plus the instance's probe
    // light) and one fragment block (tint, transfer flag, alpha cutoff).
    void set_character_uniforms(const float m[16], const CharacterLight& light, const CharacterShade* shade = nullptr,
                                uint32_t second = 0);
    void set_character_fragment(float tint, bool srgb, bool masked, uint32_t flags = 0, float red = 0.f);
    // Centre and extent of a skinned stream without touching every vertex.
    bool character_bounds(const AliceDrawVertex* vertices, size_t count, float center[3],
                          float extent[3]) const;
    void update_character_light(const AliceDrawVertex* vertices, size_t count);
    void update_npc_light(size_t instance);
    void set_fragment_tint(const float c[4], bool masked = true);
    void set_fragment_tints(const float c[4], const float lm[4], const float direction[4], bool masked);
    void log_gxm(int rc, const char* what, LogFn log);

    int width_ = 0;
    int height_ = 0;
    // Render scale (run.cfg `render_scale`): 1.0 draws straight to the display.
    float render_scale_ = 1.0f;
    int scene_width_ = 0, scene_height_ = 0;
    SceGxmRenderTarget* scene_target_ = nullptr;
    SceGxmColorSurface scene_color_{};
    SceGxmDepthStencilSurface scene_depth_{};
    SceGxmTexture scene_texture_{};
    MemBlock scene_color_mem_;
    MemBlock scene_depth_mem_;
    MemBlock scene_stencil_mem_;
    LogFn log_ = nullptr;
    std::string error_;
    RenderStats stats_;

    SceGxmContext* context_ = nullptr;
    SceGxmRenderTarget* render_target_ = nullptr;
    SceGxmColorSurface color_surface_[3]{};
    SceGxmDepthStencilSurface depth_surface_{};
    SceGxmSyncObject* display_sync_[3]{};
    void* display_buffer_[3]{};
    MemBlock display_mem_[3];
    MemBlock depth_mem_;
    MemBlock stencil_mem_;
    MemBlock vdm_ring_;
    MemBlock vertex_ring_;
    MemBlock fragment_ring_;
    MemBlock fragment_usse_ring_;
    MemBlock patcher_buffer_;
    MemBlock patcher_vertex_usse_;
    MemBlock patcher_fragment_usse_;
    SceGxmShaderPatcher* patcher_ = nullptr;
    PresentTiming present_timing_;
    void collect_presents();
    void log_present(const PresentSample& sample);
    void report_presents();
    PresentationOptions present_options_;
    // Preallocated before the frame loop, bounded even in an uncapped live run.
    static constexpr size_t kDeferredPresents = 4096;
    std::vector<PresentSample> deferred_presents_;
    // 128 KiB for live cadence logging. Replays know the bounded number
    // of samples left and can cover a whole chapter without reallocating.
    size_t cadence_frames_ = kCadenceFrames;
    struct FlipStamp { unsigned frame, vcount; unsigned long long us; };
    std::vector<FlipStamp> cadence_;
    unsigned present_count_ = 0, present_errors_ = 0, deferred_dropped_ = 0;
    unsigned present_deltas_[6]{}; // 0..4, >=5; first interval excluded.
    unsigned wait_calls_ = 0;
    double observer_collect_ms_ = 0, present_collect_ms_ = 0;
    int front_ = 0;
    int back_ = 1;
    bool vsync_ = true;
    unsigned vsync_interval_ = 1;
    int display_buffers_ = 3;

    // Family 0: plain, 1: lit, 2: character. Blend 0..3: solid/alpha/add/modulate.
    struct HsrFragment {
        Program program;
        SceGxmFragmentProgram* patched[4]{};
        const SceGxmProgramParameter *tint = nullptr, *lm = nullptr,
            *direction = nullptr, *transfer = nullptr;
    };
    HsrFragment hsr_[3];
    // scene_half: family 1 in half, without and with the curve of an sRGB image. Same picture, cheaper pixels.
    HsrFragment half_[2];
    bool half_ready_ = false;
    // The scene under one lamp more than its baked light: on a light map, on an sRGB image with a light map, on vertex light.
    struct LampPrograms {
        struct Vertex {
            Program program;
            SceGxmVertexProgram* vs = nullptr;
            const SceGxmProgramParameter *wvp = nullptr, *place = nullptr, *emission = nullptr;
        } vertex[2];  // 1: vertex light
        struct Fragment {
            Program program;
            SceGxmFragmentProgram* fs = nullptr;
            const SceGxmProgramParameter *tint = nullptr, *direction = nullptr, *colour = nullptr, *cone = nullptr;
        } fragment[3];
        bool ready = false;
    } lamp_;
#ifdef ME_VITA
    struct EmissionPrograms {
        Program vertex, fragment;
        SceGxmVertexProgram* vs = nullptr;
        SceGxmVertexProgram* base_vs = nullptr;
        SceGxmFragmentProgram* fs = nullptr;
        const SceGxmProgramParameter *wvp = nullptr, *control = nullptr, *gain = nullptr;
        unsigned sampler[3]{};
    } emission_;
    bool create_emission_programs(LogFn log);
    bool bind_emission(const DepthEmission& e, int slot, const float* wvp, const float* delta);
#endif
    std::vector<me::PlacedLight> scene_lamps_;
    uint32_t lamp_surface_ = 0;
    void create_lamp_programs(LogFn log);
    int lamp_for(size_t draw, uint32_t channels);
    void set_lamp(const me::PlacedLight& lamp, bool vertex_light, bool srgb, const float wvp[16], float emission,
                  const float tint[4]);
    const HsrFragment* lit_ = &hsr_[1];  // what family 1 uses for this draw
    void create_half_scene(const SceGxmBlendInfo* const* blends, LogFn log);
    void choose_lit(bool srgb, bool audit) { lit_ = half_ready_ && !audit ? &half_[srgb] : &hsr_[1]; }
    SceGxmFragmentProgram* material_fragment_program(int family, bool masked, int blend = 0) const;
    void bind_material_fragment(int family, bool masked, int blend = 0);
    Program prog_tex_v_;
    Program prog_tex_vc_v_;
    Program prog_tex_f_;
    Program prog_grade_post_;
    SceGxmFragmentProgram* fragment_post_ = nullptr;
    unsigned post_texture_unit_ = 0;
    unsigned post_lut_unit_ = 0;
    std::unique_ptr<PostLut::Levels> post_levels_;
    PostSlots post_slots_;
    // 32 KiB of half floats, a 510-entry direct table and optional 8-bit copy.
    static constexpr size_t post_stride = PostLut::size * sizeof(PostLut::Row) + 4096 + 2048;
    MemBlock post_lut_mem_;
    SceGxmTexture post_lut_texture_{};
    SceGxmTexture post_direct_texture_{};  // PostLut::direct, for the pass without effects only
    bool post_direct_ = false;
    SceGxmTexture post_small_texture_{};  // what the plain pass reads: the one above, or its 8 bits by default in ME
    uint32_t* post_small_ = nullptr;      // in the block of the scene, behind the rows of post_direct_texture_
    void place_small_table();
    PostLut::Row* post_rows() const;
    PostLut::Row* post_direct_rows() const;
    uint32_t* small_pixels() const;
    bool new_colours_ = false, new_light_table_ = false;
    void upload_post_lut();
    const SceGxmProgramParameter* post_gamma_param_ = nullptr;
    Program prog_tex_lit_v_;
    Program prog_tex_lit_f_;
    MeAircraftSurface aircraft_;
#ifdef ME_VITA
    struct PaintShader {
        Program vertex, fragment;
        SceGxmVertexProgram* vs = nullptr;
        SceGxmFragmentProgram* fs = nullptr;
        const SceGxmProgramParameter* matrices[8]{};
        const SceGxmProgramParameter *colour = nullptr, *scale = nullptr;
        unsigned sampler[4]{};
    } paint_;
    bool create_paint_shader(LogFn log);
    bool bind_paint(const NpcMesh& mesh, const float* view, const Camera& eye, const CharacterShade& shade, float strength);
    struct ScreenShader {
        Program fragment;
        SceGxmFragmentProgram* fs = nullptr;
        const SceGxmProgramParameter* tint = nullptr;
        unsigned first = 0, second = 0;
    } screen_;
    bool create_screen_shader(LogFn log);
    struct EyeShadowShader {
        Program fragment;
        SceGxmFragmentProgram* fs = nullptr;
        unsigned sampler = 0;
    } eye_shadow_;
    bool create_eye_shadow_shader(LogFn log);
    struct FadeShader {
        Program fragment;
        SceGxmFragmentProgram* fs = nullptr;
        const SceGxmProgramParameter *color = nullptr, *gain = nullptr;
        unsigned scene = 0, table = 0;
    } fade_;
    struct DeathShader {
        Program fragment;
        SceGxmFragmentProgram* fs = nullptr;
        const SceGxmProgramParameter *terms = nullptr, *depth_terms = nullptr;
        unsigned scene = 0, table = 0, depth = 0;
        SceGxmTexture depth_texture{};
        float depth_values[2]{};  // of the frame
        // The fade of the game hides a death: the two do not meet in the scripts, but for the white after it.
        bool shows(const MeScreenFade& fade) const { return fs && fade.death > 0.f && fade.amount <= 0.f; }
    } death_;
    MeScreenFade screen_fade_;
    bool create_fade_shader(LogFn log);
    bool create_death_shader(LogFn log);
    // The light of the air over the finished scene (render_light.cpp). Empty when its key is off.
    struct LightPass {
        enum Which { kHaze, kGrade, kGradeFade, kGradeDeath, kGather, kAcross, kDown, kGradeSpeed, kPrograms };
        enum Constant { kRay, kSun, kDepthRange, kDistance, kAngle, kLimits, kColor, kFade, kFadeGain, kDeath, kDepthTerms,
                        kEdge, kStep, kConstants };
        enum Sampler { kScene, kTable, kLight, kDepth, kTextures };
        struct FinalProgram {
            Program fragment;
            SceGxmFragmentProgram* fs = nullptr;
            const SceGxmProgramParameter* constant[kConstants]{};
            unsigned unit[kTextures]{};
        } programs[kPrograms];
        MemBlock memory;
        LightStorage layout;
        PostSlots slots;
        uint32_t* table_pixels = nullptr;
        std::unique_ptr<LightTable> table;
        SceGxmRenderTarget* target = nullptr;
        // 0: the light to add. With the glare, 1: the glare between its two ways, 2: the haze alone.
        SceGxmColorSurface surface[3]{};
        SceGxmTexture picture[3]{}, table_texture{}, black{}, depth{};
        SunHazeTerms haze;
        GlareTerms glare;
        bool seen = false, stale = true;  // seen: in the frame that is drawn, before prepare_light the one before
    } light_;
    bool create_light_pass(LogFn log);
    void release_light_pass();
    void prepare_light(const Camera& camera, bool new_colours);
    bool light_reads_depth() const;
    void draw_light_picture();
    void draw_light_step(LightPass::Which which);
    void bind_light_grade(bool fades);
    // The same light the cheap way (render_cheap.cpp). ME uses it by default. effects_cheap_off.flag requests the full path.
    struct CheapLight {
        enum Which { kHaze, kGlow, kBlur, kRoot, kJoin, kGrade, kPrograms };
        struct Step {
            Program fragment;
            SceGxmFragmentProgram* fs = nullptr;
            const SceGxmProgramParameter* constant[4]{};
            unsigned unit[3]{};
        } programs[kPrograms];
        Program mesh_vertex, taps_vertex;
        SceGxmVertexProgram *mesh_vs = nullptr, *taps_vs = nullptr;
        const SceGxmProgramParameter *corner[4]{}, *tap = nullptr;
        void* mesh = nullptr;  // borrowed from light_.memory, like the table and small picture
        PostSlots slots;
        uint32_t* table_pixels = nullptr;
        uint16_t* indices = nullptr;
        SceGxmRenderTarget* target = nullptr;
        SceGxmColorSurface surface{};
        SceGxmTexture picture{}, table_texture{};
        bool ready = false, stale = true;
        bool direct = false;  // the last pass of the frame reads the table of its own, and the light is written for it
    } cheap_;
    struct UberPass {
        struct Step {
            Program program;
            SceGxmFragmentProgram* fs = nullptr;
            const SceGxmProgramParameter* constants[10]{};
            int units[4] = {-1, -1, -1, -1};
        };
        Program vertex;
        SceGxmVertexProgram* vs = nullptr;
        Step light[32], veil[2], mask, over[8];
        unsigned key = 0;
        bool ready = false, folded = false, sky_mask = false;
    } uber_;
    bool create_uber(LogFn log);
    bool load_uber(UberPass::Step& step, const char* name, const SceGxmProgram* vertex,
                   const char* const* constants, const char* const* samplers, LogFn log, bool veil = false);
    void release_uber();
    void draw_uber();
    void draw_sky_mask();
    bool draw_uber_over();
    bool fall_vertex(const char* name, Program& vertex, SceGxmVertexProgram** vs, LogFn log);
    FallGrid::Vertex* fill_fall();
    bool create_cheap_light(LogFn log);
    void release_cheap_light();
    void draw_cheap_light();
    void draw_cheap_step(CheapLight::Which which, const SunHazeMesh* mesh = nullptr);
    // The added light of the frame: the small picture when it is the glare alone, the cheap way.
    bool light_is_small() const { return !uber_.key && cheap_.target && !light_.haze.seen; }
    const SceGxmTexture* light_below() const { return light_is_small() ? &cheap_.picture : &light_.picture[0]; }
    const SceGxmTexture* light_unflashed() const { return fog_.terms.seen() ? &fog_.picture : light_below(); }
    const SceGxmTexture* light_texture() const { return uber_.key ? &light_.picture[0] : charged_.terms.seen() ? &charged_.picture : light_unflashed(); }
    // The fog of a level over that light (render_cheap.cpp). Empty without height_fog.flag or without the cheap way.
    struct FogPass {
        enum Which { kOne, kTwo, kFour, kPrograms };
        enum Constant { kSlope, kDepthTerms, kEnds, kLight, kCode, kConstants };
        struct Step {
            Program fragment;
            SceGxmFragmentProgram* fs = nullptr;
            const SceGxmProgramParameter* constant[kConstants]{};
            unsigned depth = 0, light = 0;
        } programs[kPrograms];
        struct Last {
            Program fragment;
            SceGxmFragmentProgram* fs = nullptr;
            unsigned unit[3]{};
        } last;  // CheapLight::kGrade under the fog
        MemBlock memory;
        SceGxmColorSurface surface{};
        SceGxmTexture picture{};
        HeightFogTerms terms;  // of the frame; before prepare_light, of the one before
        bool ready = false;
    } fog_;
    bool create_fog(LogFn log);
    // One more picture as large as the light, and a scene over the whole of it.
    bool make_late_light(MemBlock& memory, SceGxmTexture& picture, SceGxmColorSurface& surface, const char* name, LogFn log);
    void* begin_late_light(const SceGxmColorSurface& surface, SceGxmFragmentProgram* fs);
    void end_late_light(GpuScene::Id id);
    // The flash of a full slow time, over all of that light. Empty without screen_effects.flag or without the cheap way.
    struct ChargedPass {
        Program fragment;
        SceGxmFragmentProgram* fs = nullptr;
        const SceGxmProgramParameter* constant[3]{};  // uRing, uDim, uCode
        unsigned scene = 0, light = 0;
        MemBlock memory;
        SceGxmColorSurface surface{};
        SceGxmTexture picture{};
        ChargedTerms terms;  // of the frame; before prepare_light, of the one before
        bool ready = false;
    } charged_;
    bool create_charged(LogFn log);
    void release_charged();
    void draw_charged();
    void release_fog();
    void draw_fog();
    // A long fall and the scope of a rifle, over the finished picture: render_over.cpp. Only the fall needs screen_effects.flag.
    struct OverPass {
        struct Step {
            Program fragment;
            SceGxmFragmentProgram* fs = nullptr;
            const SceGxmProgramParameter* much = nullptr;
            int unit[3] = {-1, -1, -1};  // tex, table, light
        } fall, lit_fall, scope;
        Program vertex;
        SceGxmVertexProgram* vs = nullptr;
        MemBlock mesh, memory;
        FallGrid::Vertex* vertices[2]{};
        uint16_t* indices = nullptr;
        SceGxmTexture glass{};
        TaserPicture clouds;
        MeOverPicture now;
        int frame = 0;
        unsigned grids = 0, grid_us = 0, grid_most = 0;  // of the fall that shows
        bool falls = false, scopes = false, scope_pending = false;
    } over_;
    void create_over(LogFn log);
    void create_scope(LogFn log);
    void release_over();
    bool load_over(const char* name, SceGxmProgram const* vertex, bool darkens, OverPass::Step& step, LogFn log);
    void draw_over();
    // The cheap way of a hit and of a fast run: render_cheap_grade.cpp.
    struct CheapGrade {
        static constexpr int kWidth = GlowTerms::width, kHeight = GlowTerms::height;
        enum Which { kGather, kBlur, kJoin, kHit, kHitBare, kField, kTaser, kSpeed, kSpeed3, kLightSpeed, kLightSpeed3, kSpeed1, kLightSpeed1,
                     kFogSpeed, kFogSpeed3, kFogSpeed1, kPrograms };
        struct Step {
            Program fragment;
            SceGxmFragmentProgram* fs = nullptr;
            const SceGxmProgramParameter* constant[2]{};
            unsigned unit[4]{};
        } programs[kPrograms];
        struct Vertex {
            Program program;
            SceGxmVertexProgram* vs = nullptr;
            const SceGxmProgramParameter* constant = nullptr;
        } taps, three;
        MemBlock memory;  // the blurred lens
        SceGxmRenderTarget* target = nullptr;
        SceGxmColorSurface surface{};
        SceGxmTexture lens{};
        const SceGxmTexture* seen = nullptr;  // what the last pass puts over the scene, if anything
        bool ready = false, tased = false;
    } cheap_grade_;
    bool create_cheap_grade(LogFn log);
    void release_cheap_grade();
    bool hit_is_cheap() const;
    void draw_cheap_lens();
    void draw_cheap_grade_step(CheapGrade::Which which);
    void draw_cheap_hit();
    void draw_cheap_rings();
    // The blur of a fast run, in the colour pass. A fade and the picture of a death show without it.
    struct SpeedBlur {
        Program vertex, fragment;
        SceGxmVertexProgram* vs = nullptr;
        SceGxmFragmentProgram* fs = nullptr;
        const SceGxmProgramParameter* constant = nullptr;
        unsigned scene = 0, table = 0;
        MemBlock mesh;
        uint16_t* indices = nullptr;
        float longest[3]{};  // SpeedMesh::longest
        float amount = 0;    // of the frame
        // Under it the longest line is shorter than half a pixel.
        bool shows() const { return fs && amount > .0075f; }
    } speed_;
    bool create_speed_blur(LogFn log);
    void release_speed_blur();
    void draw_speed_grade();
    // The pictures of a hit, in place of the last pass (render_hit.cpp). Empty when their key is off.
    struct HitPass {
        enum Which { kGather, kAcross, kDown, kGrade, kGradeFade, kGradeDeath, kGradeTaser, kPrograms };
        enum Constant { kDepthTerms, kAmount, kStep, kMix, kGrey, kFade, kFadeGain, kDeath, kConstants };
        enum Sampler { kScene, kTable, kLens, kDepth, kSharp, kLight, kClouds, kTextures };
        struct FinalProgram {
            Program fragment;
            SceGxmFragmentProgram* fs = nullptr;
            const SceGxmProgramParameter* constant[kConstants]{};
            unsigned unit[kTextures]{};
        } programs[kPrograms];
        Program vertex;
        SceGxmVertexProgram* vs = nullptr;
        MemBlock memory, mesh;  // two small pictures and a black texture; the grid of two frames
        HitGrid::Vertex* vertices[2]{};
        uint16_t* indices = nullptr;
        SceGxmRenderTarget* target = nullptr;
        SceGxmColorSurface surface[2]{};
        SceGxmTexture picture[2]{}, black{}, depth{}, clouds{};
        TaserPicture taser;  // empty without taser.fx: a taser then changes nothing
        Program taser_vertex;
        SceGxmVertexProgram* taser_vs = nullptr;
        const SceGxmProgramParameter *tile = nullptr, *pan = nullptr, *taser_mix = nullptr;
        LensTerms lens;
        MeHitPicture now;
        int frame = 0;
        bool seen = false;
    } hit_;
    bool create_hit_pass(LogFn log);
    void release_hit_pass();
    void prepare_hit(const Camera& camera);
    void draw_hit_lens();
    void draw_hit_step(HitPass::Which which);
    void draw_hit_grade(bool fades);
    void set_taser_vertices();
    // A second view of the scene (render_second.cpp).
    struct SecondPicture {
        MemBlock colour, depth, indices;
        SceGxmRenderTarget* target = nullptr;
        SceGxmColorSurface surface{};
        SceGxmDepthStencilSurface depth_surface{};
        SceGxmTexture texture{};
        SecondList list;
        size_t room = 0;
        unsigned width = 0, height = 0, frame = 0;
        int draws = 0, triangles = 0;
        float bias = 0, exposure = 1;
        bool made = false;
    };
    struct { SecondPicture picture; SecondView view; uint64_t id = 0, drawn = 0; unsigned us = 0; bool asked = false; } small_;
    struct Pipeline {
        PipelineSerial serial;
        PipelinePages pages;
        SceGxmNotification vertex[2]{}, fragment[2]{};
        MemBlock colour, lights;
        SceGxmDepthStencilSurface primary_depth{};
        void* cheap_pixels = nullptr;
        SecondPicture mirror, small;
        PipelineSample samples[2];
        unsigned last_vertex = 0;
    };
    std::unique_ptr<Pipeline> pipe_;
    struct PipelineTimes {
        struct Cost {
            uint64_t total = 0, peak = 0;
            unsigned count = 0;
            void add(uint64_t us) { total += us; if (us > peak) peak = us; ++count; }
        } finish, fence, indices, hud, present;
    } pipe_times_;
    // Totals on the render thread, printed once with the pipeline report.
    struct SurfaceCounts {
        unsigned frames = 0, moving = 0, move_uploads = 0;
        unsigned panes = 0, clipped = 0, field_draws = 0, field_binds = 0, field_uploads = 0;
        unsigned matrices = 0, waits = 0;
        unsigned reflected = 0, repeated = 0, vp = 0, fp = 0;
        unsigned second = 0, second_vp = 0, second_fp = 0;
        PipelineTimes::Cost resolve, mirror;
    } surface_counts_;
    void release_pipeline();
    void report_pipeline();
    void acquire_frame();
    void wait_serial(unsigned serial, bool vertex = false);
    void rotate_surfaces();
    PostLut::SceneSample scene_sample() const;
    void remember_sample();
    static void swap_second_buffers(SecondPicture& a, SecondPicture& b);
    bool create_second(SecondPicture& p, unsigned width, unsigned height, size_t indices, LogFn log, bool buffers_only = false);
    void release_second(SecondPicture& p);
    void draw_second(SecondPicture& p, const SecondView& view, GpuScene::Id id, double seconds);
    void second_tint(const SceneMaterial* m, int slot, float tint[4]) const;
    // The mirrors of the level (render_mirror.cpp). Empty when their key is off.
    struct Mirrors {
        struct Known { me::Mirror mirror; size_t material; int base; };  // the material has what the picture is multiplied by
        std::vector<Known> known;
        MirrorSurfaces surfaces;
        std::vector<int16_t> of_material;  // place in `known`, -1: shows no mirror
        SecondPicture picture;
        SecondPace pace;
        int shown = -1, drawn = -1;        // of this frame, and the one that is in the picture
        Program fragment;
        SceGxmFragmentProgram* fs = nullptr;
        const SceGxmProgramParameter *light = nullptr, *pixel = nullptr;
        unsigned units[3]{};
    } mirror_;
    bool create_mirror(LogFn log);
    void release_mirror();
    void bind_mirrors();
    void prepare_mirror(const std::vector<SceneDraw>& draws, const Camera& camera, double seconds);
    void draw_mirror(const std::vector<SceneDraw>& draws, const float* wvp, unsigned width, unsigned height);
    // The flares of the lens (render_flare.cpp). Empty when their key is off.
    struct Flares {
        struct Slot {
            std::vector<const void*> owners;  // whose box each number counts
            unsigned serial = 0;              // the frame that wrote it, plus 1; 0 once read
        } slots[2];
        FlareFile file;
        FlarePicture picture;
        std::vector<MeFlare> now;
        std::vector<std::pair<const void*, float>> seen;
        std::vector<SceGxmTexture> textures;
        MemBlock pictures, ring;
        Program vertex, fragment[2];
        SceGxmVertexProgram* vs = nullptr;
        SceGxmFragmentProgram* fs[2]{};
        const SceGxmProgramParameter* wvp = nullptr;
        unsigned unit[2][2]{};
        Slot* used = nullptr;
    } flares_;
    bool create_flares(LogFn log);
    void release_flares();
    void prepare_flares(const Camera& camera, double seconds);
    void draw_flares(const float wvp[16], bool veils = false);
    // The real reflections (render_reflections.cpp). Empty when their key is off or the chapter has no levels.mirror.
    struct Reflections {
        MirrorFile file;
        MemBlock pictures, frames;
        std::vector<SceGxmTexture> skies;
        std::vector<const MirrorLook*> materials;  // of the scene on the screen
        Program vertex;
        SceGxmVertexProgram* vs[2]{};  // 1: vertex light
        const SceGxmProgramParameter *wvp = nullptr, *eye = nullptr;
        struct Fragment {
            Program program;
            SceGxmFragmentProgram* fs[2]{};  // 1: glass
            const SceGxmProgramParameter *tint = nullptr, *at = nullptr, *by = nullptr, *mean = nullptr;
            const SceGxmProgramParameter* opacity = nullptr;
            unsigned picture = 0, light = 0, sky = 0;
        } fragment[3][2];  // linear atlas, sRGB atlas, vertex light; sampled or Fresnel alpha
    } mirrors_;
    bool create_mirrors(const std::string& path, const std::vector<Sha256Digest>& sources, LogFn log);
    void release_mirrors();
    void place_mirrors();
    struct MirrorState {
        const SceGxmVertexProgram* vp = nullptr;
        const SceGxmFragmentProgram* fp = nullptr;
        const SceGxmTexture *picture = nullptr, *sky = nullptr, *light = nullptr;
        unsigned light_unit = 0;
        int material = -1;
        uint32_t first = UINT32_MAX;
    };
    bool bind_mirror(MirrorState& state, const MirrorLook& look, bool glass, bool vertex_light, const float wvp[16],
                     const Camera& camera, const float tint[4], bool srgb, const SceGxmTexture* picture);
    struct EmptyScene {  // 16 by 16 without a triangle: what the timing itself costs
        bool wanted = false;
        SceGxmRenderTarget* target = nullptr;
        SceGxmColorSurface surface{};
        MemBlock memory;
    } empty_;
    struct HazeShader {
        Program vertex, fragment;
        SceGxmVertexProgram* vs = nullptr;
        SceGxmFragmentProgram* fs = nullptr;
        const SceGxmProgramParameter* wvp = nullptr;
        const SceGxmProgramParameter* gain = nullptr;
    } haze_;
    bool create_haze_shader(LogFn log);
    struct MeUiShaders {
        Program vertex, column, veil, open;  // open: with open_ui.flag, for the pictures
        SceGxmVertexProgram* vs = nullptr;
        SceGxmFragmentProgram *pictures = nullptr, *column_fs = nullptr, *veil_fs = nullptr;
        const SceGxmProgramParameter *wvp = nullptr, *emission = nullptr, *values[4]{};
        const SceGxmProgramParameter *tint = nullptr, *cutoff = nullptr;  // of the program of the pictures
        unsigned units[3]{};
    } me_ui_;
    // Additive light, added to the decoded frame: beams (core/me_beam.h) and baked surfaces.
    struct LightShaders {
        enum Constant { kMatrix, kCamera, kLight, kFade, kScroll, kGain, kFirst, kSecond, kConstants };
        Program vertex, fragment;
        SceGxmVertexProgram* vs = nullptr;
        SceGxmFragmentProgram* fs = nullptr;
        const SceGxmProgramParameter* in[2][kConstants]{};  // vertex program, pixel program: null where it has no use for one
        unsigned sampler = 0;
    } added_[5];  // cone, shaft/card, baked, sliding waves, masked plane
    bool create_light_shaders(LogFn log);
    void draw_loi_glow(const NpcMesh& mesh, float amount, const float* wvp, SceGxmCullMode front);
    void draw_npcs(const float* wvp, const Camera& camera, int material_pass, bool turned = false);
    bool bind_added_light(const SceneMaterial& material, int slot, const float* wvp, const float* delta,
                          const Camera& camera, double seconds);
    struct AircraftShaders {
        Program vertex, rotor, glass;
        SceGxmVertexProgram* vs = nullptr;
        SceGxmFragmentProgram* fs[2]{};
        const SceGxmProgramParameter* wvp = nullptr;
        const SceGxmProgramParameter* bone = nullptr;
        const SceGxmProgramParameter* camera = nullptr;
        const SceGxmProgramParameter* motion = nullptr;
        unsigned sampler[2]{};
    } air_;
    bool create_aircraft_shaders(LogFn log);
    bool bind_aircraft_surface(uint32_t flags, int slot, const float* wvp, const Camera& camera);
#endif
    Program prog_tex_char_v_;
    Program prog_tex_char_f_;
    SceGxmVertexProgram* vertex_program_ = nullptr;
    SceGxmVertexProgram* vertex_program_lit_ = nullptr;
    SceGxmVertexProgram* vertex_program_char_ = nullptr;
    // Opt-in, fixed 360-frame differential capture; never enabled by default.
    bool audit_enabled_ = false;
    unsigned audit_frame_ = 0;
    SceGxmVertexProgram* vertex_program_lm_ = nullptr;
    SceGxmVertexProgram* vertex_program_vc_ = nullptr;
    SceGxmFragmentProgram* fragment_opaque_ = nullptr;
    SceGxmFragmentProgram* fragment_blend_ = nullptr;
    SceGxmFragmentProgram* fragment_additive_ = nullptr;
    SceGxmFragmentProgram* fragment_modulate_ = nullptr;
    SceGxmFragmentProgram* fragment_lit_opaque_ = nullptr;
    SceGxmFragmentProgram* fragment_lit_blend_ = nullptr;
    SceGxmFragmentProgram* fragment_lit_additive_ = nullptr;
    SceGxmFragmentProgram* fragment_lit_modulate_ = nullptr;
    SceGxmFragmentProgram* fragment_vc_ = nullptr;
    SceGxmFragmentProgram* fragment_char_opaque_ = nullptr;
    SceGxmFragmentProgram* fragment_char_blend_ = nullptr;
    const SceGxmProgramParameter* wvp_param_ = nullptr;
    const SceGxmProgramParameter* lit_wvp_param_ = nullptr;
    const SceGxmProgramParameter* vc_wvp_param_ = nullptr;
    const SceGxmProgramParameter* vc_emission_param_ = nullptr;
    const SceGxmProgramParameter* tint_param_ = nullptr;
    const SceGxmProgramParameter* lit_tint_param_ = nullptr;
    const SceGxmProgramParameter* lm_tint_param_ = nullptr;
    const SceGxmProgramParameter* dir_tint_param_ = nullptr;
    const SceGxmProgramParameter* alpha_param_ = nullptr;
    const SceGxmProgramParameter* lit_alpha_param_ = nullptr;
    const SceGxmProgramParameter* char_wvp_param_ = nullptr;
    const SceGxmProgramParameter* char_ambient_param_ = nullptr;
    const SceGxmProgramParameter* char_dir_param_ = nullptr;
    const SceGxmProgramParameter *char_lamp_param_ = nullptr, *char_ground_param_ = nullptr, *char_sky_param_ = nullptr, *char_up_param_ = nullptr;
    const SceGxmProgramParameter* char_tint_param_ = nullptr;
    const SceGxmProgramParameter* char_transfer_param_ = nullptr;
    const SceGxmProgramParameter* char_alpha_param_ = nullptr;
    const SceGxmProgramParameter* texture_param_ = nullptr;
    const SceGxmProgramParameter* lm_texture_param_ = nullptr;
    unsigned int texture_unit_ = 0;
    unsigned int lm_texture_unit_ = 1;
    unsigned int char_texture_unit_ = 0;  // tex_char_f's own sampler resource

    MemBlock vertex_mem_;
    MemBlock index_mem_;
    void* vertex_base_ = nullptr;
    uint16_t* index_base_ = nullptr;

    Program particle_programs_[3];
    SceGxmVertexProgram* particle_vertex_program_ = nullptr;
    SceGxmFragmentProgram* particle_fragment_programs_[2][3]{};
    const SceGxmProgramParameter* particle_wvp_ = nullptr;
    const SceGxmProgramParameter* particle_tile_ = nullptr;
    const SceGxmProgramParameter* particle_material_[2]{};
    unsigned particle_sampler_[2]{};
    MemBlock particle_ring_, particle_indices_;
    struct ParticleMemory {
        MemBlock cache;  // W1 LRU
#ifdef ME_VITA
        ParticleArena arena;
        MemBlock blocks[ParticleArena::capacity];
#endif
    } particle_texture_mem_;
    void free_block(ParticleMemory* memory) {
        free_block(&memory->cache);
#ifdef ME_VITA
        for (auto& block : memory->blocks) free_block(&block);
        memory->arena = {};
#endif
    }
    size_t particle_page_ = 0;
#ifdef ME_VITA
    struct LookShaders {
        struct Vertex {
            Program program;
            SceGxmVertexProgram* vs = nullptr;
            const SceGxmProgramParameter *wvp = nullptr, *tile = nullptr, *flip = nullptr, *picture = nullptr, *behind = nullptr, *cover = nullptr;
        } vertex[2];                     // sprites, meshes
        Program fragment[2][3];          // [two pictures][its own light, the light behind too, into the small picture]
        SceGxmFragmentProgram* fs[2][2][3]{};  // the same behind [mesh]: a fragment program is made for one vertex program
        const SceGxmProgramParameter* mix[2][3]{};
        unsigned sampler[2][3]{};
        bool ready = false;
    } look_shaders_;
    struct HalfSmoke {
        SmokePlan plan;
        Program vertex, pixels[2];
        SceGxmVertexProgram* vs = nullptr;
        SceGxmFragmentProgram *join = nullptr, *clear = nullptr;
        const SceGxmProgramParameter *wvp = nullptr, *constant[4]{};
        unsigned unit = 0;
        MemBlock memory;
        SceGxmTexture picture{};
        SceGxmColorSurface surface{};
        SceGxmRenderTarget* target = nullptr;
        size_t next = 0;  // the first part that is not in the frame yet
        bool ready = false;
    } half_smoke_;
#endif
    unsigned particle_slot_serial_[2]{};
    struct ParticleTexture {
        Texture texture;
        VitaTextureChain header;
        size_t offset = 0;
        unsigned last_use = 0;
        bool failed = false;
    };
    std::string particle_texture_dir_;
    std::unordered_map<std::string, ParticleTexture> particle_textures_;
    std::vector<const particles::VisualBatch*> particle_upload_order_;
    std::vector<ParticleTexture*> particle_resident_;
    size_t particle_probe_bytes_ = 0;
    uint64_t particle_copy_us_ = 0;
    double particle_probe_pixels_ = 0;
    bool particle_probe_pending_ = false;
    bool particle_skip_logged_ = false;
    size_t particle_batch_ = 0, particle_quads_skipped_ = 0;

    MemBlock texture_mem_;
#ifdef ME_VITA
    ZoneTimings zone_timings_;
    struct Publication { unsigned frame; int from, to; };
    std::vector<Publication> publications_;
    size_t publication_cursor_ = 0;
    uint64_t previous_flip_ = 0, longest_flip_ = 0;
    unsigned longest_frame_ = 0;
    std::unique_ptr<levels::Allocator> level_allocator_;
    std::unique_ptr<levels::Resident> levels_;
    levels::ImageViews<Texture> level_views_;
    BindTimes bind_times_;
    MeAirlinerTrail airliner_trail_;
    MemBlock airliner_alpha_;
    int airliner_slot_ = -1;
    void bind_airliner_trail(size_t material);
    MeScreenFilms films_;
    int film_first_ = 0x7fffffff;  // the films are the last of textures_
    bool show_film(int film, const void* picture, unsigned width, unsigned height);
    void bind_screen_films();
    MemBlock shared_texture_mem_;
    SceneTextureStream* texture_stream_ = nullptr;
    uint64_t shared_identity_ = 0;
    size_t shared_bytes_ = 0;
    bool retain_shared_ = false;
    bool upload_pack(const std::string& path, const struct TexturePack& pack, std::string& why, LogFn log);
#endif
    bool bind_scene_textures(const SceneData& scene, const std::vector<std::string>& names,
                             const std::vector<int>& slot_of_name);
    bool bind_material_views();  // of the tables just published
    std::vector<Texture> textures_;
    std::vector<SceneDraw> scene_draws_;
    SceneTables tables_;
    SceneMaterialAudit material_audit_;
    DeviceRecord::Shown device_frame_;
    std::function<void()> drawn_;  // on_drawn
    // Effects drawn in this frame. The code that draws effects as meshes of the scene counts them here, from 0 on.
    int effect_batches_ = 0, effect_meshes_ = -1;
    // The shaders that only some materials ask for.
    bool make_material_shaders(const SceneData& scene, LogFn log);
    std::vector<float> draw_centroid_;   // 3 floats per draw, for blending order
    SceGxmTexture white_texture_{};
    SceGxmTexture contact_texture_{};
    void* contact_vertices_ = nullptr;
    void* white_data_ = nullptr;

    // Alice: a static index buffer, a per-frame CPU-skinned vertex buffer and
    // the three material textures in their own CDRAM block.
    MemBlock character_mem_;
    MemBlock skin_ring_mem_;
    std::vector<AliceDrawVertex*> skin_slots_[2]; // body, parts, NPC rows
    unsigned skin_slot_serial_[2] = {0, 0};
    unsigned finished_frames_ = 0;
    MemBlock character_tex_mem_;
    void* character_vertex_base_ = nullptr;
    uint16_t* character_index_base_ = nullptr;
    size_t character_vertex_count_ = 0;
    std::vector<AliceSection> character_sections_;
    std::vector<AliceMaterial> character_materials_;
    std::vector<Texture> character_textures_;
    std::vector<int> character_material_texture_;
    std::vector<CharacterPart> character_parts_;
    MemBlock character_parts_mem_;
    MemBlock character_parts_tex_mem_;
    struct CrowdSection {
        const uint16_t* indices;  // of one person after the other
        uint32_t index_count;     // of one person
        size_t texture;
        bool shadow;
    };
    struct CrowdMesh {
        size_t vertex_count = 0;
        std::vector<CrowdSection> sections;
    };
    MemBlock crowd_mem_, crowd_tex_mem_;
    AliceDrawVertex* crowd_vertices_[2]{};
    std::vector<Texture> crowd_textures_;
    std::vector<CrowdMesh> crowd_meshes_;
    std::vector<MeCrowdDraw::Group> crowd_groups_;
    unsigned crowd_bank_ = 0;
    void draw_crowd(const float wvp[16], int pass, bool turned = false);
    bool fill_crowd(const MeCrowdDraw& street, const std::string& texture_dir, LogFn log);
    void reset_crowd();
    uint8_t* mark_space_ = nullptr;  // borrowed from ui_mem_ only when streaming
    MemBlock mark_mem_, mark_tex_mem_;
    SceneVertex* mark_vertices_[2]{};
    uint16_t* mark_indices_ = nullptr;
    Texture mark_texture_;
    size_t mark_corners_ = 0;
    unsigned mark_bank_ = 0;
    bool mark_brightens_ = false;
    // Those that add light: their own sheet, and one draw each because their light goes with the eye.
    Texture shine_texture_;
    MeMarkDraw::Shines shines_;
    float shine_gain_ = 0;
    void draw_marks(const float wvp[16], float znear);
    void draw_shines(const float wvp[16], const Camera& camera);
    void reset_marks();
    MemBlock npc_mem_;
    MemBlock npc_tex_mem_;
    std::vector<Texture> npc_textures_;
    std::vector<NpcMesh> npc_meshes_;
    std::vector<AliceDrawVertex*> npc_instance_vertices_;
    std::vector<int> npc_instance_mesh_;
    std::vector<size_t> npc_instance_capacity_;
    size_t npc_dynamic_start_ = 0;
    std::vector<uint8_t> npc_instance_visible_;
    std::vector<std::pair<bool, Mat4>> npc_carry_;
    std::vector<float> npc_red_;
    std::vector<std::pair<bool, CharacterShade>> npc_shades_;
    std::vector<std::pair<size_t, BodyShadow>> npc_shadows_;  // the slot of the body
    std::pair<bool, CharacterShade> arms_shade_, legs_shade_;
    float char_scale_ = 1;  // of the light that the vertex program was given last
    size_t npc_vertex_bytes_ = 0;
    // Character lighting: the baked-irradiance probe grid, one light per NPC
    // instance and one for Alice/the outfit.
    LightProbeGrid probes_;
    const char* zone_loading_ = nullptr;
    void draw_loading_banner(const char* text);
    bool me_post_enabled_ = false;
    CharacterLight character_light_;
    std::vector<CharacterLight> npc_lights_;
    std::vector<uint8_t> npc_lights_ready_;
    unsigned frame_index_ = 0;
    bool character_visible_ = false;
    bool waited_previous_frame_ = false;
    bool lod_selected_ = false;
    uint64_t lod_select_us_ = 0;
    DrawPhaseUs last_draw_phases_{};
    // `mover` is the state that places the draw, -1 for one that stands still. A body has an entry for each wearer.
    void prepare_scene_order(const std::vector<SceneDraw>& draws);
    std::vector<SceneDrawOrder> opaque_order_;
    std::vector<SceneDrawOrder> masked_order_;
    std::vector<SceneBlendOrder> blended_order_;
    double surface_time_ = 0;
#ifdef ME_VITA
    struct WaterPrograms {
        Program vertex, fragment[2];
        SceGxmVertexProgram* vs = nullptr;
        SceGxmFragmentProgram* fs[2]{};
        const SceGxmProgramParameter *matrix = nullptr, *eye = nullptr, *color = nullptr;
        const SceGxmProgramParameter *pan[6]{}, *opacity[2]{};
        unsigned unit[2][5]{};
    } water_;
    bool create_water(LogFn log);
    bool bind_water(const SceneMaterial& material, const float* wvp, const float* delta,
                    const Camera& camera, bool displace);
    struct MotionShader {
        Program program;
        SceGxmVertexProgram* vs = nullptr;
        const SceGxmProgramParameter *matrix=nullptr, *emission=nullptr, *u=nullptr, *v=nullptr;
    } motion_[2];
    bool create_motion(LogFn log);
    void move_surface(MotionUniforms& last, const SurfaceMotion& motion, bool vertex, float emission, const float* wvp, int mover);
    struct DistortionPass {
        Program vertex, add, apply, zero;
        SceGxmVertexProgram* vs=nullptr;
        SceGxmFragmentProgram *accumulate=nullptr, *resolve=nullptr, *clear=nullptr;
        const SceGxmProgramParameter *matrix=nullptr, *uv=nullptr, *scale=nullptr;
        unsigned field=0, scene=0, offsets=0;
        struct Target {
            MemBlock block;
            SceGxmColorSurface color{};
            SceGxmTexture texture{};
        };
        struct Bank {
            Target opaque, sum;
            MemBlock fields;
            FieldUploads uploads;
        } bank[2];
        DistortionBanks use;
        unsigned active = 0;
        SceGxmRenderTarget* target=nullptr;
        std::vector<SceneBlendOrder> draws;
        bool attempted=false;
    } bend_;
    bool surface_visible(size_t index, int mover, const float* wvp);
    bool create_distortion();
    bool create_distortion_bank(DistortionPass::Bank& bank);
    void release_distortion_bank(DistortionPass::Bank& bank);
    void draw_distortion(const std::vector<SceneDraw>& draws, const Camera& camera, const float* wvp, SceGxmCullMode front, bool wide);
    void release_surfaces();
#endif

    MemBlock ui_mem_;
    SceGxmTexture font_texture_{};
    void* font_data_ = nullptr;
    void* clear_vertices_ = nullptr;
    void* upscale_vertices_ = nullptr;
    void* ui_vertices_[2] = {nullptr, nullptr};
    uint16_t* ui_indices_ = nullptr;
    uint16_t* clear_indices_ = nullptr;
    int ui_frame_ = 0;
    int draw_calls_ = 0;
    bool gxm_initialized_ = false;
    bool shutdown_done_ = false;
#ifdef ME_VITA
    std::unique_ptr<MeLoadingFilm> loading_film_;  // goes on until the first picture of this renderer
    void end_loading_film();
#else
    void end_loading_film() {}
#endif

};

}  // namespace vita
}  // namespace amr
