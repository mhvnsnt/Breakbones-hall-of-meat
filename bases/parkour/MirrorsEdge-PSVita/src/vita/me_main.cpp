#include "core/vfs.h"
#include <algorithm>
#include <optional>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <exception>
#include <malloc.h>
#include <memory>
#include <string>
#include <utility>

#include <psp2/apputil.h>
#include <psp2/appmgr.h>
#include <psp2/ctrl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/power.h>
#include <psp2/system_param.h>

#include "core/cache_hash.h"
#include "core/ai_arrival.h"
#include "core/actor_collision.h"
#include "core/component_time.h"
#include "core/face_anim.h"
#include "core/pose_blocks.h"
#include "core/kismet.h"
#include "core/matinee.h"
#include "core/crowd.h"
#include "core/me_decal_marks.h"
#include "core/me_hud_sparks.h"
#include "core/live_camera.h"
#include "core/me_navigation.h"
#include "core/movement.h"
#include "core/mover_push.h"
#include "core/natives_engine.h"
#include "core/me_parkour.h"
#include "core/animtree.h"
#include "core/audio_runtime.h"
#include "core/body_blob.h"
#include "core/card_writer.h"
#include "core/config.h"
#include "core/decode_ahead.h"
#include "core/exit_step.h"
#include "core/field_row.h"
#include "core/me_films.h"
#include "core/me_hud.h"
#include "core/me_texts.h"
#include "core/me_menus.h"
#include "core/me_title.h"
#include "core/ui/shelf.h"
#include "core/ui/ui.h"
#include "core/me_post.h"
#include "core/me_runtime.h"
#include "core/me_save.h"
#include "collision_revision.h"
#include "core/me_sp01.h"
#include "core/me_ragdoll.h"
#include "core/particle_life.h"
#include "core/particle_look.h"
#include "core/template_copy.h"
#include "core/me_world.h"
#include "core/scene_binding.h"
#include "core/thread_layout.h"
#include "core/vita_paths.h"
#include "vita/decal.h"
#include "vita/me_audio_bridge.h"
#include "vita/me_chapter_build.h"
#include "vita/me_chapter_mount.h"
#include "vita/me_chapter_table.h"
#include "vita/me_film_gxm.h"
#include "vita/me_hud_gxm.h"
#include "vita/me_menu_draw.h"
#include "vita/me_menu_start.h"
#include "vita/menu_pictures.h"
#include "vita/screen_picture.h"
#include "vita/me_pad_replay.h"
#include "core/engine_clock.h"
#include "vita/probes.h"
#ifdef ME_AUTO_PLAYER
#include "automation/vita_route.h"
#endif
#include "vita/me_sp01_vita.h"
#include "vita/render.h"
#include "vita/scene_texture_stream.h"
#include "vita/texture_pack.h"
#include "vita/level_pack.h"
#include "vita/level_resident.h"
#include "vita/lock_waits.h"
#include "vita/scene_prefetch.h"
#include "vita/frame_pipeline.h"
#include "vita/frame_probe.h"
#include "vita/gpu_scenes.h"
#include "vita/gpu_small.h"
#include "vita/heap_log.h"
#include "automation/device_record.h"
#include "vita/scene_app.h"
#include "vita/me_title_city.h"
#include "core/test_switch.h"
#include "vita/scene_file.h"

extern "C" {
unsigned int _newlib_heap_size_user = AMR_VITA_HEAP_MIB * 1024u * 1024u;
unsigned int sceUserMainThreadStackSize = 1024u * 1024u;
}

namespace {
#if ME_TRIAL
const char* profile_dir = AMR_VITA_DATA_ROOT "/trial-save";
#else
const char* profile_dir = amr::kMeVitaSaveDir;
#endif
constexpr const char* root = AMR_VITA_DATA_ROOT;
amr::vfs::BootFlags flags;
constexpr const char* film_folder = AMR_VITA_DATA_ROOT "/films";
const char* menu_pack = AMR_VITA_DATA_ROOT "/menus.meup";

bool find_menu_pack() {
    amr::ui::PicturePack pack;
    std::string why;
    return pack.open(menu_pack, &why);
}
constexpr const char* title_city = AMR_VITA_DATA_ROOT "/menus/city/TdMainMenu";  // the map behind the menu
FILE* scene_log = nullptr;
bool log_inline = false;  // write the log on the thread that prints, as before
bool log_wait = false;    // hunt for a crash: each line is on the card before the game goes on
constexpr const char* route_save_dir = AMR_VITA_DATA_ROOT "/route-save";
amr::vita::FrameProbe frame_probe;
std::string frame_probe_path;
amr::vita::GpuFrames gpu_frames;  // gpu_measure.flag
bool gpu_empty_scene = false;
amr::vita::DeviceRecord device_record;
struct Experiments {
    bool path_slow;
    bool teleport_full;
    bool fall_frame;
    bool edge_evade;
    bool scene_blocks;
    bool gc_full, gc_check;
    bool tick_all, skin_copy, prop_full, serial_lanes, hold_first_slow, snapshot_serial, early_snapshot, pad_late, split_skin, serial_list, stream_fixed, stream_wait_flat, audio_low, full_meshes, cores;
    bool arm_333;
    int pmu;
} experiments{};

// Request the maximum application clocks. ScePower rejects a 222 MHz GPU
// crossbar (rc -2144665600, left at 111); 166 is the highest accepted step.
// Restore the previous settings before idling, including on setup failures.
struct SceneClocks {
    struct Clock {
        const char* name;
        int (*get)();
        int (*set)(int);
        int target, original;
    };
    Clock clocks[4] = {
        {"arm", scePowerGetArmClockFrequency, scePowerSetArmClockFrequency, 444, 0},
        {"bus", scePowerGetBusClockFrequency, scePowerSetBusClockFrequency, 222, 0},
        {"gpu", scePowerGetGpuClockFrequency, scePowerSetGpuClockFrequency, 222, 0},
        {"xbar", scePowerGetGpuXbarClockFrequency, scePowerSetGpuXbarClockFrequency, 166, 0},
    };
    FILE* file;
    explicit SceneClocks(FILE* f) : file(f) {
        // A tick that waits on memory hardly slows down with the processor.
        if (experiments.arm_333) clocks[0].target = 333;
        for (auto& c : clocks) c.original = c.get();
        for (auto& c : clocks) {
            const bool lower = experiments.arm_333 && c.original > c.target;
            const int rc = c.original > 0 && (c.original < c.target || lower) ? c.set(c.target) : 0;
            std::fprintf(file, "clock %s before %d target %d rc %d actual %d MHz\n",
                         c.name, c.original, c.target, rc, c.get());
        }
    }
    ~SceneClocks() {
        for (auto& c : clocks) {
            const int rc = c.original > 0 && c.get() != c.original ? c.set(c.original) : 0;
            std::fprintf(file, "clock %s restore rc %d actual %d MHz\n", c.name, rc, c.get());
        }
    }
};

void report(FILE* file, const char* line) {
    SceKernelFreeMemorySizeInfo mem{};
    mem.size = sizeof mem;
    const int rc = sceKernelGetFreeMemorySize(&mem);
    const auto heap = mallinfo();
    std::fprintf(file, "%s\nmemory rc=%d user_free=%d cdram_free=%d phycont_free=%d "
                       "heap_used=%u heap_free=%u arena=%u\n",
                 line, rc, mem.size_user, mem.size_cdram, mem.size_phycont,
                 unsigned(heap.uordblks), unsigned(heap.fordblks), unsigned(heap.arena));
    // Printed between two stages, and before the program ends: on the card before it goes on.
    if (log_inline) std::fflush(file);
    else amr::finish_card_log(file, 5000);
}

void report(FILE* file, const std::string& line) { report(file, line.c_str()); }

// The next screen shows it once.
std::string save_error;
template<class Hud>
void show_save_error(Hud& hud) {
    if (!save_error.empty()) hud.notify_save_failed(6000, std::exchange(save_error, {}));
}

// A language that is not on the card never stops the start: core/me_language.h has the order.
void start_language(FILE* file, amr::MeProfile& profile) {
    SceAppUtilInitParam init{};
    SceAppUtilBootParam boot{};
    int console = -1;
    sceAppUtilInit(&init, &boot);  // again is an error that changes nothing
    if (sceAppUtilSystemParamGetInt(SCE_SYSTEM_PARAM_ID_LANG, &console) < 0) console = -1;
    const auto start = amr::me_language_start(root, profile.chosen_language, console);
    profile.language = start.language;
    std::string line;
    for (const auto language : start.card) line += std::string(" ") + amr::me_language_code(language);
    std::fprintf(file, "language=%s console=%d chosen=%s card=%s\n", amr::me_language_code(profile.language), console,
                 profile.chosen_language.c_str(), line.c_str());
}

// Before the game is left: the last checkpoint is in the file, or the player is told.
void finish_saves(FILE* file) {
    const bool done = amr::finish_me_profile_saves(amr::kMeSaveLimitMs);
    for (amr::MeProfileReceipt saved; amr::take_me_profile_receipt(saved);) {
        std::fprintf(file, "%s\n", amr::describe(saved).c_str());
        save_error = saved.ok ? "" : saved.error;
    }
    if (!done) save_error = "the card does not answer";
    if (!save_error.empty()) report(file, "profile save failed: " + save_error);
}

#ifdef ME_AUTO_PLAYER
constexpr const char* route_done_path = AMR_VITA_DATA_ROOT "/flight.done";
FILE* exit_log = nullptr;
uint64_t exit_start = 0;
void log_exit_step(const char* name) {
    std::fprintf(exit_log, "exit_step at_ms=%.1f %s\n", (sceKernelGetProcessTimeWide() - exit_start) / 1000., name);
    std::fflush(exit_log);
}
#endif

void render_log(const char* line) {
    // Keep per-frame samples buffered, and sample memory at stage boundaries.
    if (!std::strncmp(line, "render totals:", 14) || !std::strncmp(line, "scene view ", 11))
        report(scene_log, line);
    else {
        std::fprintf(scene_log, "%s\n", line);
        if (!std::strncmp(line, "characters_ms=", 14) || !std::strncmp(line, "SP00 live frame ", 16) ||
            !std::strncmp(line, "SP01 live frame ", 16) || !std::strncmp(line, "SP01 live checkpoint ", 21) ||
            !std::strncmp(line, "SP00 live challenge ", 20) || std::strstr(line, "failed"))
            std::fflush(scene_log);
        // It may be the last line.
        if (!log_inline && (log_wait || std::strstr(line, "failed"))) amr::finish_card_log(scene_log, 1000);
    }
}

bool read_views(FILE* file, amr::vita::SceneAppOptions& options) {
    FILE* views = amr::vfs::open_stdio(options.scene_path + ".views");
    if (!views) {
        report(file, "missing SP00 qualification views");
        return false;
    }
    char line[192];
    while (std::fgets(line, sizeof line, views)) {
        amr::vita::ScenePose pose;
        if (!amr::vita::parse_scene_pose(line, pose) || options.views.size() >= 16) {
            std::fclose(views);
            report(file, "invalid SP00 qualification views");
            return false;
        }
        options.views.push_back(pose);
    }
    const bool valid = !std::ferror(views) && !options.views.empty();
    std::fclose(views);
    return valid;
}

using amr::vita::ChapterMount;

// The levels that only Kismet or a streaming volume brings (docs/engine/format-live-level-sets.md). A chapter that has such
// levels stops at the first one without its table, <chapter>/chapter.tsv. A chapter without the file needs none.
// Then whether the chapter belongs to this program (docs/engine/platform-chapter-of-another-build.md). The prologue comes with the
// program, and its cook does not renew its index. Returns the folders that the player has to install again.
std::vector<std::string> read_chapters(FILE* file, std::vector<amr::MeChapter>& chapters) {
    std::vector<std::string> refused;
    const bool any_build = flags.has("any_build.flag");
    chapters.erase(std::remove_if(chapters.begin(), chapters.end(), [&](amr::MeChapter chapter) {
        const std::string id = amr::me_chapter_id(chapter), name = amr::NameTable::lower(id), folder = std::string(root) + "/" + name;
        std::string why;
        try {
            ChapterMount mounted(root, chapter);
            bool table = false;
            const auto& spec = amr::describe_chapter(folder, id, table);
            if (table) report(file, "chapter table: " + id + " level sets=" + std::to_string(spec.provider_count()));
            if (chapter == amr::MeChapter::SP01) return false;
            const auto start = sceKernelGetProcessTimeWide();
            why = amr::chapter_build_problem(spec, folder);
            if (why.empty() || any_build) {
                report(file, "chapter build: " + id + (why.empty() ? " ok" : " played all the same, any_build.flag: " + why) + " us=" +
                                 std::to_string(sceKernelGetProcessTimeWide() - start));
                return false;
            }
        } catch (const std::exception& e) {
            why = std::string("chapter table: ") + e.what();
        }
        report(file, "chapter refused, " + id + " is not offered: " + why);
        refused.push_back(name);
        return true;
    }), chapters.end());
    return refused;
}

bool has_chapter(const std::vector<amr::MeChapter>& chapters, amr::MeChapter chapter) {
    return std::find(chapters.begin(), chapters.end(), chapter) != chapters.end();
}

amr::MeHudAction run_title_screen(FILE* file, amr::MeProfile& profile, const std::vector<amr::MeChapter>& chapters,
                                  amr::MeChapter& chosen_chapter, amr::vita::LoadingFrame& loading,
                                  const std::string& missing = {},  // not empty: a message that names this folder
                                  amr::MeText why = amr::MeText::NoVoices) {
    scene_log = file;
    if (!amr::vita::set_scene_sampling_mode(render_log)) {
        scene_log = nullptr;
        return amr::MeHudAction::None;
    }
    amr::vita::Renderer renderer;
    renderer.set_presentation(true, 3, 1u);
    if (!renderer.init(960, 544, render_log, &loading)) {  // the frame of a load that does not come ends here, with its film
        report(file, "Title renderer init failed: " + std::string(renderer.error()));
        scene_log = nullptr;
        return amr::MeHudAction::None;
    }
    amr::vita::MeHudGxm hud_stream;
    if (!hud_stream.init(renderer)) {
        report(file, "Title HUD init failed");
        renderer.shutdown();
        scene_log = nullptr;
        return amr::MeHudAction::None;
    }
    amr::ConfigDb empty_db;
    amr::MeHud hud(empty_db, profile.language);
    hud.set_languages(amr::me_languages_on_card(root));
    hud.bind_profile(&profile, profile_dir);
    if (missing.empty()) show_save_error(hud);
    const bool prologue = has_chapter(chapters, amr::MeChapter::SP01);
    if (missing.empty()) {
        hud.saved_title(prologue, {chapters.begin() + prologue, chapters.end()});
    }
    else hud.message(why, missing);
    hud_stream.stage(hud);
    renderer.wait_previous_frame();
    hud_stream.flush();
    renderer.me_hud = &hud_stream;
    report(file, "Title screen ready textured=" + std::to_string(int(hud_stream.textured_ui())) +
                 " batches=" + std::to_string(hud_stream.batch_count()) +
                 " sp01=" + std::to_string(int(prologue)) +
                 (hud_stream.ui_error().empty() ? "" : (" err=" + hud_stream.ui_error())));

    // The button that asked for the chapter is still down: it must not close the message.
    uint32_t previous_buttons = missing.empty() ? 0 : ~0u;
    uint32_t previous_stick = 0;
    uint64_t last_us = sceKernelGetProcessTimeWide();
    double hud_ms = 0.0;
    amr::MeHudAction chosen = amr::MeHudAction::None;
    while (true) {
        SceCtrlData pad{};
        if (sceCtrlPeekBufferPositive(0, &pad, 1) <= 0) {
            pad.buttons = previous_buttons;
            pad.lx = pad.ly = pad.rx = pad.ry = 128;
        }
        if ((pad.buttons & SCE_CTRL_START) && (pad.buttons & SCE_CTRL_SELECT)) {
            report(file, "Title screen: START+SELECT exit");
            chosen = amr::MeHudAction::None;
            break;
        }
        const uint32_t pressed = pad.buttons & ~previous_buttons;
        previous_buttons = pad.buttons;
        uint32_t stick = 0;
        if (pad.ly < 48) stick |= SCE_CTRL_UP;
        else if (pad.ly > 208) stick |= SCE_CTRL_DOWN;
        if (pad.lx < 48) stick |= SCE_CTRL_LEFT;
        else if (pad.lx > 208) stick |= SCE_CTRL_RIGHT;
        const uint32_t nav = pressed | (stick & ~previous_stick);
        previous_stick = stick;

        amr::MeHudAction action = amr::MeHudAction::None;
        if (pressed & SCE_CTRL_CROSS) action = hud.press(amr::MeHudKey::Cross);
        else if (pressed & SCE_CTRL_CIRCLE) action = hud.press(amr::MeHudKey::Circle);
        else if (nav & SCE_CTRL_UP) action = hud.press(amr::MeHudKey::Up);
        else if (nav & SCE_CTRL_DOWN) action = hud.press(amr::MeHudKey::Down);
        else if (nav & SCE_CTRL_LEFT) action = hud.press(amr::MeHudKey::Left);
        else if (nav & SCE_CTRL_RIGHT) action = hud.press(amr::MeHudKey::Right);
        if (action == amr::MeHudAction::Continue || action == amr::MeHudAction::StartSP00 ||
            action == amr::MeHudAction::StartSP01 || action == amr::MeHudAction::StartChapter ||
            action == amr::MeHudAction::QuitToMenu) {
            chosen = action;
            if (action == amr::MeHudAction::StartChapter) chosen_chapter = hud.chosen_chapter();
            report(file, "Title screen selected action=" + std::to_string(int(chosen)));
            break;
        }

        const uint64_t now = sceKernelGetProcessTimeWide();
        const double elapsed_ms = double(now - last_us) / 1000.0;
        const double dt_ms = elapsed_ms < 100.0 ? elapsed_ms : 100.0;
        last_us = now;
        hud_ms += dt_ms;
        const auto elapsed = uint32_t(hud_ms);
        hud_ms -= elapsed;
        hud.tick(elapsed);

        hud_stream.stage(hud);
        renderer.wait_previous_frame();
        hud_stream.flush();
        renderer.present_me_hud_frame();
    }
    renderer.wait_previous_frame();
    if (chosen != amr::MeHudAction::None && missing.empty())
        renderer.show_loading(loading, amr::me_loading_banner(profile.language));
    renderer.me_hud = nullptr;
    hud_stream.shutdown();
    renderer.shutdown();
    scene_log = nullptr;
    return chosen;
}

void log_phase(FILE* file, const char* key, uint64_t start) {
    std::fprintf(file, "%s=%.3f\n", key, double(sceKernelGetProcessTimeWide() - start) / 1000.);
}

void film_log(const char* text) {
    if (scene_log) report(scene_log, text);
}

// The films over the whole screen, for the title and for the way into a chapter.
class FilmShow {
public:
    explicit FilmShow(amr::MeHudLanguage language)
        : language_(language), films(film_folder, amr::me_language_code(language), &screen_) {
        films.log = [](const std::string& line) { film_log(line.c_str()); };
    }
    void language(amr::MeHudLanguage next) {
        if (next == language_) return;
        language_ = next;
        films = amr::MeFilms(film_folder, amr::me_language_code(next), &screen_);
        films.log = [](const std::string& line) { film_log(line.c_str()); };
    }
    void attach(amr::vita::Renderer& renderer) { screen_.attach(renderer_ = &renderer); }
    // Before the renderer goes: the film ends, and all that it took comes back.
    void detach() {
        if (!renderer_) return;
        films.stop();
        frame(false);
        screen_.attach(nullptr);
        renderer_ = nullptr;
    }
    // Once a frame, after the step of the films and after Renderer::wait_previous_frame. False: no film plays.
    bool frame() { return frame(films.playing()); }

private:
    bool frame(bool on) {
        if (!on) {
            if (lines_) renderer_->me_hud = nullptr;
            renderer_->me_film = nullptr;
            lines_.reset(), hud_.reset();
            return false;
        }
        if (!hud_) {
            hud_ = std::make_unique<amr::MeHud>(films.texts(), language_);
            hud_->set_reticle(amr::MeHudState::Reticle::Off);
            lines_ = std::make_unique<amr::vita::MeHudGxm>();
            shown_.clear();
            if (!lines_->init(*renderer_)) lines_.reset();  // the film plays without its texts
            else renderer_->me_hud = lines_.get();
        }
        screen_.flush();
        renderer_->me_film = &screen_;
        const auto* line = films.line();
        if (const std::string key = line ? line->key : ""; lines_ && key != shown_) {
            hud_->stop_subtitles();
            if (line) hud_->caption(key, line->to - line->from + 1);
            shown_ = key;
        }
        if (lines_) lines_->stage(*hud_), lines_->flush();
        return true;
    }

    amr::MeHudLanguage language_;
    amr::vita::Renderer* renderer_ = nullptr;
    amr::vita::MeFilmGxm screen_{film_log};
    std::unique_ptr<amr::MeHud> hud_;
    std::unique_ptr<amr::vita::MeHudGxm> lines_;
    std::string shown_;

public:
    amr::MeFilms films;
};

// The film of the start and the one before a chapter: the place that was left is gone and the next one is not there yet.
// `over`: the words of the game's script for a film of the story.
void show_film(FILE* file, FilmShow& show, const std::string& name, amr::vita::LoadingFrame& loading, const char* word, const amr::LoadingWords& over = {},
               const char* language = "") {
    if (!show.films.installed(name)) {
        report(file, "film " + name + ": not installed, the game goes on without it");
        return;
    }
    scene_log = file;
    amr::vita::Renderer renderer;
    renderer.set_presentation(true, 3, 1u);
    if (renderer.init(960, 544, render_log, &loading)) {
        show.attach(renderer);
        amr::vita::MeUiGxm words;
        bool written = !over;
        if (over) words.set_language(language), words.stage(over, {});
        if (show.films.play(name, false)) {
            amr::MeLivePad<SceCtrlData> input;
            while (show.films.playing()) {
                SceCtrlData buttons{};
                input.poll(buttons, [](SceCtrlData* history, int count) { return sceCtrlPeekBufferPositive(0, history, count); });
                sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
                show.films.released(input.released);
                show.films.step(0.f);
                renderer.wait_previous_frame();
                if (!std::exchange(written, true)) {
                    if (words.init(renderer, menu_pack) && words.flush()) renderer.me_ui = &words;
                    else report(file, "film " + name + ": without its words, " + words.error());
                }
                if (show.frame()) renderer.present_me_hud_frame();
            }
            report(file, "film " + name + ": over");
        }
        renderer.wait_previous_frame();
        renderer.me_ui = nullptr;
        words.close();
        show.detach();
        renderer.show_loading(loading, word);
    } else {
        report(file, "film " + name + ": " + std::string(renderer.error()));
    }
    renderer.shutdown();
    // The driver's close log still includes this renderer. Only the loading
    // frame may be handed to the next scene after shutdown.
    report(file, "film renderer released");
    scene_log = nullptr;
}

// The one sound output of the program: from the title to the last chapter. Each world brings its mixer and its bank.
amr::vita::MeAudioBridge sound;
struct SoundOfWorld {  // stands after the world: it goes first
    ~SoundOfWorld() { sound.leave_world(); }
};
const std::string menus_audio = std::string(root) + "/menus/audio";

void log_sound(FILE* file, const char* name) {
    const auto out = sound.stats().output;
    report(file, std::string(name) + " audio played=" + std::to_string(out.frames_played) +
                 " nonzero_grains=" + std::to_string(out.nonzero_grains) +
                 " dropped=" + std::to_string(out.frames_dropped) +
                 " underruns=" + std::to_string(out.underruns) +
                 " errors=" + std::to_string(out.output_errors));
}

// No session or renderer state crosses to this worker. Its destructor joins
// before the captured buffers die, including on an aborted boot or replay.
struct GeometryRead {
    amr::vita::ScenePrefetch geometry;
    std::string error;
    size_t spare = 0;
    bool prepared = false, scene_only = false;
    std::unique_ptr<amr::vita::FramePipeline> worker;

    void start(FILE* file, const std::string& path, bool startup, bool after_teardown = false) try {
        if (worker) {
            if (!scene_only || (!after_teardown && worker->busy())) return;
            // Join stage one before reading its result or checking the heap
            // for the sidecar. Only teardown may wait for an unfinished read.
            worker->wait();
            if (!prepared) {
                worker.reset();
                scene_only = false;
                if (error.empty()) error = "scene read failed";
                return;
            }
        }
        if (!worker && !error.empty()) return;
        uint64_t vsc{}, vsl{};
        SceKernelFreeMemorySizeInfo mem{};
        mem.size = sizeof mem;
        if (sceKernelGetFreeMemorySize(&mem) < 0 ||
            !amr::vfs::stat_size(path,&vsc) ||
            !amr::vfs::stat_size(path + ".vsl",&vsl)) return;
        const auto used = size_t(mallinfo().uordblks);
        spare = used < _newlib_heap_size_user ? _newlib_heap_size_user - used : 0;
        using amr::vita::ScenePrefetch;
        const bool resume_lods = worker != nullptr;
        // A kernel block is only for a read without a live renderer.
        const auto fallback = startup || after_teardown ? amr::vita::SceneFallback::Block
                                                        : amr::vita::SceneFallback::None;
        const bool whole = startup
            ? ScenePrefetch::fits_startup(spare, mem.size_user, vsc, vsl)
            : ScenePrefetch::fits_live(spare, mem.size_user, vsc, vsl);
        const bool fits = resume_lods
            ? ScenePrefetch::fits_stage(spare, mem.size_user, vsl, true)
            : whole || (!startup && !after_teardown &&
                        ScenePrefetch::fits_stage(spare, mem.size_user, vsc, false));
        std::fprintf(file, "geometry_prefetch path=%s start=%d lod_only=%d heap_spare=%u user_free=%u\n",
                     path.c_str(), int(fits), int(resume_lods), unsigned(spare), unsigned(mem.size_user));
        if (!fits) return;
        if (resume_lods) {
            scene_only = false;
            worker->submit([this, fallback] { prepared = geometry.finish_lods(error, fallback); });
        } else {
            worker = std::make_unique<amr::vita::FramePipeline>(true, amr::ThreadRole::GeometryRead);
            scene_only = !whole;
            worker->submit([this, path, whole, fallback] {
                prepared = whole ? geometry.prepare(path, error, fallback)
                                 : geometry.prepare_scene(path, error, fallback);
            });
        }
    } catch (const std::exception& e) {
        worker.reset();
        scene_only = prepared = false;
        error = e.what();
    }

    amr::vita::ScenePrefetch* join(FILE* file, const char* phase, const std::string& path) {
        const auto begin = sceKernelGetProcessTimeWide();
        if (worker) {
            try {
                worker->wait();
            } catch (const std::exception& e) {
                error = e.what();
            }
            worker.reset();
        }
        prepared = prepared && geometry.bindings(path);
        const double vsc_ms = geometry.vsc_ms, vsl_ms = geometry.vsl_ms;
        if (!prepared) geometry = {};
        std::fprintf(file, "%s_geometry ready=%d heap_spare=%u vsc_ms=%.3f vsl_ms=%.3f join_ms=%.3f error=%s\n",
                     phase, int(prepared), unsigned(spare), vsc_ms, vsl_ms,
                     (sceKernelGetProcessTimeWide() - begin) / 1000., error.c_str());
        error.clear();
        scene_only = false;
        return prepared ? &geometry : nullptr;
    }
};

// The title and the main menu of the player's packages: the map TdMainMenu runs, its scenes give the order.
// An empty order leaves the program. False: they cannot start, the caller shows ours.
bool run_real_title(FILE* file, amr::MeProfile& profile, amr::vita::LoadingFrame& loading, amr::MeMenuOrder& order, FilmShow& show) {
    SceneClocks clocks(file);
    scene_log = file;
    const char* word = amr::me_loading_banner(profile.language);
    std::unique_ptr<amr::vita::Renderer> renderer;
    std::unique_ptr<amr::vita::TitleCity> city;
    const auto title_language = profile.language;
    amr::vita::MenuDraw draw(menu_pack, amr::me_language_code(title_language));
    const auto leave = [&](const std::string& why) {
        if (!why.empty()) report(file, "Real title failed, our old menus from now on: " + why);
        scene_log = nullptr;
        return why.empty();
    };
    const auto plain = [&] {  // without a scene behind the menu
        renderer = std::make_unique<amr::vita::Renderer>();
        renderer->set_presentation(true, 3, 1u);
        return renderer->init(960, 544, render_log, &loading);
    };
    const auto city_memory = [&](const char* when) {
        const auto heap = mallinfo();
        report(file, std::string("play_heap title_city=") + when + " uordblks=" + std::to_string(heap.uordblks) +
                     " arena=" + std::to_string(heap.arena));
    };
    // The plain ground takes the place of the city; the previous frame has retired.
    const auto drop_city = [&](const std::string& why) {
        draw.stage(nullptr, 0.f);  // forgets its refusal
        draw.close(*renderer);
        renderer->show_loading(loading, word);
        show.detach();
        renderer.reset();
        city.reset();
        city_memory(("off (" + why + ")").c_str());
        if (!plain()) return false;
        show.attach(*renderer);
        return true;
    };
    if (!amr::vita::set_scene_sampling_mode(render_log)) return leave("sampling");
    report(file, "real title before renderer");
    if (!plain()) return leave(renderer->error());
    renderer->show_loading(loading, word);
    // The loading frame took a picture of that renderer: it cannot go on. The next one adopts the frame and ends its film.
    const auto begin_plain = [&] {
        show.detach();
        renderer.reset();
        if (!plain()) throw std::runtime_error(renderer->error());
        show.attach(*renderer);
    };
    std::string why;
    bool with_city = false;
    try {
        const auto begin = sceKernelGetProcessTimeWide();
        const bool city_enabled = !flags.has("no_city.flag");
        const auto path = std::string(title_city) + ".vsc";
        GeometryRead city_read;
        amr::MeTitle title(root, amr::me_menu_paths(root, amr::me_language_code(profile.language)),
                           amr::me_language_code(profile.language), file, [&] {
                               if (city_enabled) city_read.start(file, path, true);
                           });
        const SoundOfWorld turn;
        show.films.settings(title.runtime().config);
        show.attach(*renderer);
        // Without its bank the title is silent, as before.
        sound.set_heard(nullptr);
        const bool heard = sound.init(menus_audio);
        title.start(&profile, profile_dir);
        if (!heard || !sound.bind() || !sound.start_live_output()) {
            const auto* mix = amr::audio_instance();
            report(file, "Real title without sound: " + (mix ? mix->error() : std::to_string(sound.stats().output.open_error)));
        }
        title.menus().runtime().resize(960.f, 544.f);
        log_phase(file, "real_title_ms", begin);
        const auto heap = mallinfo();
        report(file, "Real title heap=" + std::to_string(heap.uordblks));
        if (!city_enabled) report(file, "title city: switched off"), begin_plain();
        else {
            const auto city_begin = sceKernelGetProcessTimeWide();
            city_memory("before");
            with_city = true;
            city = std::make_unique<amr::vita::TitleCity>();
            std::string reason;
            auto* geometry = city_read.join(file, "title", path);
            if (!city->read(title_city, title.runtime().linker, reason, geometry)) {
                city.reset();
                city_memory(("off (" + reason + ")").c_str());
                begin_plain();
            } else {
                show.detach();
                renderer = std::make_unique<amr::vita::Renderer>();
                if (city->open(*renderer, loading, render_log, reason)) show.attach(*renderer), city_memory("open");
                else if (!drop_city(reason)) throw std::runtime_error(renderer->error());
            }
            log_phase(file, "title_city_ms", city_begin);
        }
        amr::MeLivePad<SceCtrlData> input;
        uint64_t last = sceKernelGetProcessTimeWide();
        while (!order) {
            SceCtrlData buttons{};
            input.poll(buttons, [](SceCtrlData* history, int count) { return sceCtrlPeekBufferPositive(0, history, count); });
            const auto now = sceKernelGetProcessTimeWide();
            amr::MeMenuPad pad;
            pad.buttons = input.last.buttons | input.pressed;
            pad.lx = (int(input.last.lx) - 128) / 128.f;
            pad.ly = (128 - int(input.last.ly)) / 128.f;
            const float elapsed = float(now - last) / 1e6f;
            pad.dt = elapsed < .1f ? elapsed : .1f;
            last = now;
            order = title.frame(pad);
            // Localized packages belong to this world. Rebuild after the panel closes.
            if (!order && profile.language != title_language && amr::me_vita_settings && !amr::me_vita_settings->open) {
                order.go = amr::MeMenuOrder::Go::MainMenu;
                break;
            }
            title.menus().give_back();
            for (const auto& note : title.menus().take_notes()) {
                std::fprintf(file, "title menu %s heap_used=%u\n", note.c_str(), unsigned(mallinfo().uordblks));
                if (amr::vita::menu_pictures) amr::vita::menu_pictures->hear(note, now);
            }
            // A film covers the menus and the city: the menus give their memory back while it plays.
            const bool film = show.films.playing();
            draw.stage(order || film ? nullptr : &title.menus().runtime(), float(now / 1000 % 3600000) / 1000.f);
            renderer->wait_previous_frame();
            renderer->set_present_interval(amr::me_present_interval(profile.perf_mode));
            if (amr::vita::menu_pictures) {
                if (const auto name = amr::vita::menu_pictures->take(now); !name.empty()) {
                    const char* failed = amr::vita::write_screen_picture((std::string(root) + "/" + name).c_str());
                    std::fprintf(file, "menu picture %s: %s\n", name.c_str(), failed ? failed : "written");
                }
            }
            show.frame();
            if (!draw.flush(*renderer)) {
                if (!city) throw std::runtime_error(draw.error());
                if (!drop_city(draw.error())) throw std::runtime_error(renderer->error());
                continue;  // the next list goes to the new renderer
            }
            if (city && !film) city->draw(*renderer, title);
            else renderer->present_me_hud_frame();
        }
        sound.leave_world();
        log_sound(file, "Real title");
        report(file, "Real title order go=" + std::to_string(int(order.go)) + " chapter=" +
                     amr::me_chapter_id(order.chapter) + " checkpoint=" + order.checkpoint);
    } catch (const amr::VmError& error) {
        why = error.message;
    } catch (const std::exception& error) {
        why = error.what();
    }
    renderer->wait_previous_frame();
    show.detach();
    draw.close(*renderer);
    if (why.empty()) renderer->show_loading(loading, word);
    renderer.reset();
    city.reset();
    if (with_city) city_memory("released");
    return leave(why);
}


// The renderer has stopped and nothing of the next scene is in memory yet.
void log_swap_heap(FILE* file, amr::vita::Sp01VitaSession& session) {
    const auto begin = sceKernelGetProcessTimeWide();
    const auto heap = mallinfo();
    const auto used = size_t(heap.uordblks);
    const auto spare = used < _newlib_heap_size_user ? _newlib_heap_size_user - used : 0;
    const auto largest = amr::vita::largest_heap_block(spare);
    SceKernelFreeMemorySizeInfo mem{};
    mem.size = sizeof mem;
    sceKernelGetFreeMemorySize(&mem);
    std::fprintf(file, "swap_heap uordblks=%u arena=%u spare=%u largest=%u user_free=%u probe_ms=%.3f\n",
                 unsigned(used), unsigned(heap.arena), unsigned(spare), unsigned(largest),
                 unsigned(mem.size_user), (sceKernelGetProcessTimeWide() - begin) / 1000.);
    // What a chapter keeps from zone to zone: every wave played or warmed, and
    // the clips of the resident packages. Growth beyond that is game objects.
    const auto* mix = amr::audio_instance();
    const auto clips = amr::animtree_asset_memory(session.story().scene.world.linker());
    std::fprintf(file, "swap_retained audio=%u clips_decoded=%u clips_packed=%u meshes=%u\n",
                 unsigned(mix ? mix->mixer().encoded_bytes() : 0), unsigned(clips.sequence.decoded_bytes),
                 unsigned(clips.sequence.retained_bytes),
                 unsigned(clips.mesh.decoded_bytes + clips.mesh.retained_bytes));
    std::fflush(file);
}

// The runs of a trial and of a release count every name as a failure (perf_check.py, quick_console.py).
void report_script_errors(FILE* file, const amr::World& world) {
    const auto errors = world.script_errors();
    report(file, "script errors at the end: " + std::to_string(errors.size()));
    for (const auto& text : errors) report(file, "script error: " + text);
}

bool render_story(FILE* file, amr::MeProfile& profile, amr::MeChapter chapter,
                  const std::vector<amr::MeChapter>& chapters,
                  amr::MeHudAction* exit_action, amr::vita::LoadingFrame& loading,
                  bool resume, amr::vita::MePadReplay* replay, bool route_boot, amr::MeMenuOrder& order) {
    SceneClocks clocks(file);
    // The prologue starts with a cutscene and has two scenes. The other chapters start at their
    // default checkpoint and have a scene for each zone.
    const bool prologue = chapter == amr::MeChapter::SP01;
    amr::vita::Sp01VitaSession session(&sound);
    amr::vita::Sp01VitaOptions boot;
    boot.root = root;
    boot.chapter = amr::me_chapter_id(chapter);
    boot.heard = device_record.heard();
    boot.strict_scripts = false;
    const auto& spec = *amr::campaign::chapter_for_id(boot.chapter);
    amr::MeChapter following{};
    const auto* next_spec = amr::campaign::chapter_for_map(spec.completion.map);
    const bool automated = replay || route_boot;
    const bool continues = !automated && next_spec && amr::me_chapter_for_id(next_spec->id, following) &&
                           has_chapter(chapters, following);
    boot.continue_to_next = continues;
    const bool checkpoint_replay = replay && !replay->checkpoint().empty();
    // The menus of the PC name the checkpoint; the save keeps the furthest one, which can be another.
    auto checkpoint = checkpoint_replay ? replay->checkpoint() : order ? order.checkpoint : profile.last_checkpoint_name;
    // Its own letters: a chapter ends with "Kates_convoy" where the next map has "kates_convoy".
    if (const auto* known = spec.checkpoint(checkpoint)) checkpoint = known->name;
#ifdef ME_AUTO_PLAYER
    route::Window window;
    std::vector<route::Step> path;
    if (route_boot) {
        std::ifstream input(AMR_VITA_DATA_ROOT "/flight.route");
        path = route::read(input, &window);
        if (path.front().name != spec.default_checkpoint) throw std::runtime_error("invalid route start");
        if (window.frames) {
            checkpoint = window.start;
            if (!spec.checkpoint(checkpoint)) throw std::runtime_error("unknown story checkpoint");
            resume = checkpoint != spec.default_checkpoint;
            report(file, "Flight window " + checkpoint + " frames=" + std::to_string(window.frames));
        }
    }
#endif
    if (checkpoint_replay || resume) boot.audio_checkpoint = checkpoint;
    report(file, "Booting " + spec.title);
    boot.language = amr::me_language_code(profile.language);
    std::string why;
    const auto packages_start = sceKernelGetProcessTimeWide();
    if (!session.boot(boot, why)) {
        report(file, "SP01 boot failed: " + why);
        return false;
    }
    log_phase(file, "boot_packages_ms", packages_start);
    // One line per native function of the PC game that is missing here, when an actor first needs it.
    session.story().scene.world.report_native_gaps([file](const std::string& line) {
        std::fprintf(file, "%s\n", line.c_str());
        std::fflush(file);
    });
#ifdef ME_AUTO_PLAYER
    amr::vita::StreamWatch watch;
    watch.open(AMR_VITA_DATA_ROOT "/flight.watch", file, session);
    std::unique_ptr<amr::vita::VitaRoute> driver;
    if (route_boot) {
        driver = std::make_unique<amr::vita::VitaRoute>(
            path, window.frames ? window.start : path.front().name, window.frames, log_inline);
        driver->observe_actions(session, watch);
    } else if (!watch.markers.empty()) {
        session.story().set_action_observer([&](amr::Object* op, int pin) { watch.action(session, op, pin); });
    }
#endif
    session.story().scene.world.filter_static_ticks(!experiments.tick_all);
    session.characters().cache_prop_bounds(!experiments.prop_full);
    session.characters().skin_layout(experiments.split_skin ? amr::vita::SkinLayout::Split
                                                            : amr::vita::SkinLayout::Lines);
    session.characters().full_meshes(experiments.full_meshes);
    session.audio().mix_below_skin(experiments.audio_low || amr::threads_pinned());
    report(file, "Starting " + spec.persistent + "/" + spec.default_checkpoint);
    const auto start = sceKernelGetProcessTimeWide();
    GeometryRead initial, next;
    const auto startup_path = session.zone_scene_path(0);
    const auto next_path = session.zone_scene_path(2);
    // A prediction only. The session still decides which renderer to commit.
    const auto* restore = (checkpoint_replay || resume) ? spec.checkpoint(checkpoint) : nullptr;
    const int predicted = restore && (!prologue || restore->zone == 2) ? int(restore->zone) : 0;
    // Any chapter with a pack beside its zones keeps its picture from one zone to the next. Without: one scene per zone.
    const std::string pack = session.stage() + "/levels.vlp";
    bool streamed = false;
    if (amr::vfs::exists(pack) &&
        !flags.has("zones.flag")) {
        std::string reason;
        streamed = amr::vita::levels::use_level_pack(pack, session.stage(), spec.persistent,
                                                     spec.zones.size(), reason);
        if (!streamed) report(file, "stream open failed: " + reason + ", using zones");
    }
    if (!streamed) {
        session.story().streaming->set_slice_units(0);
        initial.start(file, session.zone_scene_path(predicted), true);
    }
    if (streamed && flags.has("stream_sync.flag"))
        session.story().streaming->set_slice_units(0);
    std::fprintf(file, "stream_mode pack=%d sliced=%d indexed_gc=%d\n", int(streamed),
                 int(session.story().streaming->sliced()), int(!experiments.gc_full));
    // The options of the address that the menus gave: they are for the game mode.
    if (amr::me_real_menus) session.story().enable_menus(&profile, profile_dir, order.options);
    order = {};
    if (!session.start(why)) {
        report(file, "SP01 start failed: " + why);
        return false;
    }
    if (auto* hud = session.hud()) {
        hud->bind_profile(&profile, profile_dir);
        show_save_error(*hud);
        hud->set_chapter_id(prologue ? "SP01" : spec.id);
        hud->set_resume_only(false);
    }
    // With the menus of the PC, their script sets the group Master of the sounds.
    if (!amr::me_real_menus) session.audio().set_master_volume(profile.audio_volume / 100.0f);
    if (checkpoint_replay) {
        report(file, "SP01 replay checkpoint=" + checkpoint);
        resume = true;
    }
    SceIoStat probe_stat{};
    const bool pt2_probe = prologue && !resume && sceIoGetstat(AMR_VITA_DATA_ROOT "/sp01_z0/pt2_test.flag", &probe_stat) == 0;
    // New games play the authored Edge_Start sequence. Legacy pad tapes
    // and the factory probe were recorded from the post-intro checkpoint.
    const bool play_intro = prologue && (resume ? checkpoint == "Edge_Start" : !replay && !pt2_probe);
    if (!play_intro && !session.advance_to_playable_start(why)) {
        report(file, "SP01 playable start failed: " + why);
        return false;
    }
    if (resume && !play_intro && !session.resume_checkpoint(checkpoint, why)) {
        report(file, "SP01 Continue unavailable: " + why);
        if (checkpoint_replay || route_boot) return false;
        *exit_action = amr::MeHudAction::QuitToMenu;
        return true;
    }
    if (pt2_probe && !session.begin_pt2_probe(why)) {
        report(file, why);
        return false;
    }
    // Resumed stories and the chapters after the prologue already have a camera. Keep the first
    // authored tick and live audio deferred until after scene upload.
    // The first presented view is refreshed after reading the pad.
    auto prime_view = [&] {
        amr::PadSample neutral;
        neutral.dt = 1.f / 60.f;
        if (prologue && !resume && !play_intro && !session.tick_pad(neutral)) {
            report(file, "SP01 first tick failed");
            return false;
        }
        amr::PlayerCameraPOV first_view;
        if (!session.player_view(first_view, why)) {
            report(file, "SP01 first view failed: " + why);
            return false;
        }
        return true;
    };
    bool first_view_pending = session.pending_zone_swap();
    if (!first_view_pending && !prime_view()) return false;
    log_phase(file, "start_ms", start);
    const auto video = amr::me_perf_video_mode(profile.perf_mode);
    amr::vita::SceneAppOptions options;
    options.serial_lanes = experiments.serial_lanes;
    options.hold_first = !experiments.hold_first_slow;
    options.snapshot_serial = experiments.snapshot_serial;
    options.early_snapshot = experiments.early_snapshot;
    options.pad_late = experiments.pad_late;
    options.skin_copy = experiments.skin_copy;
    options.serial_list = experiments.serial_list;
    options.stream_fixed = experiments.stream_fixed;
    options.stream_wait_flat = experiments.stream_wait_flat;
    options.loading_frame = &loading;
    options.me_replay = replay;
#ifdef ME_AUTO_PLAYER
    options.route = driver.get();
#endif
    options.frame_probe = &frame_probe;
    options.gpu_frames = &gpu_frames;
    options.gpu_empty_scene = gpu_empty_scene;
    options.gpu_frames_path = frame_probe_path.empty() ? std::string() : frame_probe_path.substr(0, frame_probe_path.size() - 4) + ".gpu";
    options.device_record = &device_record;
    options.frame_probe_path = frame_probe_path;
    options.scene_path = startup_path;
    options.texture_dir = session.zone_texture_dir(0);
    options.qualification = false;
    options.me_post = &session.post();
    options.me_hud = session.hud();
    options.me_audio = &session.audio();
    options.me_sp01 = &session;
    amr::vita::SceneTextureStream textures;
    if (streamed) {
        options.level_pack = pack;
        options.phy_lights = !flags.has("levels_user.flag");
        options.limit_video = !options.phy_lights ||
            flags.has("levels_phy.flag");
        if (resume || checkpoint_replay) options.restore_started = packages_start;
    } else options.me_textures = &textures;
    if (!streamed && !first_view_pending) {
        options.me_geometry = initial.join(file, "boot", startup_path);
        options.me_prefetch_geometry = [&] { next.start(file, next_path, false); };
        if (!next_path.empty() && next_path != startup_path) {
            const auto dir = session.zone_texture_dir(2);
            if (!dir.empty()) {
                textures.set_next_texture_dir(dir);
                options.me_next_textures = amr::vita::TexturePack::scene_path(next_path);
            }
        }
    }
    options.me_exit_action = exit_action;
    options.me_order = &order;
    options.me_menu_pack = menu_pack;
    options.far_clip = 1000000.f;
    options.render_scale = video.render_scale;
    options.vsync_interval = amr::me_present_interval(profile.perf_mode);
    options.lod.bias = 1.45f;
    options.lod.cull_pixels = 14.0f;
    options.lod.cull_min_distance = 2500.0f;
    options.lod.camera_pos_epsilon = 12.0f;
    options.lod.camera_ang_epsilon = 0.01f;
    options.lod.enabled = true;
    options.lod.index16 = true;
    options.lod.index_cdram = true;
    options.lod.vertex_cdram = false;
    options.presentation.log = amr::vita::PresentationOptions::Log::Cadence;
    options.presentation.sync = amr::vita::PresentationOptions::Sync::Gpu;

    int rc = 0;
    bool swapped = false, scene_ready = false;
    options.me_scene_ready = &scene_ready;
    // Continue then starts from the last saved checkpoint with a fresh heap.
    auto scene_load_failed = [&](const std::string& reason) {
        report(file, "Story scene load failed: " + reason);
        loading.reset();
        *exit_action = amr::MeHudAction::QuitToMenu;
        rc = 1;
    };
    while (true) {
        // A restored checkpoint must commit its renderer and audio before
        // the first frame can publish telemetry to the profile.
        bool zone_swap = session.pending_zone_swap();
        options.me_sp01_zone_swap = &zone_swap;
        if (!zone_swap) {
            if (!amr::me_real_menus && profile.current_chapter != chapter) {
                profile.current_chapter = chapter;
                profile.last_checkpoint_name.clear();
            }
            textures.pack_path = amr::vita::TexturePack::scene_path(options.scene_path);
            scene_log = file;
            scene_ready = false;
            auto run = [&] { return amr::vita::run_scene_app(options, render_log, nullptr); };
            if (swapped) {
                const auto result = amr::vita::run_swapped_scene(scene_ready, why, run);
                rc = result == amr::vita::SceneRun::Finished ? 0 : 1;
                if (result == amr::vita::SceneRun::LoadFailed) {
                    scene_log = nullptr;
                    scene_load_failed(why);
                    break;
                }
            } else {
                rc = run();
            }
            scene_log = nullptr;
        }
        if (rc != 0 || !zone_swap) break;
        if (const auto* destination = session.story().level_completed()) {
            *exit_action = amr::MeHudAction::QuitToMenu;
            if (continues && amr::campaign::chapter_for_map(destination->map) == next_spec) {  // "mall_p" is Mall_p
                profile.current_chapter = following;
                profile.last_checkpoint_name = destination->checkpoint;
                profile.saved_pawn_pos = {};
                // The scripts save at the first checkpoint of the next map, if this run may save.
                if (!amr::me_real_menus && !amr::save_me_profile(profile_dir, profile, why)) {
                    report(file, next_spec->title + " handoff save failed: " + why);
                    save_error = why;
                }
                *exit_action = amr::MeHudAction::StartChapter;
            }
            break;
        }
        const int zone = session.target_zone_index();
        const auto path = session.zone_scene_path(zone);
        // The story packages stay resident across this transition.
        std::fprintf(file, "boot_packages_ms=0.000\n");
        log_swap_heap(file, session);
        const auto swap_start = sceKernelGetProcessTimeWide();
        // Only E0 -> E2 is predicted during live play. Join a speculative
        // read against its actual path before opening any other scene.
        options.me_prefetch_geometry = {};
        if (next.worker && path != next_path) next.join(file, "discard", path);
        const bool late = !streamed && !first_view_pending && (!next.worker || next.scene_only);
        if (late) next.start(file, path, false, true);
        options.me_geometry = (streamed || late) ? nullptr : (first_view_pending ? initial : next).join(file, "swap", path);
        const auto bindings_start = sceKernelGetProcessTimeWide();
        try {
            std::vector<amr::SceneBinding> bindings;
            const auto* cached = options.me_geometry ? options.me_geometry->bindings(path) : nullptr;
            if (!cached && !amr::vita::load_scene_bindings(path, &bindings, &why)) {
                scene_load_failed(why);
                break;
            }
            amr::SceneBindingPlan plan(cached ? *cached : bindings);
            log_phase(file, "swap_bindings_ms", bindings_start);
            if (!session.commit_zone_swap(zone, plan, why)) {
                report(file, "Story zone swap failed: " + why);
                if (resume) *exit_action = amr::MeHudAction::QuitToMenu;
                rc = 1;
                break;
            }
        } catch (const std::bad_alloc&) {
            scene_load_failed("out of memory for the scene bindings");
            break;
        }
        if (late) options.me_geometry = next.join(file, "swap", path);
        const auto& timing = session.swap_timing();
        std::fprintf(file, "swap_validate_ms=%.3f audio_shutdown_ms=%.3f audio_init_ms=%.3f "
                           "audio_register_ms=%.3f audio_bind_ms=%.3f\n",
                     timing.validate_ms, timing.shutdown_ms, timing.init_ms, timing.register_ms, timing.bind_ms);
        if (pt2_probe && !session.finish_pt2_probe(why)) {
            report(file, why);
            rc = 1;
            break;
        }
        if (first_view_pending) {
            if (!prime_view()) {
                rc = 1;
                break;
            }
            first_view_pending = false;
        }
        if (auto* hud = session.hud()) hud->set_chapter_id(prologue ? "SP01B" : spec.id);
        options.scene_path = path;
        options.texture_dir = session.zone_texture_dir(zone);
        options.me_next_textures.clear();
        log_phase(file, "start_ms", swap_start);
        report(file, boot.chapter + " zone swap committed: " + options.scene_path);
        swapped = true;
    }
    report_script_errors(file, session.story().scene.world);
    sound.leave_world();
    log_sound(file, "SP01");
#ifdef ME_AUTO_PLAYER
    if (driver) {
        const bool passed = rc == 0 && driver->passed();
        if (window.frames) report(file, passed ? "Flight window complete" : "Flight window failed");
        else report(file, passed ? "Flight route passed" : "Flight route failed");
        if (const auto line = driver->left_out(); !line.empty()) std::fprintf(file, "%s\n", line.c_str());
        exit_log = file;
        exit_start = sceKernelGetProcessTimeWide();
        amr::exit_step = log_exit_step;
        amr::begin_exit_step("route");
        driver.reset();
        amr::begin_exit_step("zone reads");
        return passed;
    }
#endif
    return rc == 0;
}

bool render_sp00(FILE* file, bool live, amr::MeProfile& profile, amr::MeHudAction* exit_action,
                 amr::vita::LoadingFrame& loading, amr::MeMenuOrder& order, amr::vita::MePadReplay* replay = nullptr, [[maybe_unused]] bool route_boot = false) {
    SceneClocks clocks(file);
    auto log = [file](const std::string& message) { report(file, message); };
    amr::MeRuntime runtime;
    const char* boot_lang = amr::me_language_code(profile.language);
    const auto packages_start = sceKernelGetProcessTimeWide();
    if (!runtime.boot(root, boot_lang, log, live ? amr::MeRuntime::Use::PrepareWorld : amr::MeRuntime::Use::Runtime)) {
        report(file, "SP00 failed");
        return false;
    }
    log_phase(file, "boot_packages_ms", packages_start);
    const auto start = sceKernelGetProcessTimeWide();
    const auto blobs = amr::body_blob_counters();
    report(file, "SP00 amb1=" + std::to_string(blobs.used) + " bodies=" + std::to_string(blobs.bodies) +
                 " misses=" + blobs.misses);
    report(file, "SP00 loaded");
    if (!live && !amr::vfs::exists(AMR_VITA_DATA_ROOT "/sp00/SP00.vsc")) return true;

    amr::MePost post;
    std::string why;
    if (!amr::read_me_post(runtime.linker, "Tutorial_p", post, why)) {
        report(file, why);
        return false;
    }
    amr::vita::SceneAppOptions options;
    options.serial_lanes = experiments.serial_lanes;
    options.hold_first = !experiments.hold_first_slow;
    options.snapshot_serial = experiments.snapshot_serial;
    options.early_snapshot = experiments.early_snapshot;
    options.pad_late = experiments.pad_late;
    options.skin_copy = experiments.skin_copy;
    options.serial_list = experiments.serial_list;
    options.stream_fixed = experiments.stream_fixed;
    options.stream_wait_flat = experiments.stream_wait_flat;
    options.loading_frame = &loading;
    options.me_replay = replay;
    options.frame_probe = &frame_probe;
    options.gpu_frames = &gpu_frames;
    options.gpu_empty_scene = gpu_empty_scene;
    options.gpu_frames_path = frame_probe_path.empty() ? std::string() : frame_probe_path.substr(0, frame_probe_path.size() - 4) + ".gpu";
    options.device_record = &device_record;
    options.frame_probe_path = frame_probe_path;
    options.scene_path = std::string(root) + "/sp00/SP00.vsc";
    options.texture_dir = std::string(root) + "/sp00";
    options.qualification = !live;
    options.me_post = &post;
    options.me_exit_action = exit_action;
    options.me_order = &order;
    options.me_menu_pack = menu_pack;
    options.far_clip = 1000000.f;  // The SP00 sky dome reaches 868k UE units.
    if (live) {
        const auto video = amr::me_perf_video_mode(profile.perf_mode);
        options.render_scale = video.render_scale;
        options.vsync_interval = amr::me_present_interval(profile.perf_mode);
        options.presentation.sync = amr::vita::PresentationOptions::Sync::Gpu;
    } else {
        options.render_scale = 2.f / 3.f;
    }
    options.lod.bias = 1.f;
    if (live) {
        options.lod.camera_pos_epsilon = 12.0f;
        options.lod.camera_ang_epsilon = 0.01f;
    }
    report(file, "SP00 WorldInfo curves, fixed outdoor exposure " + std::to_string(post.low * post.low));
    options.gpu_deferred = !live;
    options.presentation.log = amr::vita::PresentationOptions::Log::Cadence;
    options.lod.enabled = true;
    options.lod.index16 = true;
    options.lod.index_cdram = true;
    options.lod.vertex_cdram = false;
    if (!live && !read_views(file, options)) return false;
    std::unique_ptr<amr::MeWorld> session;
    const SoundOfWorld turn;
    auto& audio = sound;
    audio.set_heard(device_record.heard());
    GeometryRead initial;
    if (live) {
        initial.start(file, options.scene_path, true);
        runtime.vm->set_strict(false);
        session = std::make_unique<amr::MeWorld>(runtime);
        session->world.filter_static_ticks(!experiments.tick_all);
        const auto voices = amr::me_voice_dir(std::string(root) + "/audio", profile.language);
        audio.set_captions(amr::me_language_code(profile.language));
        if (voices.empty() || !audio.init(voices)) {
            report(file, "SP00 audio open failed: " + std::to_string(audio.stats().output.open_error));
            return false;
        }
        if (!session->prepare(std::string(root) + "/sp00/collision", why)) {
            report(file, "SP00 prepare failed: " + why);
            return false;
        }
        audio.mix_below_skin(experiments.audio_low || amr::threads_pinned());
        if (!audio.bind()) {
            auto* mix = amr::audio_instance(*runtime.vm);
            report(file, "SP00 audio bind failed: " + (mix ? mix->error() : std::string("missing mixer")));
            return false;
        }
        options.me_audio = &audio;
        options.me_hud = &session->enable_hud(profile.language);
        options.me_hud->bind_profile(&profile, profile_dir);
        show_save_error(*options.me_hud);
        options.me_hud->set_chapter_id("SP00");
        options.me_hud->set_resume_only(false);
        if (!amr::me_real_menus) audio.set_master_volume(profile.audio_volume / 100.0f);
        report(file, "SP00 audio bound to 48 kHz threaded SceAudio: " + voices);
        report(file, "SP00 live adopted seven levels; package streams released");
        if (amr::me_real_menus) session->enable_menus(&profile, profile_dir, order.options);
        order = {};
        const auto game = session->start();
        if (!game.error.empty() || !game.pawn || !game.player_controller || !game.player_input || !game.player_camera) {
            report(file, "SP00 login failed: " + game.error);
            return false;
        }
        amr::PadSample neutral;
        neutral.dt = 1.f / 60.f;
        session->tick_pad(neutral);
        amr::PlayerCameraPOV view;
        if (!session->player_view(view, why)) {
            report(file, "SP00 first view failed: " + why);
            return false;
        }
        const auto mem = amr::animtree_asset_memory(runtime.linker);
        report(file, "SP00 live animation retained=" + std::to_string(mem.mesh.retained_bytes + mem.sequence.retained_bytes)
                     + " decoded=" + std::to_string(mem.mesh.decoded_bytes + mem.sequence.decoded_bytes));
        options.me_world = session.get();
        options.me_geometry = initial.join(file, "boot", options.scene_path);
    }
#ifdef ME_AUTO_PLAYER
    std::unique_ptr<amr::vita::VitaRoute> driver;
    if (live && route_boot) {
        std::ifstream input(AMR_VITA_DATA_ROOT "/flight.route");
        route::Window window;
        const auto path = route::read(input, &window);
        if (window.frames) throw std::runtime_error("the training has no window");
        driver = std::make_unique<amr::vita::VitaRoute>(path, path.front().name, 0, log_inline);
        driver->observe_actions(*session);
        options.route = driver.get();
    }
#endif
    log_phase(file, "start_ms", start);
    scene_log = file;
    const int rc = amr::vita::run_scene_app(options, render_log, nullptr);
    scene_log = nullptr;
    if (live) {
        report_script_errors(file, session->world);
        audio.leave_world();
        log_sound(file, "SP00");
    }
#ifdef ME_AUTO_PLAYER
    if (driver) {
        const bool passed = rc == 0 && driver->passed();
        report(file, passed ? "Flight route passed" : "Flight route failed");
        return passed;
    }
#endif
    return rc == 0;
}
}  // namespace

int main(int argc, char** argv) {
    sceIoMkdir(root, 0777);
    flags.scan(root);
    log_inline = flags.has("log_inline.flag");
    constexpr const char* log_path = AMR_VITA_DATA_ROOT "/boot.log";
    FILE* file = flags.has("log_full.flag") ? amr::open_boot_log(log_path, log_inline, 32u << 20)
                                             : amr::open_boot_log(log_path, log_inline);
    if (!file) return 1;
    amr::sp01::boot_stream = file;
    const auto close_log = [file] {
        amr::keep_last_lines(nullptr);
        amr::sp01::boot_stream = nullptr;
        std::fclose(file);
    };
    const bool log_lines = flags.has("log_lines.flag");
    if (log_lines) amr::card_log_gather_ms = 0;  // each line to the card at once
    static char log_buffer[16384];
    if (log_inline) std::setvbuf(file, log_buffer, _IOFBF, sizeof log_buffer);
    else amr::keep_last_lines(file);
    log_wait = !log_inline && flags.has("log_wait.flag");
    auto log = [file](const std::string& message) { report(file, message); };
    log("MEDGE0001 boot v536/43 log=bounded");
    try {
        const auto base = std::string(root) + "/base.mepak";
        std::string why;
        if (amr::vfs::exists(base) && !amr::vfs::mount_pack(base,root,&why))
            throw std::runtime_error(why);
    } catch (const std::exception& e) {
        std::fprintf(file, "base.mepak mount failed: %s\n", e.what());
        close_log();
        return 1;
    }
    {
        uint64_t total = 0, free = 0;
        const int rc = sceAppMgrGetDevInfo("ux0:", &total, &free);
        std::fprintf(file, "card ux0: rc=%x free=%llu total=%llu bytes\n", unsigned(rc), (unsigned long long)free, (unsigned long long)total);
    }
    // The tests play with saves of their own: with this file the folder of the owner is neither read nor written.
    if (flags.has("test_save.flag")) profile_dir = AMR_VITA_DATA_ROOT "/test-save";
    log(std::string("save folder: ") + profile_dir);
#if ME_TRIAL
    log("ME_TRIAL_ONLY_V1 trial installed=" ME_TRIAL_REVISION " current=" AMR_COLLISION_REVISION);
#endif
#ifdef AMR_TEST_SWITCHES
    // One trial program shows every check red: this file holds the names of the faults to put back.
    if (FILE* faults = std::fopen(AMR_VITA_DATA_ROOT "/test_switch.txt", "r")) {
        for (char name[64]; std::fscanf(faults, "%63s", name) == 1;)
            log(std::string("test switch: ") + name + (amr::test_switch::set(name) ? " on" : " unknown"));
        std::fclose(faults);
    }
#endif
    // Written by tools/deploy/install.py: ties this log to a commit.
    if (FILE* receipt = std::fopen(AMR_VITA_DATA_ROOT "/build.receipt", "rb")) {
        char text[64] = {};  // the id is the last field
        std::fseek(receipt, -long(sizeof text - 1), SEEK_END);
        const std::string body(text, std::fread(text, 1, sizeof text - 1, receipt));
        std::fclose(receipt);
        const auto id = body.rfind("\"id\": \"");
        log("build receipt: " + (id == std::string::npos ? "unreadable" : body.substr(id + 7, 16)));
    } else {
        log("build receipt: none");
    }
    // Every run records its frame times. frames.off is for measuring the
    // cost of the record itself.
    SceIoStat probe_stat{};
    if (sceIoGetstat(AMR_VITA_DATA_ROOT "/frames.off", &probe_stat) != 0) {
        sceIoMkdir(AMR_VITA_DATA_ROOT "/frames", 0777);
        char name[32] = {};
        const auto now = std::time(nullptr);
        std::strftime(name, sizeof name, "%Y%m%d-%H%M%S", std::localtime(&now));
        frame_probe_path = std::string(AMR_VITA_DATA_ROOT "/frames/") + name + ".bin";
        frame_probe.reserve(amr::vita::FrameProbe::kFrames);
        log("frame probe: " + frame_probe_path);
    }
    // The pictures and events that tools/device_check.py judges, in this log. device.off leaves them out.
    if (sceIoGetstat(AMR_VITA_DATA_ROOT "/device.off", &probe_stat) != 0) device_record.reserve(true);
    log(std::string("device record: ") + (device_record.on() ? "on" : "off"));
    if (std::FILE* key = frame_probe.on() ? std::fopen(AMR_VITA_DATA_ROOT "/gpu_measure.flag", "rb") : nullptr) {
        char word[8] = {};
        gpu_empty_scene = std::fread(word, 1, 5, key) == 5 && !std::strcmp(word, "empty");
        std::fclose(key);
        gpu_frames.reserve(amr::vita::GpuFrames::kFrames);
    }
    if (gpu_frames.on()) log("ME gpu_measure=1, no picture waits for the screen: no figure of this run is a frame rate");
    amr::perf::phase_timers = frame_probe.on();
    log(std::string("phase timers: ") + (amr::perf::phase_timers ? "on" : "off"));
    amr::MeProfile profile = amr::default_me_profile();
    std::string profile_error;
    bool route_boot = false;
#ifdef ME_AUTO_PLAYER
    SceIoStat route_stat{};
    route_boot = sceIoGetstat(AMR_VITA_DATA_ROOT "/flight.route", &route_stat) == 0;
    if (route_boot) {
        // Says which route this log belongs to. tools/deploy/accept.py takes no log without it.
        amr::Sha256Digest hash{};
        uint64_t bytes = 0;
        log(amr::sha256_file(AMR_VITA_DATA_ROOT "/flight.route", &bytes, &hash)
                ? "route file: sha256=" + amr::sha256_hex(hash) + " bytes=" + std::to_string(bytes)
                : std::string("route file: unreadable"));
    }
#endif
    const bool loaded_profile = !route_boot &&
        amr::boot_me_saves(profile_dir, profile, profile_error) == amr::MeFileState::Good;
    log(loaded_profile ? std::string("ME profile loaded from ") + profile_dir + "/profile.sav"
                       : ("ME profile defaults (" + profile_error + ")"));
    start_language(file, profile);
    {
        amr::me_names_slow = flags.has("names_slow.flag");
        std::fprintf(file, "ME names_slow=%d\n", amr::me_names_slow);
        amr::vita::decals = !flags.has("no_decals.flag");
        std::fprintf(file, "ME decals=%d\n", amr::vita::decals);
        amr::no_bullet_marks = flags.has("no_bullet_marks.flag");
        if (std::ifstream limit(AMR_VITA_DATA_ROOT "/bullet_marks.txt"); limit && !(limit >> amr::bullet_mark_limit)) amr::bullet_mark_limit = -1;
        amr::no_hit_sparks = flags.has("no_hit_sparks.flag");
        std::fprintf(file, "ME hit_sparks=%d\n", !amr::no_hit_sparks);
        std::fprintf(file, "ME bullet_marks=%d limit=%d\n", !amr::no_bullet_marks, amr::bullet_mark_limit);
        amr::vita::screen_films = !flags.has("screens_off.flag");
        std::fprintf(file, "ME screen_films=%d\n", amr::vita::screen_films);
        // The mirrors of the levels, 480 by 272. With "368" in the file, 640 by 368.
        if (FILE* flag = std::fopen(AMR_VITA_DATA_ROOT "/mirror.flag", "r")) {
            int lines = 0;
            amr::vita::mirror_lines = std::fscanf(flag, "%d", &lines) == 1 && lines == 368 ? 368 : 272;
            std::fclose(flag);
        }
        std::fprintf(file, "ME mirror=%u\n", amr::vita::mirror_lines);
        amr::vita::moving_surfaces = !flags.has("moving_surfaces_off.flag");
        amr::vita::distortion = flags.has("distortion.flag");
        std::fprintf(file, "ME moving_surfaces=%d distortion=%d\n", amr::vita::moving_surfaces, amr::vita::distortion);
        amr::vita::water_bends = amr::vita::water_bend_enabled(flags);
        std::fprintf(file, "ME water_bends=%d\n", amr::vita::water_bends);
        amr::vita::beam_slow = flags.has("beam_slow.flag");
        std::fprintf(file, "ME beam_slow=%d\n", amr::vita::beam_slow);
        amr::vita::beam_backs = flags.has("beam_backs.flag");
        std::fprintf(file, "ME beam_backs=%d\n", amr::vita::beam_backs);
        amr::vita::beam_planes_off = !flags.has("beam_planes.flag");
        std::fprintf(file, "ME beam_planes_off=%d\n", amr::vita::beam_planes_off);
        // particles.flag holds 0: none, 1: smoke thins out as it grows on the screen, 2 or nothing: all, 3: all, but
        // no smoke at half its size, to compare the cost. Without the file: none.
        int particles = 0;
        if (std::ifstream flag(AMR_VITA_DATA_ROOT "/particles.flag"); flag && !(flag >> particles)) particles = 2;
        amr::particles::cover_limit = particles == 1 ? amr::particles::small_cover : 0;
        amr::vita::particle_half_smoke = particles != 3;
        if (particles > 0) {
            std::string why;
            if (!amr::particles::looks().load(AMR_VITA_DATA_ROOT "/particles/looks.tsv", &why))
                std::fprintf(file, "ME particles: %s\n", why.c_str());
        }
        std::fprintf(file, "ME particles=%d looks=%u cover_limit=%.3f\n", particles, unsigned(amr::particles::looks().size()), double(amr::particles::cover_limit));
        amr::vita::particles_blink = flags.has("particle_gpu.flag");
        std::fprintf(file, "ME particles_blink=%d\n", amr::vita::particles_blink);
        // Even a nearby wall can receive directional haze. The active
        // post-process settings and the view decide whether to draw it.
        amr::vita::sun_haze = amr::vita::me_default_haze && !flags.has("sun_haze_off.flag");
        std::fprintf(file, "ME sun_haze=%d\n", amr::vita::sun_haze);
        amr::height_fog = flags.has("height_fog.flag");
        std::fprintf(file, "ME height_fog=%d\n", amr::height_fog);
        amr::vita::draw_distance = !flags.has("draw_distance_off.flag");
        std::fprintf(file, "ME draw_distance=%d\n", amr::vita::draw_distance);
        amr::vita::table_shift = !flags.has("table_shift_off.flag");
        std::fprintf(file, "ME table_shift=%d\n", amr::vita::table_shift);
        amr::speed_blur = flags.has("speed_blur.flag");
        std::fprintf(file, "ME speed_blur=%d\n", amr::speed_blur);
        amr::vita::scene_half = !flags.has("scene_half_off.flag");
        std::fprintf(file, "ME scene_half=%d\n", amr::vita::scene_half);
        amr::vita::scene_lamps = flags.has("scene_lamps.flag");
        amr::vita::scene_lamps_turned = flags.has("scene_lamps_turned.flag");
        std::fprintf(file, "ME scene_lamps=%d turned=%d\n", amr::vita::scene_lamps, amr::vita::scene_lamps_turned);
        amr::lens_flares = flags.has("lens_flares.flag");
        std::fprintf(file, "ME lens_flares=%d\n", amr::lens_flares);
        amr::vita::reflections = flags.has("reflections.flag");
        std::fprintf(file, "ME reflections=%d\n", amr::vita::reflections);
        amr::vita::reflections_strong = amr::vita::reflections &&
            flags.has("reflections_strong.flag");
        if (amr::vita::reflections) std::fprintf(file, "ME reflections_strong=%d\n", amr::vita::reflections_strong);
        amr::vita::bloom = amr::vita::me_default_bloom && !flags.has("bloom_off.flag");
        std::fprintf(file, "ME bloom=%d\n", amr::vita::bloom);
        amr::hit_pictures = amr::me_hit_pictures_enabled(&flags);
        amr::near_focus = flags.has("near_focus.flag");
        std::fprintf(file, "ME hit_pictures=%d near_focus=%d\n", amr::hit_pictures, amr::near_focus);
        amr::screen_effects = flags.has("screen_effects.flag");
        std::fprintf(file, "ME screen_effects=%d\n", amr::screen_effects);
        amr::physx_gate_shots = flags.has("physx_gate_shots.flag");
        std::fprintf(file, "ME physx_gate_shots=%d\n", amr::physx_gate_shots);
        amr::me_forward_hint = flags.has("forward_hint.flag");
        if (FILE* flag = amr::me_forward_hint ? std::fopen(AMR_VITA_DATA_ROOT "/forward_hint.flag", "r") : nullptr) {
            char word[16]{};
            amr::me_forward_hint_keep_ours = std::fscanf(flag, "%15s", word) == 1 && std::strcmp(word, "keep_ours") == 0;
            std::fclose(flag);
        }
        std::fprintf(file, "ME forward_hint=%d keep_ours=%d\n", amr::me_forward_hint, amr::me_forward_hint_keep_ours);
        amr::me_auto_kick_glitch = flags.has("auto_kick_glitch.flag");
        std::fprintf(file, "ME auto_kick_glitch=%d\n", amr::me_auto_kick_glitch);
        amr::vita::gpu_pipeline = flags.has("gpu_pipeline.flag");
        amr::vita::uber_post = flags.has("uber_post.flag");
        std::fprintf(file, "ME uber_post=%d\n", amr::vita::uber_post);
        amr::vita::effects_cheap = amr::vita::uber_post ||
            (amr::vita::me_default_cheap && !flags.has("effects_cheap_off.flag"));
        std::fprintf(file, "ME effects_cheap=%d\n", amr::vita::effects_cheap);
        amr::vita::keep_depth = flags.has("keep_depth.flag");
        std::fprintf(file, "ME keep_depth=%d\n", amr::vita::keep_depth);
        amr::vita::mid_flush_off = amr::vita::uber_post || flags.has("mid_flush_off.flag");
        amr::vita::last_table = amr::vita::uber_post || !flags.has("last_table_off.flag");
        amr::vita::open_ui = flags.has("open_ui.flag");
        amr::vita::depth_when_read = amr::vita::uber_post || flags.has("depth_when_read.flag");
        std::fprintf(file, "ME mid_flush_off=%d last_table=%d open_ui=%d depth_when_read=%d\n", amr::vita::mid_flush_off,
                     amr::vita::last_table, amr::vita::open_ui, amr::vita::depth_when_read);
        amr::ui::menu_shelf = flags.has("menu_shelf.flag");
        std::fprintf(file, "ME menu_shelf=%d\n", amr::ui::menu_shelf);
        amr::director_tracks_off = flags.has("director_tracks_off.flag");
        std::fprintf(file, "ME director_tracks_off=%d\n", amr::director_tracks_off);
        amr::white_fades_off = flags.has("white_fades_off.flag");
        std::fprintf(file, "ME white_fades_off=%d\n", amr::white_fades_off);
        amr::death_flat = flags.has("death_flat.flag");
        std::fprintf(file, "ME death_flat=%d\n", amr::death_flat);
        amr::vm_original_code = flags.has("vm_original.flag");
        std::fprintf(file, "ME vm_original=%d\n", amr::vm_original_code);
        amr::calls_slow = flags.has("calls_slow.flag");
        std::fprintf(file, "ME calls_slow=%d\n", amr::calls_slow);
        amr::context_slow = flags.has("context_slow.flag");
        std::fprintf(file, "ME context_slow=%d\n", amr::context_slow);
        amr::mixer_slow = flags.has("mixer_slow.flag");
        std::fprintf(file, "ME mixer_slow=%d\n", amr::mixer_slow);
        amr::literals_slow = flags.has("literals_slow.flag");
        if (amr::literals_slow) amr::names().forget_literals();
        std::fprintf(file, "ME literals_slow=%d\n", amr::literals_slow);
        experiments.path_slow = flags.has("path_slow.flag");
        amr::me_path_slow = experiments.path_slow;
        amr::me_skel_slow = flags.has("skel_slow.flag");
        std::fprintf(file, "ME skel_slow=%d\n", amr::me_skel_slow);
        amr::skel_ray_slow = flags.has("skel_ray_slow.flag");
        std::fprintf(file, "ME skel_ray_slow=%d\n", amr::skel_ray_slow);
        amr::skel_bots_only = flags.has("skel_bots_only.flag");
        std::fprintf(file, "ME skel_bots_only=%d\n", amr::skel_bots_only);
        amr::skel_bodies_slow = flags.has("skel_bodies_slow.flag");
        std::fprintf(file, "ME skel_bodies_slow=%d\n", amr::skel_bodies_slow);
        amr::skel_ball_slow = flags.has("skel_ball_slow.flag");
        std::fprintf(file, "ME skel_ball_slow=%d\n", amr::skel_ball_slow);
        amr::actor_scan_slow = flags.has("actor_scan_slow.flag");
        std::fprintf(file, "ME actor_scan_slow=%d\n", amr::actor_scan_slow);
        amr::arrival_index_slow = flags.has("arrival_index_slow.flag");
        std::fprintf(file, "ME arrival_index_slow=%d\n", amr::arrival_index_slow);
        amr::departure_index_slow = flags.has("departure_index_slow.flag");
        std::fprintf(file, "ME departure_index_slow=%d\n", amr::departure_index_slow);
        amr::touch_gates_slow = flags.has("touch_gates_slow.flag");
        std::fprintf(file, "ME touch_gates_slow=%d\n", amr::touch_gates_slow);
        amr::trace_lists_slow = flags.has("trace_lists_slow.flag");
        std::fprintf(file, "ME trace_lists_slow=%d\n", amr::trace_lists_slow);
        amr::me_mover_slow = flags.has("mover_slow.flag");
        std::fprintf(file, "ME mover_slow=%d\n", amr::me_mover_slow);
        amr::ray_triangles = flags.has("ray_triangles.flag");
        amr::check_parts_slow = flags.has("check_parts_slow.flag");
        std::fprintf(file, "ME ray_triangles=%d check_parts_slow=%d\n", amr::ray_triangles, amr::check_parts_slow);
        amr::me_no_hull_push = flags.has("no_hull_push.flag");
        amr::no_moving_hull = flags.has("no_moving_hull.flag");
        amr::no_hit_materials = flags.has("no_hit_materials.flag");
        std::fprintf(file, "ME no_hull_push=%d no_moving_hull=%d no_hit_materials=%d\n", amr::me_no_hull_push, amr::no_moving_hull, amr::no_hit_materials);
        amr::travel_slow = flags.has("travel_slow.flag");
        std::fprintf(file, "ME travel_slow=%d\n", amr::travel_slow);
        amr::copy_slow = flags.has("copy_slow.flag");
        std::fprintf(file, "ME copy_slow=%d\n", amr::copy_slow);
        amr::search_slow = flags.has("search_slow.flag");
        std::fprintf(file, "ME search_slow=%d\n", amr::search_slow);
        amr::node_walk_off = flags.has("node_walk_off.flag");
        std::fprintf(file, "ME node_walk_off=%d\n", amr::node_walk_off);
        amr::anyray_slow = flags.has("anyray_slow.flag");
        std::fprintf(file, "ME anyray_slow=%d\n", amr::anyray_slow);
        amr::sight_points_slow = flags.has("sight_points_slow.flag");
        std::fprintf(file, "ME sight_points_slow=%d\n", amr::sight_points_slow);
        amr::pose_slow = flags.has("pose_slow.flag");
        std::fprintf(file, "ME pose_slow=%d\n", amr::pose_slow);
        amr::mover_tree_slow = flags.has("mover_tree_slow.flag");
        std::fprintf(file, "ME mover_tree_slow=%d\n", amr::mover_tree_slow);
        amr::defer_unseen = flags.has("defer_unseen.flag");
        amr::vita::distant_levels = flags.has("distant_levels.flag");
        amr::vita::mirror_half_rate = flags.has("mirror_half_rate.flag");
        amr::pose_chain_slow = flags.has("pose_chain_slow.flag");
        std::fprintf(file, "ME pose_chain_slow=%d\n", amr::pose_chain_slow);
        amr::feet_off = flags.has("feet_off.flag");
        std::fprintf(file, "ME feet_off=%d\n", amr::feet_off);
        amr::own_meshes = flags.has("own_meshes.flag");
        std::fprintf(file, "ME own_meshes=%d\n", amr::own_meshes);
        amr::anim_whole_keys = flags.has("whole_keys.flag");
        std::fprintf(file, "ME whole_keys=%d\n", amr::anim_whole_keys);
        amr::pose_steps_slow = flags.has("pose_steps_slow.flag");
        std::fprintf(file, "ME pose_steps_slow=%d\n", amr::pose_steps_slow);
        amr::faces_still = flags.has("faces_still.flag");
        std::fprintf(file, "ME faces_still=%d\n", amr::faces_still);
        amr::particle_order_slow = flags.has("particle_order_slow.flag");
        std::fprintf(file, "ME particle_order_slow=%d\n", amr::particle_order_slow);
        amr::particle_hits_off = flags.has("no_particle_hits.flag");
        std::fprintf(file, "ME no_particle_hits=%d\n", amr::particle_hits_off);
        amr::particles::fluid_clock_off = flags.has("no_fluid_clock.flag");
        amr::particles::fluid_move_off = flags.has("no_fluid_move.flag");
        amr::particles::fluid_push_off = flags.has("no_fluid_push.flag");
        amr::particles::draw_unseen = flags.has("draw_unseen_particles.flag");
        amr::particles::fluid_limit_off = flags.has("no_fluid_limit.flag");
        std::fprintf(file, "ME no_fluid_clock=%d no_fluid_move=%d no_fluid_push=%d no_fluid_limit=%d\n", amr::particles::fluid_clock_off,
                     amr::particles::fluid_move_off, amr::particles::fluid_push_off, amr::particles::fluid_limit_off);
        amr::crowd_on = flags.has("crowd.flag");
        amr::crowd_slow = flags.has("crowd_slow.flag");
        amr::crowd_walk_only = flags.has("crowd_walk_only.flag");
        std::fprintf(file, "ME crowd=%d slow=%d walk_only=%d\n", amr::crowd_on, amr::crowd_slow, amr::crowd_walk_only);
        amr::template_list_slow = flags.has("template_list_slow.flag");
        std::fprintf(file, "ME template_list_slow=%d\n", amr::template_list_slow);
        amr::nodes_slow = flags.has("nodes_slow.flag");
        std::fprintf(file, "ME nodes_slow=%d\n", amr::nodes_slow);
        amr::node_rows_slow = flags.has("node_rows_slow.flag");
        std::fprintf(file, "ME node_rows_slow=%d\n", amr::node_rows_slow);
        amr::old_poses = flags.has("faith_pose_old.flag") ? 7 : 0;
        std::fprintf(file, "ME old_poses=%d faith_pose_old=%d\n", amr::old_poses, amr::old_poses != 0);
        amr::bot_heads_off = flags.has("bot_heads_off.flag");
        std::fprintf(file, "ME bot_heads_off=%d\n", amr::bot_heads_off);
        amr::walk_contact_off = flags.has("walk_contact_off.flag");
        std::fprintf(file, "ME walk_contact_off=%d\n", amr::walk_contact_off);
        amr::own_sounds = flags.has("own_sounds.flag");
        std::fprintf(file, "ME own_sounds=%d\n", amr::own_sounds);
        amr::walk_twice_slow = flags.has("walk_twice_slow.flag");
        std::fprintf(file, "ME walk_twice_slow=%d\n", amr::walk_twice_slow);
        amr::reach_walk_slow = flags.has("reach_walk_slow.flag");
        std::fprintf(file, "ME reach_walk_slow=%d\n", amr::reach_walk_slow);
        amr::ledge_order_slow = flags.has("ledge_order_slow.flag");
        std::fprintf(file, "ME ledge_order_slow=%d\n", amr::ledge_order_slow);
        amr::natives_reread = flags.has("natives_reread.flag");
        std::fprintf(file, "ME natives_reread=%d\n", amr::natives_reread);
        amr::restore_slow = flags.has("restore_slow.flag");
        std::fprintf(file, "ME restore_slow=%d\n", amr::restore_slow);
        experiments.arm_333 = flags.has("arm_333.flag");
        std::fprintf(file, "ME arm_333=%d\n", experiments.arm_333);
        const bool memory = flags.has("memory_probe.flag");
        std::fprintf(file, "ME memory_probe=%d\n", memory);
        if (memory) amr::vita::probe_memory(file);
        for (int set = 1; set <= amr::vita::kPmuSets; ++set) {
            const std::string name = "pmu" + std::to_string(set);
            const bool asked = flags.has(name + ".flag");
            std::fprintf(file, "ME %s=%d\n", name.c_str(), asked);
            if (asked) experiments.pmu = set;
        }
        if (experiments.pmu) amr::vita::start_pmu(experiments.pmu, file);
        amr::mover_rows_slow = flags.has("mover_rows_slow.flag");
        std::fprintf(file, "ME mover_rows_slow=%d\n", amr::mover_rows_slow);
        amr::matinee_keys_slow = flags.has("matinee_keys_slow.flag");
        std::fprintf(file, "ME matinee_keys_slow=%d\n", amr::matinee_keys_slow);
        amr::mover_moves_slow = flags.has("mover_moves_slow.flag");
        std::fprintf(file, "ME mover_moves_slow=%d\n", amr::mover_moves_slow);
        amr::kismet_queue_slow = flags.has("kismet_queue_slow.flag");
        std::fprintf(file, "ME kismet_queue_slow=%d\n", amr::kismet_queue_slow);
        amr::mover_mark_slow = flags.has("mover_mark_slow.flag");
        std::fprintf(file, "ME mover_mark_slow=%d\n", amr::mover_mark_slow);
        amr::probe_batch_slow = flags.has("probe_batch_slow.flag");
        std::fprintf(file, "ME probe_batch_slow=%d\n", amr::probe_batch_slow);
        amr::wide_window_slow = flags.has("wide_window_slow.flag");
        std::fprintf(file, "ME wide_window_slow=%d\n", amr::wide_window_slow);
        amr::batch_groups_slow = flags.has("batch_groups_slow.flag");
        std::fprintf(file, "ME batch_groups_slow=%d\n", amr::batch_groups_slow);
        amr::component_index_slow = flags.has("component_index_slow.flag");
        std::fprintf(file, "ME component_index_slow=%d\n", amr::component_index_slow);
        amr::awake_slow = flags.has("awake_slow.flag");
        std::fprintf(file, "ME awake_slow=%d\n", amr::awake_slow);
        amr::base_list_slow = flags.has("base_list_slow.flag");
        std::fprintf(file, "ME base_list_slow=%d\n", amr::base_list_slow);
        amr::drawn_poses_slow = flags.has("drawn_poses_slow.flag");
        std::fprintf(file, "ME drawn_poses_slow=%d\n", amr::drawn_poses_slow);
        amr::idle_nodes_slow = flags.has("idle_nodes_slow.flag");
        std::fprintf(file, "ME idle_nodes_slow=%d\n", amr::idle_nodes_slow);
        amr::vita::prop_clips_slow = flags.has("prop_clips_slow.flag");
        std::fprintf(file, "ME prop_clips_slow=%d\n", amr::vita::prop_clips_slow);
        amr::vita::rooftop_light = !flags.has("level_light.flag");
        std::fprintf(file, "ME level_light=%d\n", !amr::vita::rooftop_light);
        // With the light of the levels, a small picture of the place below her colours her arms and legs. Without: a grey.
        amr::vita::small_pictures = !amr::vita::rooftop_light &&
                                    !flags.has("player_grey.flag");
        std::fprintf(file, "ME player_picture=%d\n", amr::vita::small_pictures);
        amr::people_shadows = flags.has("people_shadows.flag");
        std::fprintf(file, "ME people_shadows=%d\n", amr::people_shadows);
        amr::vita::arm_shapes_off = flags.has("arm_shapes_off.flag");
        std::fprintf(file, "ME arm_shapes_off=%d\n", amr::vita::arm_shapes_off);
        amr::vita::npc_scan_slow = flags.has("npc_scan_slow.flag");
        std::fprintf(file, "ME npc_scan_slow=%d\n", amr::vita::npc_scan_slow);
        amr::full_skel_mesh = flags.has("full_skel_mesh.flag");
        std::fprintf(file, "ME full_skel_mesh=%d\n", amr::full_skel_mesh);
        amr::mesh_frame_slow = flags.has("mesh_frame_slow.flag");
        std::fprintf(file, "ME mesh_frame_slow=%d\n", amr::mesh_frame_slow);
        amr::decode_ahead_slow = flags.has("decode_ahead_slow.flag");
        std::fprintf(file, "ME decode_ahead_slow=%d\n", amr::decode_ahead_slow);
        amr::mover_bind_slow = flags.has("mover_bind_slow.flag");
        std::fprintf(file, "ME mover_bind_slow=%d\n", amr::mover_bind_slow);
        amr::window_slow = flags.has("window_slow.flag");
        std::fprintf(file, "ME window_slow=%d\n", amr::window_slow);
        amr::vita::zone_commit_slow = flags.has("zone_commit_slow.flag");
        std::fprintf(file, "ME zone_commit_slow=%d\n", amr::vita::zone_commit_slow);
        if (flags.has("ai_arrival_1.flag")) amr::ai_arrival = amr::AiArrival::OnePerTick;
        if (flags.has("ai_arrival_2.flag")) amr::ai_arrival = amr::AiArrival::Stages;
        // The trial tool asks for each flag by its name.
        std::fprintf(file, "ME ai_arrival=%d ai_arrival_1=%d ai_arrival_2=%d\n", int(amr::ai_arrival),
                     amr::ai_arrival == amr::AiArrival::OnePerTick, amr::ai_arrival == amr::AiArrival::Stages);
        amr::unload_slow = flags.has("unload_slow.flag");
        std::fprintf(file, "ME unload_slow=%d\n", amr::unload_slow);
        amr::parse_slow = flags.has("parse_slow.flag");
        std::fprintf(file, "ME parse_slow=%d\n", amr::parse_slow);
        amr::paths_at_once = flags.has("paths_at_once.flag");
        std::fprintf(file, "ME paths_at_once=%d\n", amr::paths_at_once);
        amr::reads_after_show = flags.has("reads_after_show.flag");
        std::fprintf(file, "ME reads_after_show=%d\n", amr::reads_after_show);
        amr::ahead_trial = flags.has("ahead_trial.flag");
        std::fprintf(file, "ME ahead_trial=%d\n", amr::ahead_trial);
        amr::begin_slow = flags.has("begin_slow.flag");
        std::fprintf(file, "ME begin_slow=%d\n", amr::begin_slow);
        amr::events_slow = flags.has("events_slow.flag");
        std::fprintf(file, "ME events_slow=%d\n", amr::events_slow);
        amr::leave_slow = flags.has("leave_slow.flag");
        std::fprintf(file, "ME leave_slow=%d\n", amr::leave_slow);
        amr::loose_old = !flags.has("loose_new.flag");
        std::fprintf(file, "ME loose_new=%d\n", !amr::loose_old);
        amr::MeRigidBodies::log = [](const char* line) { if (scene_log) render_log(line); };
        amr::vita::levels::bind_slow = flags.has("bind_slow.flag");
        std::fprintf(file, "ME bind_slow=%d\n", amr::vita::levels::bind_slow);
        amr::vita::levels::light_tiled = flags.has("light_tiled.flag");
        std::fprintf(file, "ME light_tiled=%d\n", amr::vita::levels::light_tiled);
        amr::vita::lock_retry = flags.has("lock_retry.flag");
        std::fprintf(file, "ME lock_retry=%d\n", amr::vita::lock_retry);
        amr::vita::display_apart = flags.has("display_apart.flag");
        std::fprintf(file, "ME display_apart=%d\n", amr::vita::display_apart);
        amr::names_apart = flags.has("names_apart.flag");
        std::fprintf(file, "ME names_apart=%d\n", amr::names_apart);
        amr::me_save_inline = flags.has("save_inline.flag");
        std::fprintf(file, "ME save_inline=%d log_inline=%d log_wait=%d log_lines=%d\n", amr::me_save_inline, log_inline, log_wait, log_lines);
        amr::aim_copies = flags.has("aim_copies.flag");
        std::fprintf(file, "ME aim_copies=%d\n", amr::aim_copies);
        amr::level_bodies = flags.has("level_bodies.flag");
        std::fprintf(file, "ME level_bodies=%d\n", amr::level_bodies);
        amr::collect_slow = flags.has("collect_slow.flag");
        std::fprintf(file, "ME collect_slow=%d\n", amr::collect_slow);
        amr::dead_sounds_stay = flags.has("dead_sounds_stay.flag");
        std::fprintf(file, "ME dead_sounds_stay=%d\n", amr::dead_sounds_stay);
        amr::sp01::retain_whole = flags.has("retain_whole.flag");
        std::fprintf(file, "ME retain_whole=%d\n", amr::sp01::retain_whole);
        amr::sources_slow = flags.has("sources_slow.flag");
        std::fprintf(file, "ME sources_slow=%d\n", amr::sources_slow);
        amr::templates_together = flags.has("templates_together.flag");
        std::fprintf(file, "ME templates_together=%d\n", amr::templates_together);
        amr::ragdoll_open = flags.has("ragdoll_open.flag");
        std::fprintf(file, "ME ragdoll_open=%d\n", amr::ragdoll_open);
        amr::vita::heap_log = flags.has("heap_log.flag");
        std::fprintf(file, "ME heap_log=%d\n", amr::vita::heap_log);
        experiments.stream_fixed = !flags.has("stream_elastic.flag");
        std::fprintf(file, "ME stream_fixed_budget=%d stream_elastic=%d\n", experiments.stream_fixed, !experiments.stream_fixed);
        experiments.stream_wait_flat = flags.has("stream_wait_flat.flag");
        std::fprintf(file, "ME stream_wait_flat=%d\n", experiments.stream_wait_flat);
        amr::sound_inline = flags.has("sound_inline.flag");
        std::fprintf(file, "ME sound_inline=%d\n", amr::sound_inline);
        amr::sound_far_tones_stay = flags.has("sound_far_tones_off.flag");
        std::fprintf(file, "ME sound_far_tones_off=%d\n", amr::sound_far_tones_stay);
        amr::sound_no_echo = flags.has("sound_echo_off.flag");
        std::fprintf(file, "ME sound_echo_off=%d\n", amr::sound_no_echo);
        experiments.teleport_full = flags.has("teleport_full.flag");
        amr::teleport_full = experiments.teleport_full;
        amr::destinations_slow = flags.has("destinations_slow.flag");
        std::fprintf(file, "ME destinations_slow=%d\n", amr::destinations_slow);
        amr::look_ahead_slow = flags.has("look_ahead_slow.flag");
        std::fprintf(file, "ME look_ahead_slow=%d\n", amr::look_ahead_slow);
        amr::look_lens_slow = flags.has("look_lens_slow.flag");
        std::fprintf(file, "ME look_lens_slow=%d\n", amr::look_lens_slow);
        amr::particle_scan_slow = flags.has("particle_scan_slow.flag");
        std::fprintf(file, "ME particle_scan_slow=%d\n", amr::particle_scan_slow);
        amr::world_ticks_slow = flags.has("world_ticks_slow.flag");
        std::fprintf(file, "ME world_ticks_slow=%d\n", amr::world_ticks_slow);
        amr::head_focus_bind_slow = flags.has("head_focus_bind_slow.flag");
        std::fprintf(file, "ME head_focus_bind_slow=%d\n", amr::head_focus_bind_slow);
        amr::guard_ticks_slow = flags.has("guard_ticks_slow.flag");
        std::fprintf(file, "ME guard_ticks_slow=%d\n", amr::guard_ticks_slow);
        amr::vita::dropped_weapons_off = flags.has("dropped_weapons_off.flag");
        std::fprintf(file, "ME dropped_weapons_off=%d\n", amr::vita::dropped_weapons_off);
        amr::move_test_slow = flags.has("move_test_slow.flag");
        std::fprintf(file, "ME move_test_slow=%d\n", amr::move_test_slow);
        amr::scene_slots_slow = flags.has("scene_slots_slow.flag");
        std::fprintf(file, "ME scene_slots_slow=%d\n", amr::scene_slots_slow);
        experiments.fall_frame = flags.has("fall_frame.flag");
        amr::me_fall_step = experiments.fall_frame ? 0.f : 1.f / 60;
        experiments.edge_evade = flags.has("edge_evade.flag");
        amr::me_edge_push_stops_grab = experiments.edge_evade;
        amr::fall_holds = flags.has("fall_holds.flag");
        std::fprintf(file, "ME fall_holds=%d\n", amr::fall_holds);
        experiments.scene_blocks = flags.has("scene_blocks.flag");
        if (experiments.scene_blocks) amr::vita::SceneStorage::refuse_heap();
        // Level drops: walk every survivor as before the holder list, or walk
        // behind the list and log what it missed.
        experiments.gc_full = flags.has("gc_full.flag");
        experiments.gc_check = flags.has("gc_check.flag");
        if (experiments.gc_full) amr::set_default_collector(amr::Collector::Full);
        else if (experiments.gc_check) amr::set_default_collector(amr::Collector::Check);
        experiments.tick_all = flags.has("tick_all.flag");
        experiments.skin_copy = flags.has("skin_copy.flag");
        experiments.prop_full = flags.has("prop_full.flag");
        experiments.serial_lanes = flags.has("serial_lanes.flag");
        experiments.hold_first_slow = flags.has("hold_first_slow.flag");
        std::fprintf(file, "ME hold_first_slow=%d\n", experiments.hold_first_slow);
        experiments.snapshot_serial = flags.has("snapshot_serial.flag");
        experiments.early_snapshot = flags.has("early_snapshot.flag");
        std::fprintf(file, "ME early_snapshot=%d\n", experiments.early_snapshot);
        experiments.pad_late = flags.has("pad_late.flag");
        std::fprintf(file, "ME pad_late=%d\n", experiments.pad_late);
        experiments.split_skin = flags.has("split_skin.flag");
        experiments.serial_list = flags.has("serial_list.flag");
        experiments.audio_low = flags.has("audio_low.flag");
        experiments.full_meshes = flags.has("full_meshes.flag");
        experiments.cores = flags.has("cores.flag");
        std::fprintf(file, "ME experiments: tick_all=%d skin_copy=%d prop_full=%d serial_lanes=%d snapshot_serial=%d path_slow=%d teleport_full=%d fall_frame=%d edge_evade=%d scene_blocks=%d gc_full=%d gc_check=%d split_skin=%d serial_list=%d audio_low=%d full_meshes=%d cores=%d\n",
                     experiments.tick_all, experiments.skin_copy, experiments.prop_full,
                     experiments.serial_lanes, experiments.snapshot_serial, experiments.path_slow, experiments.teleport_full,
                     experiments.fall_frame, experiments.edge_evade, experiments.scene_blocks, experiments.gc_full,
                     experiments.gc_check, experiments.split_skin, experiments.serial_list, experiments.audio_low, experiments.full_meshes,
                     experiments.cores);
        // Before the first thread starts: each one takes its place when it is created.
        const int pin_rc = experiments.cores ? amr::pin_threads() : 0;
        if (!amr::threads_pinned()) amr::adopt_thread(amr::ThreadRole::Game);
        std::fprintf(file, "ME threads: %s rc=%x core=%d\n", amr::threads_pinned() ? "pinned" : "open",
                     unsigned(pin_rc), sceKernelGetCpuId());
        for (const auto& row : amr::thread_table) {
            const auto place = amr::thread_place(row.role);
            std::fprintf(file, "ME thread place: %-14s cores=%x priority=%x\n", row.name,
                         unsigned(place.cores) >> 16, unsigned(place.priority));
        }
        std::fflush(file);
        if (flags.has("quality30.flag")) {
            profile.perf_mode = amr::MePerfMode::Quality30;
            log("ME video override: quality30.flag (960x544 @ 30 FPS)");
        } else if (flags.has("perf60.flag")) {
            profile.perf_mode = amr::MePerfMode::Performance60;
            log("ME video override: perf60.flag (960x544, 60 FPS cap)");
        }
    }
    auto chapters = amr::chapters_on_card(root);
    const auto refused = read_chapters(file, chapters);
    SceIoStat st{};
    amr::me_menu_room = [] {
        const auto used = size_t(mallinfo().uordblks);
        return used < _newlib_heap_size_user ? size_t(_newlib_heap_size_user - used) : size_t(0);
    };
    if (static amr::vita::MenuPictures pictures; flags.has("menu_pictures.flag")) {
        amr::vita::menu_pictures = &pictures;
        log("menu pictures: on");
    }
    // The last chapter with a live.flag starts at once.
    auto chapter = amr::MeChapter::SP00;
    for (const auto installed : chapters)
        if (amr::vita::chapter_live_flag_present(root, amr::me_chapter_id(installed))) chapter = installed;
#ifdef ME_AUTO_PLAYER
    if (route_boot) {
        std::ifstream input(AMR_VITA_DATA_ROOT "/flight.route");
        route::Window window;
        try {
            route::read(input, &window);
            if (!amr::me_chapter_for_id(window.chapter, chapter)) throw std::runtime_error("unknown route chapter");
            if (const auto name = amr::NameTable::lower(window.chapter); std::find(refused.begin(), refused.end(), name) != refused.end())
                throw std::runtime_error(name + " is cut or of another build");
            if (chapter != amr::MeChapter::SP00 && !has_chapter(chapters, chapter))
                throw std::runtime_error(window.chapter + " is not on the card");
        } catch (const std::exception& e) {
            log(std::string("Flight route refused: ") + e.what());
            close_log();
            return 1;
        }
        log("route chapter: " + window.chapter);
    }
#endif
    const bool direct_story = chapter != amr::MeChapter::SP00;
    const bool direct_sp00 = (route_boot && !direct_story) || sceIoGetstat(AMR_VITA_DATA_ROOT "/sp00/live.flag", &st) == 0;
    const bool direct_qual = sceIoGetstat(AMR_VITA_DATA_ROOT "/sp00/qual.flag", &st) == 0;

    enum class Target { Title, SP00Live, SP00Qual, Story, Exit };
    // A replay is only considered on a direct live boot. Avoid any title,
    // settings or autosave side effects, including on malformed input.
    amr::vita::MePadReplay tape;
    amr::vita::MePadReplay* replay = nullptr;
    if (!route_boot && (direct_story || direct_sp00)) {
        const auto path = std::string(root) + "/" + (chapter == amr::MeChapter::SP01 ? "sp01_z0"
                              : amr::NameTable::lower(amr::me_chapter_id(chapter))) + "/qa.pad";
        if (sceIoGetstat(path.c_str(), &st) == 0) {
            if (!tape.load(path.c_str()) || (!direct_story && !tape.checkpoint().empty())) {
                log("ME invalid replay");
                close_log();
                return 1;
            }
            replay = &tape;
            const auto video = profile.perf_mode;
            profile = amr::default_me_profile();
            profile.perf_mode = video;
            start_language(file, profile);
            log("ME replay seed=" + std::to_string(tape.seed()) + " frames=" + std::to_string(tape.size()));
        }
    }
    profile_dir = amr::me_save_folder(route_boot, replay, profile_dir, route_save_dir);
    if (!replay && !route_boot) {
#ifdef ME_VITA_UPDATER
        // LoadExec passes the return marker as an argument to the fresh game process.
        bool checked = false;
        for (int i = 1; i < argc; ++i)
            if (!std::strcmp(argv[i], "--me-updater-done")) checked = true;
        if (!direct_story && !direct_sp00 && !direct_qual && profile.check_updates && !checked &&
            !flags.has("test_save.flag") &&
            sceIoGetstat(AMR_VITA_DATA_ROOT "/flight.route", &st) < 0 &&
            sceIoGetstat((std::string(root) + "/tests").c_str(), &st) < 0) {
            char version[] = ME_VITA_APP_VER;
            char* args[] = {version, nullptr};
            std::fflush(file);
            sceAppMgrLoadExec("app0:/updater.self", args, nullptr);
        }
#endif
        const auto counter = amr::start_counter();
        amr::core_start_random(counter);
        log("random numbers from " + std::to_string(counter));
    }
    bool resume_story = false;
    amr::MeMenuOrder order;
    sound.set_menus(menus_audio);
    amr::vita::LoadingFrame loading;
    std::string loading_map;
    // `missing` is the folder or the map that the player reads. A folder that this program refused has its own text.
    const auto tell_absent = [&](const std::string& missing) {
        const bool other = std::find(refused.begin(), refused.end(), missing) != refused.end();
        run_title_screen(file, profile, chapters, chapter, loading, missing,
                         other ? amr::MeText::OtherChapter : amr::MeText::NoChapter);
        loading.reset();
    };
    // What the menus of the PC ask for: a chapter at a checkpoint, the main menu, or nothing more.
    const auto obey = [&](Target& target) {
        using Go = amr::MeMenuOrder::Go;
        // The player reads what is missing and is back at the main menu; the save stays as it is.
        const auto absent = [&](const std::string& missing) {
            report(file, "menu: the chapter is not installed: " + missing);
            tell_absent(missing);
            order = {};
            target = Target::Title;
        };
        target = order.go == Go::MainMenu ? Target::Title : Target::Exit;
        loading_map = order.go == Go::MainMenu ? "TdMainMenu" : order.map;
        if (order.go == Go::Absent) return absent(order.map);
        if (order.go != Go::Play) return;
        chapter = order.chapter;
        target = chapter == amr::MeChapter::SP00 ? Target::SP00Live : Target::Story;
        if (target == Target::Story && !has_chapter(chapters, chapter)) {
            absent(amr::NameTable::lower(amr::me_chapter_id(chapter)));
        }
        resume_story = target == Target::Story && !order.checkpoint.empty();
    };
    FilmShow show(profile.language);
    amr::me_films = &show.films;
    // 0x011c5ac0 starts the program with the film for no map; from then on the map gives it (0x011c6a70).
    if (!flags.has("loading_films_off.flag"))
        loading.film = [&] {
            const auto dice = [](int sides) { return 1 + int(sceKernelGetProcessTimeLow() % unsigned(sides > 0 ? sides : 1)); };
            const bool known = !show.films.texts().files.empty();
            const auto name = !order.loading_film.empty() ? order.loading_film
                              : known ? show.films.loading_film(loading_map, dice) : std::string("LoadingSimple");
            const auto path = std::string(film_folder) + "/" + amr::NameTable::lower(name) + ".film";
            return amr::vfs::exists(path) ? path : std::string();
        };
    amr::me_loading_clock = [] { return uint32_t(sceKernelGetProcessTimeLow()); };
    loading.words = [&] {
        amr::ScreenInk ink;
        if (!order.words) return ink;
        const auto begin = sceKernelGetProcessTimeWide();
        amr::ui::PicturePack pack;
        std::string why;
        pack.set_language(amr::me_language_code(profile.language));
        if (pack.open(menu_pack, &why)) ink.make(order.words, pack, 960, 544, &why);
        report(file, "loading words: " + std::to_string(order.words.letters.size()) + " letters, " + std::to_string(ink.memory()) + " bytes, us=" +
                         std::to_string(sceKernelGetProcessTimeWide() - begin) + (why.empty() ? "" : ", " + why));
        return ink;
    };
    Target target = direct_story ? Target::Story
                  : direct_sp00 ? Target::SP00Live
                  : direct_qual ? Target::SP00Qual
                                : Target::Title;
    const bool direct = target != Target::Title;
    const bool old = flags.has("old_menus.flag");
    const bool locked = amr::me_save_read_blocked(profile_dir);
    const bool requested = !direct || flags.has("real_menus.flag");
    amr::me_real_menus = amr::me_use_retail_title(direct, flags.has("real_menus.flag"), old, locked,
                                                 requested && !old && !locked && find_menu_pack());
    if (amr::me_real_menus) log(std::string("real menus: on, pack=") + menu_pack);
    else log(locked ? "save recovery: using built-in title" :
             old ? "real menus: off (old_menus.flag)" : !requested ? "real menus: direct boot, off"
                 : "real menus: menus.meup missing or unreadable, using built-in menus");
    amr::MeVitaSettings settings;
    if (!direct && amr::me_real_menus) {
        settings.bind(&profile, profile_dir, amr::me_languages_on_card(root));
        settings.installed = 1u;  // SP00 ships with the base installation.
        for (auto installed : chapters) settings.installed |= 1u << unsigned(installed);
        amr::me_vita_settings = &settings;
    }
    bool ok = true;
    const auto chapter_failed = [&] {
        const std::string id = target == Target::Story ? amr::me_chapter_id(chapter) : "SP00";
        log("chapter load failed: " + id + ", returning to title");
        order = {};
        resume_story = false;
        loading_map.clear();
        loading.reset();
        target = Target::Title;
        ok = true;
        run_title_screen(file, profile, chapters, chapter, loading, id, amr::MeText::ChapterFailed);
        loading.reset();
    };
    try {
        if (target == Target::Title && amr::me_real_menus) {
            SceCtrlData pad{};
            if (sceCtrlPeekBufferPositive(0, &pad, 1) > 0 && !amr::vita::use_real_title(amr::me_real_menus, pad.buttons)) {
                amr::me_real_menus = false;
                log("real menus: off for this launch (L+R)");
            }
        }
        // The only name of StartupMovies in the settings of the game, which are not read yet. Nobody may skip it.
        if (target == Target::Title && amr::me_real_menus) show_film(file, show, "StartupMovie", loading, amr::me_loading_banner(profile.language));
#ifdef ME_AUTO_PLAYER
        if (route_boot) {
            amr::me_fall_step = 1.f/60;
            amr::me_edge_push_stops_grab = false;
            amr::fall_holds = false;
            profile.perf_mode = amr::MePerfMode::Quality30;
            log("Flight route active");
            std::remove(route_done_path);
        }
#endif
        bool told = refused.empty();
        while (ok && target != Target::Exit) {
            if (amr::me_real_menus) show.language(profile.language);
            if (target == Target::Title && !std::exchange(told, true)) {
                std::string names;
                for (const auto& name : refused) names += (names.empty() ? "" : " ") + name;
                run_title_screen(file, profile, chapters, chapter, loading, names, amr::MeText::OtherChapter);
                loading.reset();
            }
            if (target == Target::Title && amr::me_real_menus) {
                order = {};
                if (run_real_title(file, profile, loading, order, show)) obey(target);
                else {
                    amr::me_vita_settings = nullptr;
                    amr::me_real_menus = false;
                }
                finish_saves(file);
                continue;
            }
            if (target == Target::Title) {
                const auto action = run_title_screen(file, profile, chapters, chapter, loading);
                if (action == amr::MeHudAction::StartSP00) target = Target::SP00Live;
                else if (action == amr::MeHudAction::StartSP01) {
                    chapter = amr::MeChapter::SP01;
                    target = Target::Story;
                } else if (action == amr::MeHudAction::StartChapter) {
                    target = Target::Story;
                } else if (action == amr::MeHudAction::Continue) {
                    chapter = profile.current_chapter;
                    resume_story = chapter != amr::MeChapter::SP00;
                    if (resume_story && !has_chapter(chapters, chapter)) {
                        resume_story = false;
                        report(file, "Story Continue unavailable: stage missing");
                        tell_absent(amr::NameTable::lower(amr::me_chapter_id(chapter)));
                        continue;
                    }
                    target = resume_story ? Target::Story : Target::SP00Live;
                } else {
                    target = Target::Exit;
                }
                continue;
            }
            const auto before_launch = profile;
            std::optional<ChapterMount> mounted;
            if (target == Target::Story) {
                try {
                    mounted.emplace(root, chapter);
                } catch (const std::exception& e) {
                    std::fprintf(file, "chapter mount failed: %s\n", e.what());
                    if (replay || route_boot) { ok = false; break; }
                    chapter_failed();
                    continue;
                }
            }
            // Without any voices a chapter cannot start: the player reads why, and is back at the main menu.
            if (target != Target::SP00Qual && !replay && !route_boot) {
                const char* id = target == Target::Story ? amr::me_chapter_id(chapter) : "SP00";
                if (const auto missing = amr::me_missing_voices(root, id, profile.language); !missing.empty()) {
                    report(file, "no voices: " + missing);
                    run_title_screen(file, profile, chapters, chapter, loading, missing);
                    loading.reset();  // the picture of the chapter that does not come
                    order = {};
                    resume_story = false;
                    target = Target::Title;
                    continue;
                }
            }
            if (std::exchange(order.opening_film, false)) show_film(file, show, show.films.story_film(order.map), loading, amr::me_loading_banner(profile.language), order.opening_words,
                          amr::me_language_code(profile.language));
            // Direct boot flags bypass the title renderer.
            if (!loading.ready()) {
                loading.start_us = sceKernelGetProcessTimeWide();
                scene_log = file;
                amr::vita::Renderer renderer;
                if (renderer.init(960, 544, render_log))
                    renderer.show_loading(loading, amr::me_loading_banner(profile.language));
                renderer.shutdown();
                scene_log = nullptr;
            }
            amr::MeHudAction exit_action = amr::MeHudAction::None;
            try {
                if (target == Target::Story) {
                    log("SP01 live stick mode");
                    ok = render_story(file, profile, chapter, chapters, &exit_action, loading, resume_story, replay, route_boot, order);
                    resume_story = false;
                    log(ok ? "SP01 renderer finished" : "SP01 renderer failed");
                } else if (target == Target::SP00Live) {
                    // Tutorial practice updates its own progress at pause and
                    // completion. Keep Continue on the current story checkpoint.
                    log("SP00 live stick mode");
                    ok = render_sp00(file, true, profile, &exit_action, loading, order, replay, route_boot);
                    log(ok ? "SP00 renderer finished" : "SP00 renderer failed");
                } else {
                    log("SP00 loader / fixed views");
                    ok = render_sp00(file, false, profile, &exit_action, loading, order);
                    log(ok ? "SP00 renderer finished" : "SP00 renderer failed");
                }
            } catch (const amr::VmError& error) {
                log("chapter VM error: " + error.message);
                ok = false;
            } catch (const std::exception& error) {
                log(std::string("chapter exception: ") + error.what());
                ok = false;
            }
            amr::exit_step = nullptr;
            scene_log = nullptr;
            finish_saves(file);
            if (amr::recover_chapter_failure(ok, target == Target::Story || target == Target::SP00Live,
                                             direct || replay || route_boot)) {
                mounted.reset();
                if (!amr::me_real_menus) profile = before_launch;
                chapter_failed();
                continue;
            }
            if (!ok || replay || route_boot) break;
            if (order) obey(target);
            else if (exit_action == amr::MeHudAction::QuitToMenu) target = Target::Title;
            else if (exit_action == amr::MeHudAction::StartChapter) {
                chapter = profile.current_chapter;
                resume_story = true;
                target = Target::Story;
            } else if (exit_action == amr::MeHudAction::Restart) continue;
            else target = Target::Exit;
        }
    } catch (const amr::VmError& error) {
        ok = false;
        log("VM error: " + error.message);
    } catch (const std::exception& error) {
        ok = false;
        log(std::string("exception: ") + error.what());
    }
    amr::me_vita_settings = nullptr;
    loading.still();
    sound.shutdown();
    close_log();
#ifdef ME_AUTO_PLAYER
    // The last file of the run. Whoever collects the others can wait for it
    // and never reads one that is still open here.
    if (route_boot)
        if (auto* done = std::fopen(route_done_path, "wb")) std::fclose(done);
#endif
    if (!ok) return 1;
    if (replay || route_boot) return 0;
    // Keep the world resident for sampling until the user exits the title.
    while (true) sceKernelDelayThread(250000);
}
