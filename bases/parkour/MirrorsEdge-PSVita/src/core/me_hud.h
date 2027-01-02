#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "me_fade.h"
#include "me_popup.h"
#include "config.h"
#include "me_save.h"
#include "me_texts.h"

namespace amr {

const char* me_language_name(MeHudLanguage language);

class MeUiPack;
class AudioRuntime;
class AudioMixer;
class Kismet;

enum class MeHudMenu { None, Pause, Main, Objectives, Options, Complete, Message };
enum class MeHudKey { Up, Down, Left, Right, Cross, Circle, Start, Select };
enum class MeHudAction {
    None, Pause, Resume, LastCheckpoint, Restart, Language, QuitToMenu, StartSP00, StartSP01, Objectives,
    Continue, Options, PerformanceMode, OptionChanged, StartChapter, RetrySave, PlayOffline, ResetSave
};

struct MeHudState {
    enum class Reticle { Off, Dot };
    Reticle reticle = Reticle::Dot;
    // Keep the profile choice intact during zoom. If the sight could not be loaded, give it a centre mark.
    bool scope = false, scope_drawn = false;
    bool show_reticle() const { return !dying && (scope ? !scope_drawn : reticle == Reticle::Dot); }
    MeHudLanguage language = MeHudLanguage::INT;
    MeHudMenu menu = MeHudMenu::None;
    int selection = 0;
    std::string title, prompt, subtitle, objective, checkpoint;
    std::vector<std::string> items;
    uint32_t prompt_ms = 0, subtitle_ms = 0;
    uint32_t save_toast_ms = 0;
    bool save_failed = false;  // what the toast says
    float health_ratio = 1.0f;
    float hit_flash = 0.0f;
    float death_fade = 0.0f;
    bool dying = false;
    bool disarm_window = false;
    float reaction_ratio = 0.0f;
    bool enemy_targeted = false;
    MeReticleMark mark;
    float save_spin_deg = 0.0f;
    bool loading = false;  // TdUIScene_LoadIndicator with LoadingLevelMessage
    float fade = 0.0f;     // of the game, over the effects of the picture that this HUD draws
    bool covered = false;  // by the white picture of a reload
    std::string chapter_id;
    MePopUp popup;
};

// Solid spans in a 960x544 top-left canvas, straight 0xRRGGBBAA in painter's
// order. The same list can feed a software overlay or a GXM quad batch.
struct MeHudRect {
    int16_t x, y, w, h;
    uint32_t rgba;
};

// One textured sprite in the same 960x544 painter's-order canvas. UVs are
// normalized; rotation is clockwise around the normalized pivot in the quad.
struct MeHudSprite {
    float x = 0, y = 0, w = 0, h = 0;
    float u0 = 0, v0 = 0, u1 = 1, v1 = 1;
    uint32_t rgba = 0xffffffff;
    uint16_t texture_id = 0xffff;
    float rotation_deg = 0.0f;
    float pivot_x = 0.5f, pivot_y = 0.5f;
};

class MeHud {
public:
    // Copy just the HUD sections. No references to the runtime or its VM.
    MeHud(const ConfigDb& db, MeHudLanguage language);
    void load_catalog(const ConfigDb& db, MeHudLanguage language);
    const MeHudState& state() const { return state_; }
    // Those that the row of our options goes through: what is on the card.
    void set_languages(std::vector<MeHudLanguage> on_card) { languages_ = std::move(on_card); }
    void set_reticle(MeHudState::Reticle mode) { state_.reticle = mode; }
    void set_progress(const std::string& objective, const std::string& checkpoint);
    // TdTutorialMessages key or TdTuContent MCDesc[n]. Zero holds until cleared.
    bool prompt(const std::string& key, uint32_t duration_ms = 0);
    void clear_prompt();
    // SoundNodeWave export name (without class) or Subtitles.SceneXX[n].
    // Cue times are offsets; the caller supplies the end of the sound/line.
    bool voice(const std::string& wave, uint32_t duration_ms);
    bool caption(const std::string& key, uint32_t duration_ms);
    void observe_captions(AudioRuntime& audio);
    void sync_captions(const AudioMixer& mixer, const Kismet* sequence);
    void stop_subtitles();
    void tick(uint32_t elapsed_ms);
    void main_menu(bool sp01_available, bool flight_available = false);
    // Reconcile the checkpoint on return from play without losing session-only options.
    void saved_title(bool sp01_available, std::vector<MeChapter> chapters);
    // One row for the installed chapters after the prologue; Left and Right change it.
    void main_menu(bool sp01_available, std::vector<MeChapter> chapters, bool has_save = true);
    MeChapter chosen_chapter() const { return chapters_.at(chapter_); }
    // ActiveMovementChallenge is a script enum, not a completion counter.
    void tutorial_challenge_started(uint8_t challenge);
    void tutorial_move_changed(uint8_t challenge, uint8_t move);
    void chapter_complete(MeChapter chapter);
    void enter_game();
    // A page of its own that says `text`, then `detail`. Cross, circle and start answer QuitToMenu.
    void message(MeText text, const std::string& detail);
    void set_resume_only(bool value) { resume_only_ = value; refresh_menu(); }
    void set_checkpoint_available(bool value) { checkpoint_available_ = value; refresh_menu(); }
    void set_health_ratio(float value);
    void set_hit_flash(float value);
    // No reticle and no disarm sign. The picture of a death is an effect of the game (core/me_fade.h).
    void set_dying(bool dying);
    // The black overlay of ME_WHITE_FADES_OFF.
    void update_death(bool dying, float seconds, float speed);
    void checkpoint_blackout();
    // UnDisplayDeath of a respawn: the fade of the game opens the picture.
    void clear_death();
    // After the health, the hit and the reaction time of the frame.
    void set_screen_fade(const MeScreenFade& fade);
    void set_disarm_window(bool open) { state_.disarm_window = open; }
    void set_reaction_ratio(float value);
    void set_pop_up(MePopUp message) { state_.popup = std::move(message); }
    void set_scope(bool requested, bool drawn) { state_.scope = requested; state_.scope_drawn = drawn; }
    void set_reticle_mark(MeReticleMark mark) { state_.mark = mark; }
    void set_enemy_targeted(bool value) { state_.enemy_targeted = value; }
    void set_save_spin_deg(float value) { state_.save_spin_deg = value; }
    // The world stands still for the levels: only the ring of the panel moves.
    void set_loading(bool on) { state_.loading = on; }
    void tick_loading(uint32_t elapsed_ms);
    void set_chapter_id(std::string value) {
        state_.chapter_id = std::move(value);
        if (state_.menu == MeHudMenu::Objectives) refresh_menu();
    }
    MeHudAction press(MeHudKey pressed_edge);
    void draw(std::vector<MeHudRect>& out) const;
    // Textured retail path. False means the pack lacks the minimum fonts or
    // sprites and the caller should keep the legacy vector-only overlay.
    bool draw_textured(const MeUiPack& pack, std::vector<MeHudSprite>& out) const;
    static std::string button(const std::string& action_or_key, MeHudLanguage language, bool shoulders_swapped = false);
    // The hints name the shoulder that does the action in the controller type of the player.
    void set_shoulders_swapped(bool swapped) {
        if (shoulders_swapped_ == swapped) return;
        shoulders_swapped_ = swapped;
        refresh_prompt();
    }

    // Optional persistent-profile UX. Binding is non-owning and deliberately
    // opt-in: an unbound HUD keeps the exact legacy menu shape used by the
    // original runtime tests. With a directory, option edits are written
    // through me_save.cpp immediately and notify_saved() confirms success.
    void bind_profile(MeProfile* profile, std::string save_dir = {});
    MeProfile* profile() { return profile_; }
    const MeProfile* profile() const { return profile_; }
    const std::string& save_dir() const { return save_dir_; }
    const std::string& save_error() const { return save_error_; }
    void notify_saved(uint32_t duration_ms);
    void notify_save_failed(uint32_t duration_ms, std::string error);

private:
    struct Catalog {
        std::array<std::string, 11> labels;
        std::array<std::string, 4> challenges;
        std::map<MeChapter, std::vector<std::string>> objectives;
        ConfigSection tutorial, legacy, feedback, captions;
        ConfigFile voices;
        bool loaded = false;
    };
    struct Cue { uint32_t at; std::string text; };
    MeHudState state_;
    Catalog catalogs_[kMeLanguages];
    std::vector<MeHudLanguage> languages_{MeHudLanguage::FRA, MeHudLanguage::INT};
    std::string prompt_key_, subtitle_key_;
    bool sp01_ = false, caption_ = false;
    std::vector<MeChapter> chapters_;
    size_t chapter_ = 0;
    bool live_caption_ = false;
    uint32_t legacy_instance_ = 0;
    int legacy_leaf_ = -1;
    bool resume_only_ = false;
    bool checkpoint_available_ = false;
    bool tutorial_progress_dirty_ = false;
    bool wallrun_hint_ = false;
    bool shoulders_swapped_ = false;
    std::vector<Cue> cues_;
    uint32_t position_ = 0, duration_ = 0;
    float blackout_hold_ = 0.f;
    bool has_save_ = true, title_read_failed_ = false;
    std::string save_notice_;
    MeProfile* profile_ = nullptr;
    std::string save_dir_, save_error_;
    MeHudMenu options_return_ = MeHudMenu::Main;
    std::vector<MeHudAction> menu_actions_;
    const Catalog& catalog() const { return catalogs_[int(state_.language)]; }
    void refresh_menu();
    MeHudLanguage next_language(bool forward) const;
    bool refresh_prompt();
    bool refresh_subtitles();
    void retire_cues();
    void select_cue();
    void apply_profile_identity();
    void enter_options();
    void leave_options();
    MeHudAction edit_option(int row, bool increase);
    bool persist_options();
};

}  // namespace amr
