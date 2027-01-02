#include "me_hud.h"

#include "me_ui_pack.h"
#include "me_texts.h"
#include "audio_runtime.h"
#include "me_campaign.h"
#include "kismet.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <string_view>
#include <utility>

namespace amr {
namespace {
uint32_t caption_ms(double seconds) {
    if (!std::isfinite(seconds) || seconds <= 0.) return 0;
    if (seconds >= double(UINT32_MAX) / 1000.) return UINT32_MAX;
    return uint32_t(std::max(1., std::round(seconds * 1000.)));
}

constexpr const char* kLanguageNames[kMeLanguages] = {"Français", "English", "Deutsch", "Español", "Italiano",
                                                      "Polski", "Русский", "Čeština", "Magyar", "Português"};

enum Label { Pause, Resume, Checkpoint, Restart, Language, Quit, Main, Training, Prologue, Objectives, Loading };

const char* default_label(Label id, MeHudLanguage language) {
    const bool fr = language == MeHudLanguage::FRA;
    switch (id) {
        case Pause: return fr ? "JEU EN PAUSE" : "GAME PAUSED";
        case Resume: return fr ? "REPRENDRE" : "RESUME GAME";
        case Checkpoint: return fr ? "DERNIER POINT DE CONTRÔLE" : "LOAD CHECKPOINT";
        case Restart: return fr ? "REDÉMARRER" : "RESTART";
        case Language: return fr ? "LANGUE" : "LANGUAGE";
        case Quit: return fr ? "QUITTER" : "QUIT";
        case Main: return fr ? "HISTOIRE" : "STORY";
        case Training: return fr ? "ENTRAÎNEMENT" : "TRAINING";
        case Prologue: return fr ? "LE FIL" : "THE EDGE";
        case Objectives: return fr ? "OBJECTIFS" : "OBJECTIVES";
        case Loading: return fr ? "CHARGEMENT DU NIVEAU" : "LOADING LEVEL";
    }
    return "";
}

std::string unquote(const std::string& text) {
    if (text.size() < 2 || text.front() != '"' || text.back() != '"') return text;
    return text.substr(1, text.size() - 2);
}

std::string expand(const std::string& text, MeHudLanguage language, bool shoulders_swapped) {
    std::string out, previous;
    for (size_t i = 0; i < text.size();) {
        if (text.compare(i, 9, "%SixAxis_") == 0) {
            const auto end = text.find('%', i + 1);
            if (end != std::string::npos) { i = end + 1; continue; }
        }
        if (text.compare(i, 21, "<StringAliasBindings:") == 0 || text.compare(i, 16, "<StringAliasMap:") == 0) {
            const auto from = text.find(':', i) + 1, end = text.find('>', from);
            if (end != std::string::npos) {
                auto label = MeHud::button(text.substr(from, end - from), language, shoulders_swapped);
                // PC ships separate keyboard, mouse and stick tags for one gesture.
                if (label != previous) out += label;
                previous = std::move(label);
                i = end + 1;
                continue;
            }
        }
        if (text[i] != ' ') previous.clear();
        if (text.compare(i, 2, "\\n") == 0) { out += '\n'; i += 2; }
        else if (text[i] == ' ' && !out.empty() && out.back() == ' ') ++i;
        else out += text[i++];
    }
    return out;
}
}  // namespace

std::string MeHud::button(const std::string& key, MeHudLanguage language, bool shoulders_swapped) {
    const std::string_view name = key.compare(0, 4, "GBA_") == 0 ? std::string_view(key).substr(4) : key;
    if (name == "Jump" || name == "SpaceBar" || name == "XboxTypeS_LeftShoulder")
        return shoulders_swapped ? "[R]" : "[L]";
    if (name == "Crouch" || name == "LeftShift" || name == "XboxTypeS_LeftTrigger")
        return shoulders_swapped ? "[L]" : "[R]";
    const auto named = [&](MeText text) { return std::string("[") + me_text(text, language) + "]"; };
    if (name == "ZoomWeapon") return named(MeText::Up);
    if (name == "Accept" || name == "Use" || name == "E" || name == "XboxTypeS_A") return named(MeText::Cross);
    if (name == "Cancel" || name == "LookAt" || name == "LeftAlt" || name == "XboxTypeS_B") return named(MeText::Circle);
    if (name == "Fire" || name == "LeftMouseButton" || name == "XboxTypeS_RightTrigger") return named(MeText::Square);
    if (name == "SwitchWeapon" || name == "RightMouseButton" || name == "XboxTypeS_Y") return named(MeText::Triangle);
    if (name == "LookBehind" || name == "Q" || name == "XboxTypeS_RightShoulder") return named(MeText::Right);
    if (name == "ReactionTime" || name == "R" || name == "XboxTypeS_X") return named(MeText::Left);
    if (name == "InGameMenu" || name == "TAB" || name == "XboxTypeS_Back") return "[SELECT]";
    if (name == "MoveForward" || name == "Backward" || name.substr(0, 6) == "Strafe") return named(MeText::LeftStick);
    if (name.substr(0, 4) == "Look" || name.substr(0, 4) == "Turn") return named(MeText::RightStick);
    return "[" + std::string(name) + "]";
}

const char* me_language_name(MeHudLanguage language) {
    return kLanguageNames[int(language)];
}

MeHud::MeHud(const ConfigDb& db, MeHudLanguage language) {
    state_.language = language;
    // Even before a localization database is loaded, both menu catalogs carry
    // the port's built-in strings. `loaded` still means real config sections
    // were copied; options can therefore switch language without ever facing
    // an empty fallback catalog.
    for (int i = 0; i < kMeLanguages; ++i)
        for (int id = 0; id < int(catalogs_[i].labels.size()); ++id)
            catalogs_[i].labels[id] = default_label(Label(id), MeHudLanguage(i));
    load_catalog(db, language);
}

void MeHud::load_catalog(const ConfigDb& db, MeHudLanguage language) {
    auto& c = catalogs_[int(language)];
    c = {};
    auto label = [&](Label id, const char* section, const char* key, const char* file = "TdGameUI") {
        const auto* s = db.section(file, section);
        const auto* k = s ? s->find(key) : nullptr;
        c.labels[id] = k ? unquote(k->value) : default_label(id, language);
    };
    label(Pause, "TdPause", "GamePausedText");
    label(Resume, "TdPause", "ResumeGameText");
    label(Checkpoint, "TdSPPause", "LoadCheckpointText");
    label(Restart, "TdTutorialPause", "RestartText");
    label(Language, "TpCreateAccount", "FieldName_language");
    label(Quit, "TdPause", "QuitText");
    label(Main, "TdMainMenu", "StoryCaptionText");
    label(Training, "TrainingArea UIDataProvider_TdMaps", "MapName", "TdGame");
    label(Prologue, "SP01a UIDataProvider_TdMaps", "MapName", "TdGame");
    label(Objectives, "TdTrainingChallenges", "TitleText");
    label(Loading, "TdUIScene_LoadIndicator", "LoadingLevelMessage", "TdGame");
    // The map and its two objective providers are separate localization sections.
    // The files use both OBJ_n and OBJn, and their section order changes with the language.
    for (size_t i = size_t(MeChapter::SP01b); i < std::size(kMeChapterIds); ++i) {
        const std::string id = kMeChapterIds[i];
        auto& page = c.objectives[MeChapter(i)];
        auto title = localize(db, id + " UIDataProvider_TdMaps", "MapName", "TdGame");
        page.push_back(title.empty() ? id : title);
        for (char part : {'A', 'B'}) {
            const auto key = id.substr(3, 1) + part + " UIDataProvider_TdGameObjectiveProvider";
            auto text = localize(db, "OBJ_" + key, "FriendlyName", "TdGame");
            if (text.empty()) text = localize(db, "OBJ" + key, "FriendlyName", "TdGame");
            if (!text.empty()) page.push_back(std::move(text));
        }
    }
    for (size_t i = 0; i < c.challenges.size(); ++i) {
        const auto section = "CHALLENGE" + std::to_string(i + 1) + " UIDataProvider_TdTutorialChallenge";
        if (const auto* s = db.section("TdGame", section))
            if (const auto* title = s->find("FriendlyName")) c.challenges[i] = unquote(title->value);
    }
    if (auto* s = db.section("TdGameUI", "TdTutorialMessages")) c.tutorial = *s;
    if (auto* s = db.section("TdTuContent", "TdTutorialMessage")) c.legacy = *s;
    if (auto* s = db.section("TdTuContent", "TdTutorialFeedbackMessage")) c.feedback = *s;
    if (auto* s = db.section("Subtitles", "Subtitles")) c.captions = *s;
    if (auto* f = db.localization_file("A_VO_SP00")) c.voices = *f;
    c.loaded = true;
    if (profile_ && profile_->language == language) state_.language = language;
    if (state_.language == language) {
        refresh_prompt();
        refresh_subtitles();
        refresh_menu();
    }
}

void MeHud::set_progress(const std::string& objective, const std::string& checkpoint) {
    state_.objective = objective;
    state_.checkpoint = checkpoint;
}

void MeHud::set_health_ratio(float value) {
    state_.health_ratio = std::max(0.0f, std::min(1.0f, value));
}

void MeHud::set_hit_flash(float value) {
    state_.hit_flash = std::max(0.0f, std::min(1.0f, value));
}

void MeHud::checkpoint_blackout() {
    state_.dying = true;
    state_.disarm_window = false;
    state_.death_fade = 1.f;
    blackout_hold_ = .25f;
}

void MeHud::clear_death() {
    state_.dying = state_.disarm_window = false;
    state_.death_fade = blackout_hold_ = 0.f;
}

void MeHud::set_dying(bool dying) {
    state_.dying = dying;
    if (dying) state_.disarm_window = false;
}

void MeHud::update_death(bool dying, float seconds, float speed) {
    // DisplayDeath initializes DeathAmount to 0.25. Keep the last value
    // across the unpossessed interval and reveal the new pawn gradually.
    if (blackout_hold_ > 0.f) {
        blackout_hold_ = std::max(0.f, blackout_hold_ - seconds);
        return;
    }
    if (dying && !state_.dying) state_.death_fade = 0.25f;
    set_dying(dying);
    const float step = std::max(0.f, seconds) * (dying ? speed : 3.f);
    state_.death_fade = std::clamp(state_.death_fade + (dying ? step : -step), 0.f, 1.f);
}

float damage_amount(const MeHudState& state) {
    const float low_health = std::max(0.0f, 0.85f - state.health_ratio) / 0.85f;
    return std::min(1.0f, state.hit_flash + low_health * 0.45f);
}

void MeHud::set_screen_fade(const MeScreenFade& fade) {
    state_.covered = fade.movie;
    // Only when it changes what is drawn here: another state builds the HUD again.
    const bool effects = state_.death_fade > 0.f || state_.reaction_ratio > .01f || damage_amount(state_) > .01f;
    state_.fade = effects ? fade.amount : 0.f;
}

void MeHud::set_reaction_ratio(float value) {
    state_.reaction_ratio = std::max(0.0f, std::min(1.0f, value));
}

bool MeHud::refresh_prompt() {
    const auto& c = catalog();
    for (auto* section : {&c.tutorial, &c.legacy, &c.feedback}) {
        if (const auto* key = section->find(prompt_key_)) {
            if (wallrun_hint_ && key == section->find("VJumpGrab")) {
                const auto jump = button("Jump", state_.language, shoulders_swapped_);
                const auto turn = button("LookBehind", state_.language);
                state_.prompt.clear();
                for (const char* at = me_text(MeText::WallrunHint, state_.language); *at; ++at) {
                    if (*at == '%') state_.prompt += *++at == '1' ? jump : turn;
                    else state_.prompt += *at;
                }
            } else {
                state_.prompt = expand(unquote(key->value), state_.language, shoulders_swapped_);
            }
            return true;
        }
    }
    clear_prompt();
    return false;
}

bool MeHud::prompt(const std::string& key, uint32_t duration_ms) {
    prompt_key_ = key;
    state_.prompt_ms = duration_ms;
    return refresh_prompt();
}

void MeHud::clear_prompt() {
    prompt_key_.clear();
    state_.prompt.clear();
    state_.prompt_ms = 0;
}

void MeHud::observe_captions(AudioRuntime& audio) {
    // Binding a new generation retires any old bank's instance IDs.
    stop_subtitles();
    audio.set_caption_observer([this](const AudioMixer& mixer, const Kismet* sequence) {
        sync_captions(mixer, sequence);
    });
    // Legacy banks lack VST1. Only a successful catalog lookup takes
    // ownership, so a simultaneous keyless voice cannot stop this line.
    audio.set_voice_observer([this, &audio](const AudioMixer::Event& e) {
        if (e.kind == AudioMixer::Event::Kind::Start) {
            if (e.subtitle.suppressed || e.instance < audio.mixer().first_caption_instance() ||
                e.wave.compare(0, 10, "A_VO_SP00.") ||
                audio.mixer().captions().find(e.package + "|" + e.wave).count()) return;
            if (voice(e.wave.substr(e.wave.find_last_of('.') + 1), caption_ms(e.duration))) {
                legacy_instance_ = e.instance;
                legacy_leaf_ = e.leaf;
            }
        } else if (e.instance == legacy_instance_ && (e.leaf < 0 || e.leaf == legacy_leaf_)) {
            retire_cues();
        }
    });
}

void MeHud::sync_captions(const AudioMixer& mixer, const Kismet* sequence) {
    if (legacy_instance_ && legacy_instance_ < mixer.first_caption_instance()) retire_cues();
    const auto* action = sequence ? sequence->subtitle() : nullptr;
    // FSubtitleManager 00F95B34: the option hides all but the translation of a sign.
    const bool off = (profile_ && !profile_->subtitles_enabled) || (sequence && sequence->subtitles_forced_off());
    if (off && !(action && action->translation)) {
        stop_subtitles();
        return;
    }
    const auto* language = me_language_code(state_.language);
    const auto bank = mixer.captions().language();
    const auto wave = bank == language && !off ? mixer.caption() : AudioMixer::Caption{};
    std::string_view text = wave.text;
    float remaining = wave.remaining;
    // Explicit actions win ties. Their clock is the sequence clock, not the
    // voice clock. A covered voice can become visible again at its current key.
    if (sequence && (bank.empty() || bank == language)) {
        if (action && action->priority >= wave.priority &&
            action->text.find_first_not_of(" \t\r\n") != std::string::npos) {
            text = action->text;
            remaining = sequence->subtitle_remaining(*action);
        }
    }
    if (!text.empty()) {
        live_caption_ = true;
        state_.subtitle.assign(text.data(), text.size());
        state_.subtitle_ms = caption_ms(remaining);
    } else if (live_caption_) {
        live_caption_ = false;
        select_cue();
    }
}

bool MeHud::voice(const std::string& wave, uint32_t duration_ms) {
    if (!duration_ms || (profile_ && !profile_->subtitles_enabled)) return false;
    const auto* section = catalog().voices.section(wave + " SoundNodeWave");
    if (!section) return false;
    std::vector<Cue> next;
    for (const auto& k : section->keys) {
        float seconds = 0;
        if (k.key.compare(0, 10, "Subtitles[") != 0 || !k.read_float(&seconds, "Time") ||
            !std::isfinite(seconds) || seconds < 0 || seconds * 1000.0 >= duration_ms) continue;
        const auto pos = k.value.find("Text=\"");
        if (pos == std::string::npos) continue;
        std::string line;
        size_t i = pos + 6;
        for (; i < k.value.size() && k.value[i] != '"'; ++i) {
            if (k.value[i] == '\\' && i + 1 < k.value.size()) {
                ++i;
                line += k.value[i] == 'n' ? '\n' : k.value[i];
            } else line += k.value[i];
        }
        if (i == k.value.size()) continue;
        if (line.find_first_not_of(" \t") == std::string::npos) line.clear();
        next.push_back({uint32_t(std::llround(seconds * 1000.0)), std::move(line)});
    }
    std::stable_sort(next.begin(), next.end(), [](const Cue& a, const Cue& b) { return a.at < b.at; });
    if (next.empty()) return false;
    cues_ = std::move(next);
    subtitle_key_ = wave;
    duration_ = duration_ms;
    position_ = legacy_instance_ = 0;
    caption_ = live_caption_ = false;
    select_cue();
    return true;
}

bool MeHud::caption(const std::string& key, uint32_t duration_ms) {
    if (!duration_ms || (profile_ && !profile_->subtitles_enabled)) return false;
    const auto* line = catalog().captions.find(key);
    if (!line) return false;
    cues_ = {{0, unquote(line->value)}};
    subtitle_key_ = key;
    duration_ = duration_ms;
    position_ = legacy_instance_ = 0;
    live_caption_ = false;
    caption_ = true;
    select_cue();
    return true;
}

bool MeHud::refresh_subtitles() {
    const auto at = position_, owner = legacy_instance_;
    if (!(caption_ ? caption(subtitle_key_, duration_) : voice(subtitle_key_, duration_))) {
        stop_subtitles();
        return false;
    }
    legacy_instance_ = owner;
    position_ = at;
    select_cue();
    return true;
}

void MeHud::select_cue() {
    state_.subtitle.clear();
    uint32_t end = duration_;
    for (const auto& cue : cues_) {
        if (cue.at > position_) { end = cue.at; break; }
        state_.subtitle = cue.text;
    }
    state_.subtitle_ms = end - position_;
}

void MeHud::retire_cues() {
    if (!live_caption_) {
        stop_subtitles();
        return;
    }
    cues_.clear();
    subtitle_key_.clear();
    legacy_instance_ = position_ = duration_ = 0;
}

void MeHud::stop_subtitles() {
    live_caption_ = false;
    legacy_instance_ = 0;
    cues_.clear();
    subtitle_key_.clear();
    state_.subtitle.clear();
    position_ = duration_ = state_.subtitle_ms = 0;
}

void MeHud::tick_loading(uint32_t elapsed_ms) {
    state_.save_spin_deg = std::fmod(state_.save_spin_deg + elapsed_ms * 0.18f, 360.0f);
}

void MeHud::tick(uint32_t elapsed_ms) {
    state_.hit_flash = std::max(0.0f, state_.hit_flash - elapsed_ms * 0.0014f);
    if (state_.save_toast_ms) {
        state_.save_spin_deg = std::fmod(state_.save_spin_deg + elapsed_ms * 0.18f, 360.0f);
        if (elapsed_ms >= state_.save_toast_ms) state_.save_toast_ms = 0;
        else state_.save_toast_ms -= elapsed_ms;
    }
    if (state_.menu != MeHudMenu::None) return;
    if (state_.prompt_ms) {
        if (elapsed_ms >= state_.prompt_ms) clear_prompt();
        else state_.prompt_ms -= elapsed_ms;
    }
    if (!duration_) return;
    if (elapsed_ms >= duration_ - position_) {
        retire_cues();
        return;
    }
    position_ += elapsed_ms;
    if (live_caption_) return;
    if (elapsed_ms >= state_.subtitle_ms) select_cue();
    else state_.subtitle_ms -= elapsed_ms;
}

MeHudLanguage MeHud::next_language(bool forward) const {
    const auto here = std::find(languages_.begin(), languages_.end(), state_.language);
    if (languages_.empty()) return state_.language;
    if (here == languages_.end()) return languages_.front();
    const size_t n = languages_.size();
    return languages_[(size_t(here - languages_.begin()) + (forward ? 1 : n - 1)) % n];
}

void MeHud::message(MeText text, const std::string& detail) {
    enter_game();
    state_.menu = MeHudMenu::Message;
    state_.title = me_text(text, state_.language);
    state_.items = {detail, std::string("[") + me_text(MeText::Cross, state_.language) + "]  " + me_text(MeText::MainMenu, state_.language)};
    state_.selection = 0;
}

void MeHud::refresh_menu() {
    if (state_.menu == MeHudMenu::Message) return;
    const auto& labels = catalog().labels;
    const bool fr = state_.language == MeHudLanguage::FRA;
    state_.items.clear();
    state_.title.clear();
    menu_actions_.clear();
    auto add = [&](const std::string& item, MeHudAction action) {
        state_.items.push_back(item);
        menu_actions_.push_back(action);
    };
    if (state_.menu == MeHudMenu::Complete) {
        const bool tutorial = state_.chapter_id == "SP00";
        state_.title = tutorial ? (fr ? "ENTRAÎNEMENT TERMINÉ" : "TRAINING COMPLETE")
                                : (fr ? "PROLOGUE TERMINÉ" : "PROLOGUE COMPLETE");
        add(tutorial ? (fr ? "Menu principal - Prologue" : "Main menu - Prologue")
                     : (fr ? "Menu principal" : "Main menu"), MeHudAction::QuitToMenu);
    } else if (state_.menu == MeHudMenu::Pause) {
        state_.title = labels[Pause];
        if (!profile_) {
            state_.items = {labels[Resume], labels[Checkpoint], labels[Restart],
                            labels[Language] + " : " + me_language_code(state_.language),
                            labels[Quit]};
            if (resume_only_) state_.items.resize(checkpoint_available_ ? 2 : 1);
            return;
        }
        add(labels[Resume], MeHudAction::Resume);
        if (checkpoint_available_) add(labels[Checkpoint], MeHudAction::LastCheckpoint);
        if (!resume_only_) add(labels[Restart], MeHudAction::Restart);
        add("Options", MeHudAction::Options);
        if (!resume_only_) add(labels[Quit], MeHudAction::QuitToMenu);
    } else if (state_.menu == MeHudMenu::Objectives) {
        MeChapter chapter{};
        state_.title = default_label(Objectives, state_.language);
        if (me_chapter_for_id(state_.chapter_id, chapter) && chapter >= MeChapter::SP01b) {
            const auto& pages = catalog().objectives;
            const auto page = pages.find(chapter);
            if (page != pages.end()) state_.items = page->second;
            else state_.items.push_back(state_.chapter_id);
        } else if (chapter == MeChapter::SP01 || state_.chapter_id == "SP01" || state_.chapter_id == "SP01B") {
            if (fr) {
                state_.items = {
                    "PROLOGUE - LE FIL : Livrer la valise",
                    "1. Rejoindre Celeste \xc3\xa0 la tour des communications",
                    "2. Passer la valise \xc3\xa0 Celeste",
                    "3. Fuir le toit",
                };
            } else {
                state_.items = {
                    "PROLOGUE - THE EDGE : Deliver the bag",
                    "1. Get to the communications tower to meet Celeste",
                    "2. Hand off the bag to Celeste",
                    "3. Escape the rooftop",
                };
            }
        } else {
            state_.title = labels[Objectives];
            for (const auto& title : catalog().challenges)
                if (!title.empty()) state_.items.push_back(title);
        }
        state_.items.push_back("[SELECT] " + labels[Resume]);
        state_.selection = int(state_.items.size()) - 1;
    } else if (state_.menu == MeHudMenu::Main) {
        std::string chapter;
        if (!chapters_.empty()) {
            const auto id = std::string(me_chapter_id(chosen_chapter()));
            const auto* spec = campaign::chapter_for_id(id);
            chapter = (fr ? "Chapitre " : "Chapter ") + std::string(1, id[3]) + (fr ? " : " : ": ") +
                      (spec ? spec->title : id);
            if (chapters_.size() > 1) chapter = "< " + chapter + " >";
        }
        if (!profile_) {
            state_.title = labels[Main];
            add("SP00  " + labels[Training], MeHudAction::StartSP00);
            if (sp01_) add("SP01  " + labels[Prologue], MeHudAction::StartSP01);
            if (!chapters_.empty()) add(chapter, MeHudAction::StartChapter);
            return;
        }
        state_.title = "MIRROR'S EDGE";
        const auto status = me_save_status(save_dir_);
        save_notice_.clear();
        if (status.offline || status.pending || (status.profile_locked && status.settings_locked))
            save_notice_ = me_text(MeText::NoSaving, state_.language);
        else if (status.profile_locked) save_notice_ = me_text(MeText::NoProgress, state_.language);
        else if (status.settings_locked) save_notice_ = me_text(MeText::NoSettings, state_.language);
        else if (title_read_failed_) save_notice_ = me_text(MeText::ReadFailed, state_.language);
        else if (status.recovered) save_notice_ = me_text(MeText::Recovered, state_.language);
        if (!status.offline && (title_read_failed_ || me_save_read_blocked(save_dir_))) {
            add(me_text(MeText::Retry, state_.language), MeHudAction::RetrySave);
            add(me_text(MeText::PlayOffline, state_.language), MeHudAction::PlayOffline);
            if (!status.pending && !status.has_profile && status.profile_locked)
                add(me_text(MeText::NewGame, state_.language), MeHudAction::ResetSave);
            else if (!status.pending && status.settings_locked)
                add(me_text(MeText::ResetFiles, state_.language), MeHudAction::ResetSave);
            if (status.pending || title_read_failed_ || (status.profile_locked && !has_save_)) return;
            // Keep the usable family available. Limit the list to the space
            // on the fallback title, even when both recovery actions exist.
            add(me_text(has_save_ ? MeText::Continue : MeText::NewGame, state_.language),
                has_save_ ? MeHudAction::Continue : MeHudAction::StartSP00);
            add("Options", MeHudAction::Options);
            return;
        }
        if (has_save_) add(me_text(MeText::Continue, state_.language), MeHudAction::Continue);
        else add(me_text(MeText::NewGame, state_.language), MeHudAction::StartSP00);
        std::string sp00 = fr ? "SP00 - Entraînement" : "SP00 - Training";
        if (profile_->sp00_completed) sp00 += " [OK]";
        add(sp00, MeHudAction::StartSP00);
        if (sp01_) add("SP01 - Prologue", MeHudAction::StartSP01);
        if (!chapters_.empty()) add(chapter, MeHudAction::StartChapter);
        add("Options", MeHudAction::Options);
    } else if (state_.menu == MeHudMenu::Options) {
        state_.title = "OPTIONS";
        if (!profile_) return;
        const bool quality = profile_->perf_mode == MePerfMode::Quality30;
        add((fr ? "Mode graphique : " : "Graphics mode : ") +
            std::string(quality ? (fr ? "Qualité (30 FPS)" : "Quality (30 FPS)")
                                : me_text(MeText::Unlocked, state_.language)),
            MeHudAction::PerformanceMode);
        const bool at_title = options_return_ == MeHudMenu::Main;
        add((fr ? "Langue : " : "Language : ") +
            (at_title ? std::string(kLanguageNames[int(state_.language)]) + " (" + me_language_code(state_.language) + ")"
                      : me_text(MeText::TitleOnly, state_.language)),
            MeHudAction::Language);
        add((fr ? "Sensibilité : " : "Sensitivity : ") +
            std::to_string(int(std::lround(profile_->look_sensitivity * 100.0f))) + "%",
            MeHudAction::OptionChanged);
        add((fr ? "Axe Y inversé : " : "Invert Y axis : ") +
            std::string(profile_->invert_y ? (fr ? "Oui" : "On") : (fr ? "Non" : "Off")),
            MeHudAction::OptionChanged);
        add((fr ? "Sous-titres : " : "Subtitles : ") +
            std::string(profile_->subtitles_enabled ? (fr ? "Oui" : "On") : (fr ? "Non" : "Off")),
            MeHudAction::OptionChanged);
        add((fr ? "Réticule : " : "Reticle : ") +
            std::string(profile_->reticle == MeReticle::Dot ? (fr ? "Point" : "Dot") : (fr ? "Aucun" : "Off")),
            MeHudAction::OptionChanged);
        add((fr ? "Volume audio : " : "Audio volume : ") +
            std::to_string(profile_->audio_volume) + "%", MeHudAction::OptionChanged);
        add((fr ? "Vérifier les mises à jour : " : "Check for Updates : ") +
            std::string(profile_->check_updates ? (fr ? "Oui" : "On") : (fr ? "Non" : "Off")),
            MeHudAction::OptionChanged);
    }
}

void MeHud::enter_game() {
    wallrun_hint_ = false;
    blackout_hold_ = 0.f;
    state_.death_fade = 0.f;
    state_.dying = state_.disarm_window = false;
    clear_prompt();
    stop_subtitles();
    set_progress({}, {});
    state_.menu = MeHudMenu::None;
    state_.selection = 0;
    refresh_menu();
}

void MeHud::tutorial_move_changed(uint8_t challenge, uint8_t move) {
    // A vertical turn (50) accepts the same buttons but the lesson checks
    // a lateral wall jump (12). Clarify the approach within the existing cue.
    if (challenge != 17 || move != 50 || wallrun_hint_) return;
    wallrun_hint_ = true;
    if (!prompt_key_.empty()) refresh_prompt();
}

void MeHud::tutorial_challenge_started(uint8_t challenge) {
    if (wallrun_hint_ && challenge && challenge != 17) {
        wallrun_hint_ = false;
        if (!prompt_key_.empty()) refresh_prompt();
    }
    if (!profile_) return;
    // Tutorial_p.Main_Sequence, including its fade, enable and delay links.
    // The opening ButtonTest (36), transition (0) and wildcard events are
    // not progress. Preserve enum values in existing v1 saves.
    static constexpr uint8_t course[] = {
        1, 2, 3, 5, 6, 8, 4, 9, 10, 11, 35, 12, 15, 17, 34, 18, 19, 37,
        23, 21, 24, 25, 26, 27, 30, 31, 33
    };
    const auto next = std::find(std::begin(course), std::end(course), challenge);
    if (next == std::end(course)) return;
    const auto best = std::find(std::begin(course), std::end(course), profile_->sp00_best_challenge);
    if (best != std::end(course) && next <= best) return;
    profile_->sp00_best_challenge = challenge;
    // Avoid two synchronous save-file replacements on the first frame of
    // each new obstacle. Flush at pause or at the real completion event.
    tutorial_progress_dirty_ = true;
}

void MeHud::chapter_complete(MeChapter chapter) {
    if (state_.menu == MeHudMenu::Complete) return;
    enter_game();
    state_.chapter_id = chapter == MeChapter::SP00 ? "SP00" : "SP01";
    if (profile_ && chapter == MeChapter::SP00) {
        profile_->sp00_completed = true;
        // Continue opens the prologue when installed. The title screen owns
        // the availability check and the switch between live renderers.
        if (profile_->current_chapter == MeChapter::SP00)
            profile_->current_chapter = MeChapter::SP01;
        persist_options();
    }
    state_.menu = MeHudMenu::Complete;
    refresh_menu();
}

void MeHud::saved_title(bool sp01_available, std::vector<MeChapter> chapters) {
    MeProfile saved;
    std::string why;
    const auto status = me_save_status(save_dir_);
    if (status.offline || status.profile_locked || status.pending) {
        title_read_failed_ = false;
        main_menu(sp01_available, std::move(chapters), status.has_profile);
        return;
    }
    const auto state = load_me_profile_state(save_dir_, saved, why);
    title_read_failed_ = !me_writable(state);
    if (profile_ && state == MeFileState::Good) {
        saved.language = profile_->language;
        saved.chosen_language = profile_->chosen_language;
        saved.check_updates = profile_->check_updates;
        *profile_ = std::move(saved);
        apply_profile_identity();
    }
    main_menu(sp01_available, std::move(chapters), state == MeFileState::Good);
}

void MeHud::main_menu(bool sp01_available, bool flight_available) {
    main_menu(sp01_available, flight_available ? std::vector<MeChapter>{MeChapter::SP01b} : std::vector<MeChapter>{});
}

void MeHud::main_menu(bool sp01_available, std::vector<MeChapter> chapters, bool has_save) {
    has_save_ = has_save;
    chapters_ = std::move(chapters);
    chapter_ = 0;
    for (size_t i = 0; profile_ && i < chapters_.size(); ++i)
        if (chapters_[i] == profile_->current_chapter) chapter_ = i;
    enter_game();
    sp01_ = sp01_available;
    state_.menu = MeHudMenu::Main;
    refresh_menu();
}

void MeHud::bind_profile(MeProfile* profile, std::string save_dir) {
    profile_ = profile;
    tutorial_progress_dirty_ = false;
    save_dir_ = std::move(save_dir);
    save_error_.clear();
    if (!profile_ && state_.menu == MeHudMenu::Options) state_.menu = options_return_;
    apply_profile_identity();
    refresh_menu();
}

void MeHud::apply_profile_identity() {
    if (!profile_) return;
    state_.language = profile_->language;
    state_.reticle = profile_->reticle == MeReticle::Dot ? MeHudState::Reticle::Dot
                                                         : MeHudState::Reticle::Off;
    refresh_prompt();
    refresh_subtitles();
}

void MeHud::notify_saved(uint32_t duration_ms) {
    state_.save_toast_ms = duration_ms;
    state_.save_failed = false;
}

void MeHud::notify_save_failed(uint32_t duration_ms, std::string error) {
    save_error_ = std::move(error);
    state_.save_toast_ms = duration_ms;
    state_.save_failed = true;
}

void MeHud::enter_options() {
    options_return_ = state_.menu == MeHudMenu::Pause ? MeHudMenu::Pause : MeHudMenu::Main;
    state_.menu = MeHudMenu::Options;
    state_.selection = 0;
    refresh_menu();
}

void MeHud::leave_options() {
    state_.menu = options_return_;
    state_.selection = 0;
    refresh_menu();
}

bool MeHud::persist_options() {
    if (!profile_) return false;
    if (save_dir_.empty()) return true;
    std::string error;
    if (!save_me_profile(save_dir_, *profile_, error)) {
        save_error_ = error;
        return false;
    }
    save_error_.clear();
    tutorial_progress_dirty_ = false;
    notify_saved(900);
    return true;
}

MeHudAction MeHud::edit_option(int row, bool increase) {
    using Action = MeHudAction;
    if (!profile_) return Action::None;
    const auto previous = *profile_;
    Action action = Action::OptionChanged;
    switch (row) {
        case 0:
            profile_->perf_mode = profile_->perf_mode == MePerfMode::Performance60
                ? MePerfMode::Quality30 : MePerfMode::Performance60;
            action = Action::PerformanceMode;
            break;
        case 1:
            if (options_return_ != MeHudMenu::Main) return Action::None;
            profile_->language = next_language(increase);
            profile_->chosen_language = me_language_code(profile_->language);
            action = Action::Language;
            break;
        case 2: {
            const int before = int(std::lround(profile_->look_sensitivity * 10.0f));
            int tenths = before + (increase ? 1 : -1);
            tenths = std::max(5, std::min(20, tenths));
            if (tenths == before) return Action::None;
            profile_->look_sensitivity = tenths / 10.0f;
            break;
        }
        case 3:
            profile_->invert_y = !profile_->invert_y;
            break;
        case 4:
            profile_->subtitles_enabled = !profile_->subtitles_enabled;
            break;
        case 5:
            profile_->reticle = profile_->reticle == MeReticle::Dot ? MeReticle::Off : MeReticle::Dot;
            state_.reticle = profile_->reticle == MeReticle::Dot ? MeHudState::Reticle::Dot
                                                                 : MeHudState::Reticle::Off;
            break;
        case 6: {
            int volume = profile_->audio_volume + (increase ? 10 : -10);
            volume = std::max(0, std::min(100, volume));
            if (volume == profile_->audio_volume) return Action::None;
            profile_->audio_volume = uint8_t(volume);
            break;
        }
        case 7:
            if (!save_dir_.empty() && !save_me_updates(save_dir_, !profile_->check_updates)) {
                notify_save_failed(2500, "settings.sav");
                return Action::None;
            }
            profile_->check_updates = !profile_->check_updates;
            refresh_menu();
            return action;
        default:
            return Action::None;
    }
    std::string error;
    if (!save_dir_.empty() && !(action == Action::Language
            ? save_me_vita_options(save_dir_, *profile_, error)
            : save_me_profile(save_dir_, *profile_, error))) {
        *profile_ = previous;
        apply_profile_identity();
        notify_save_failed(2500, error);
        refresh_menu();
        return Action::None;
    }
    if (!save_dir_.empty()) {
        tutorial_progress_dirty_ = false;
        save_error_.clear();
        notify_saved(900);
    }
    if (!profile_->subtitles_enabled) stop_subtitles();
    apply_profile_identity();
    refresh_menu();
    return action;
}

MeHudAction MeHud::press(MeHudKey key) {
    using Key = MeHudKey;
    using Action = MeHudAction;
    if (state_.menu == MeHudMenu::Complete)
        return key == Key::Cross || key == Key::Start ? Action::QuitToMenu : Action::None;
    if (state_.menu == MeHudMenu::Message)
        return key == Key::Cross || key == Key::Circle || key == Key::Start ? Action::QuitToMenu : Action::None;
    if (state_.menu == MeHudMenu::None) {
        if (key == Key::Select) {
            state_.menu = MeHudMenu::Objectives;
            refresh_menu();
            return Action::Objectives;
        }
        if (key != Key::Start) return Action::None;
        if (tutorial_progress_dirty_) persist_options();
        state_.menu = MeHudMenu::Pause;
        state_.selection = 0;
        refresh_menu();
        return Action::Pause;
    }
    const int count = int(state_.items.size());
    int& row = state_.selection;
    if (state_.menu == MeHudMenu::Objectives) {
        if (key != Key::Select && key != Key::Circle && key != Key::Start && key != Key::Cross)
            return Action::None;
        state_.menu = MeHudMenu::None;
        row = 0;
        refresh_menu();
        return Action::Resume;
    }
    if (!count) return Action::None;
    if (key == Key::Up || key == Key::Down) row = (row + (key == Key::Up ? count - 1 : 1)) % count;
    if (profile_ && state_.menu == MeHudMenu::Options) {
        if (key == Key::Circle || key == Key::Start) {
            leave_options();
            return Action::None;
        }
        if (key == Key::Left || key == Key::Right || key == Key::Cross)
            return edit_option(row, key != Key::Left);
        return Action::None;
    }
    if (state_.menu == MeHudMenu::Main) {
        if (row >= int(menu_actions_.size())) return Action::None;
        const auto action = menu_actions_[row];
        if (action == Action::StartChapter && (key == Key::Left || key == Key::Right)) {
            const size_t n = chapters_.size();
            chapter_ = (chapter_ + (key == Key::Left ? n - 1 : 1)) % n;
            refresh_menu();
        }
        if (key != Key::Cross) return Action::None;
        if (action == Action::PlayOffline) {
            play_me_offline(save_dir_);
            title_read_failed_ = false;
            main_menu(sp01_, chapters_, has_save_);
            return Action::None;
        }
        if (action == Action::RetrySave || action == Action::ResetSave) {
            std::string why;
            if (action == Action::ResetSave && !reset_me_damaged(save_dir_, why)) {
                notify_save_failed(2500, why);
                return Action::None;
            }
            const auto language = profile_->language;
            const auto loaded = boot_me_saves(save_dir_, *profile_, why);
            profile_->language = me_start_language(languages_, profile_->chosen_language, -1);
            if (profile_->chosen_language.empty()) profile_->language = language;
            apply_profile_identity();
            title_read_failed_ = false;
            main_menu(sp01_, chapters_, loaded == MeFileState::Good);
            if (me_save_read_blocked(save_dir_)) notify_save_failed(2500, why);
            return Action::None;
        }
        if (action == Action::Options) enter_options();
        return action;
    }
    if (profile_ && state_.menu == MeHudMenu::Pause) {
        if (key == Key::Circle || key == Key::Start) {
            state_.menu = MeHudMenu::None;
            row = 0;
            refresh_menu();
            return Action::Resume;
        }
        if (key != Key::Cross || row >= int(menu_actions_.size())) return Action::None;
        const auto action = menu_actions_[row];
        if (action == Action::Resume) {
            state_.menu = MeHudMenu::None;
            row = 0;
            refresh_menu();
        } else if (action == Action::Options) {
            enter_options();
        }
        return action;
    }
    if (key == Key::Circle || key == Key::Start || (key == Key::Cross && row == 0)) {
        state_.menu = MeHudMenu::None;
        row = 0;
        refresh_menu();
        return Action::Resume;
    }
    if (row == 3 && (key == Key::Left || key == Key::Right || key == Key::Cross)) {
        const auto next = next_language(true);
        if (!catalogs_[int(next)].loaded) return Action::None;
        state_.language = next;
        refresh_prompt();
        refresh_subtitles();
        refresh_menu();
        return Action::Language;
    }
    if (key == Key::Cross) {
        if (row == 1) return Action::LastCheckpoint;
        if (row == 2) return Action::Restart;
        if (row == 4) return Action::QuitToMenu;
    }
    return Action::None;
}

namespace {
const char* save_text(const MeHudState& state) {
    return me_text(state.save_failed ? MeText::SaveFailed : MeText::Saving, state.language);
}
// The PC draws the death, the damage and the reaction time under the fade of the game.
uint32_t under_fade(const MeHudState& state, uint32_t alpha) {
    return state.fade > 0.f ? uint32_t(float(alpha) * (1.f - state.fade)) : alpha;
}

template<class Fill>
void draw_damage_bands(const MeHudState& state, Fill fill) {
    const float damage = damage_amount(state);
    if (damage <= .01f) return;
    for (int i = 0; i < 4; ++i) {
        const int d = 8 * i;
        const uint32_t color = 0xe31b2300 | under_fade(state, uint32_t((4 - i) * 32 * damage));
        fill(d, d, 960 - 2*d, 8, color);
        fill(d, 536 - d, 960 - 2*d, 8, color);
        fill(d, d + 8, 8, 528 - 2*d, color);
        fill(952 - d, d + 8, 8, 528 - 2*d, color);
    }
}

// Draw after captions and checkpoint notifications so a fully opaque
// frame also covers the checkpoint swap. Both renderers use straight RGBA.
template<class Fill>
void draw_player_effects(const MeHudState& state, Fill fill) {
    if (state.disarm_window && !state.dying) {
        constexpr uint32_t red = 0xe31b23ff;
        fill(466, 267, 3, 10, red);
        fill(491, 267, 3, 10, red);
    }
    if (state.death_fade <= 0.f) return;
    const float t = state.death_fade;
    const auto alpha = uint32_t(std::lround(255.f * t * t * (3.f - 2.f * t)));
    const auto red = uint32_t(std::lround(128.f * (1.f - t)));
    fill(0, 0, 960, 544, (red << 24) | under_fade(state, alpha));
}
}  // namespace

void MeHud::draw(std::vector<MeHudRect>& out) const {
    out.clear();
    constexpr uint32_t white = 0xffffffff, legacy_red = 0xe32132ff, ink = 0x081623e0;
    constexpr uint32_t runner_red = 0xd91e2aff, charcoal = 0x20242aff, paper = 0xf7f7f2f4;
    auto rect = [&](int x, int y, int w, int h, uint32_t rgba) {
        out.push_back({int16_t(x), int16_t(y), int16_t(w), int16_t(h), rgba});
    };
    auto line = [&](std::u32string_view text, int x, int y, int scale, uint32_t color = 0xffffffff) {
        for (char32_t c : text) {
            if (x + scale * 5 > 944) break;
            const auto rows = me_glyph(c);
            for (int j = 0; j < 10; ++j) {
                for (int i = 0; i < 5;) {
                    if (!(rows[j] & (16 >> i))) { ++i; continue; }
                    const int start = i++;
                    while (i < 5 && (rows[j] & (16 >> i))) ++i;
                    rect(x + start*scale, y + j*scale, (i-start)*scale, scale, color);
                }
            }
            x += 6 * scale;
        }
    };
    auto toast = [&] {
        if (!state_.save_toast_ms && !state_.loading) return;
        const auto text = me_letters(state_.loading ? catalogs_[int(state_.language)].labels[Loading]
                                                 : save_text(state_));
        const int width = int(text.size()) * 12 + 28;
        const int x = 960 - 24 - width;
        rect(x, 16, width, 34, ink);
        rect(x, 16, 4, 34, runner_red);
        line(text, x + 14, 22, 2);
    };

    if (state_.menu == MeHudMenu::Message) {
        rect(0, 0, 960, 544, 0x081623ff);
        rect(56, 120, 848, 304, paper);
        rect(56, 120, 8, 304, runner_red);
        int y = 152;
        const auto lines = [&](const std::string& text, uint32_t color) {  // 64 letters wide
            const auto letters = me_letters(text);
            for (std::u32string_view rest(letters); !rest.empty() && y < 340; y += 28) {
                size_t n = std::min<size_t>(rest.size(), 64);
                if (const auto space = rest.rfind(' ', n); n < rest.size() && space != rest.npos && space) n = space;
                line(rest.substr(0, n), 88, y, 2, color);
                rest.remove_prefix(n);
                while (!rest.empty() && rest[0] == ' ') rest.remove_prefix(1);
            }
        };
        lines(state_.title, charcoal);
        y += 16;
        lines(state_.items[0], runner_red);
        line(me_letters(state_.items[1]), 88, 376, 2, charcoal);
        return;
    }

    if (profile_ && state_.menu == MeHudMenu::Main) {
        const bool fr = state_.language == MeHudLanguage::FRA;
        rect(0, 0, 960, 544, 0x06111dd8);
        rect(66, 74, 848, 416, 0x00000038);
        rect(56, 64, 848, 416, paper);
        rect(56, 64, 848, 10, runner_red);
        rect(56, 64, 10, 416, runner_red);
        line(me_letters(state_.title), 96, 94, 4, charcoal);
        if (save_notice_.empty()) line(me_letters(fr ? "COURSE LIBRE" : "RUNNER NETWORK"), 98, 146, 1, runner_red);
        else line(me_letters(save_notice_), 98, 140, 2, runner_red);
        const bool compact = state_.items.size() > 4;
        const int pitch = compact ? 52 : 62;
        const int height = compact ? 42 : 50;
        int y = compact ? 178 : 194;
        for (int i = 0; i < int(state_.items.size()); ++i, y += pitch) {
            const bool selected = state_.selection == i;
            rect(88, y - 8, 756, height, selected ? runner_red : 0xffffff70);
            rect(88, y - 8, 8, height, selected ? charcoal : runner_red);
            line(me_letters(state_.items[i]), 112, y + (compact ? 2 : 6), 2, selected ? white : charcoal);
        }
        if (profile_->sp00_completed) {
            line(me_letters((fr ? "SP00 TERMINE  MEILLEUR DEFI " : "SP00 COMPLETE  BEST CHALLENGE ") +
                         std::to_string(profile_->sp00_best_challenge)), 96, 448, 1, runner_red);
        }
        if (!profile_->last_checkpoint_name.empty()) {
            line(me_letters((fr ? "POINT DE CONTROLE " : "CHECKPOINT ") + profile_->last_checkpoint_name),
                 96, 464, 1, charcoal);
        } else if (save_notice_.empty()) {
            line(me_letters(fr ? "SELECTIONNER UN CHAPITRE" : "SELECT A CHAPTER"), 96, 464, 1, charcoal);
        }
        toast();
        return;
    }

    if (state_.menu == MeHudMenu::Options) {
        const bool fr = state_.language == MeHudLanguage::FRA;
        rect(0, 0, 960, 544, 0x061525ab);
        rect(56, 58, 620, 452, ink);
        rect(56, 58, 8, 66, runner_red);
        line(me_letters(state_.title), 88, 74, 3);
        int y = 132;
        for (int i = 0; i < int(state_.items.size()); ++i, y += 42) {
            if (state_.selection == i) rect(72, y, 552, 34, runner_red);
            const bool locked = i == 1 && options_return_ != MeHudMenu::Main;
            line(me_letters(state_.items[i]), 88, y + 7, 2, locked ? 0xb0b0b0ffu : white);
        }
        line(me_letters(fr ? "[HSTICK] MODIFIER  [ROND] RETOUR"
                        : "[HSTICK] CHANGE  [CIRCLE] BACK"), 88, 480, 1);
        toast();
        return;
    }

    if (state_.menu != MeHudMenu::None) {
        rect(0, 0, 960, 544, 0x061525ab);
        rect(56, 88, 566, 356, ink);
        rect(56, 88, 8, 68, legacy_red);
        line(me_letters(state_.title), 88, 104, 3);
        int y = 170;
        for (int i = 0; i < int(state_.items.size()); ++i, y += 50) {
            if (state_.selection == i) rect(72, y, 534, 42, legacy_red);
            line(me_letters(state_.items[i]), 88, y+10, 2);
        }
        toast();
        return;
    }
    if (state_.covered) return toast();
    auto panel = [&](const std::string& text, int top, bool bottom) {
        if (text.empty()) return;
        const auto buffer = me_letters(text);
        std::u32string_view rest(buffer);
        std::array<std::u32string_view, 5> lines;
        int count = 0, width = 0;
        while (!rest.empty() && count < int(lines.size())) {
            size_t n = std::min<size_t>(rest.size(), 68);
            const auto newline = rest.find('\n');
            if (newline <= n) n = newline;
            else if (n < rest.size()) {
                const auto space = rest.rfind(' ', n);
                if (space != rest.npos && space) n = space;
            }
            lines[count++] = rest.substr(0, n);
            width = std::max(width, int(n)*12);
            rest.remove_prefix(n);
            while (!rest.empty() && (rest[0] == '\n' || rest[0] == ' ')) rest.remove_prefix(1);
        }
        const int height = count*24 + 16;
        if (bottom) top -= height;
        rect(464-width/2, top, width+32, height, ink);
        if (!bottom) rect(464-width/2, top, 4, height, legacy_red);
        for (int i = 0; i < count; ++i)
            line(lines[i], 480-int(lines[i].size())*6, top+8+24*i, 2);
    };
    if (!state_.objective.empty() || !state_.checkpoint.empty()) {
        rect(24, 16, 912, 34, ink);
        line(me_letters(state_.checkpoint + "  " + state_.objective), 36, 22, 2);
    }
    draw_damage_bands(state_, rect);
    panel(state_.prompt, 68, false);
    panel(state_.subtitle, 516, true);
    if (state_.popup.shown() && !state_.dying) {
        const auto& p = state_.popup;
        const auto text = (p.kind == MePopUp::Sniper ? std::string(me_text(MeText::ArrowUp, state_.language)) + " "
                           : p.kind == MePopUp::Bag  ? std::string()
                                                     : std::string("[SELECT] ")) + p.text;
        line(me_letters(text), 72, 50, 2, 0xffffff00u | uint8_t(p.alpha * 255));
    }
    if (state_.show_reticle()) {
        rect(477, 269, 6, 6, ink);
        rect(478, 270, 4, 4, state_.enemy_targeted ? legacy_red : white);
    }
    toast();
    draw_player_effects(state_, rect);
}

namespace {

constexpr uint32_t ui_rgba(uint32_t r, uint32_t g, uint32_t b, uint32_t a) {
    return (r << 24) | (g << 16) | (b << 8) | a;
}

struct UiAtom {
    const MeUiGlyph* glyph = nullptr;
    float scale = 1.0f;
    float advance = 0.0f;
    bool button = false;
    float shoulder_height = 0.f;
};

void ui_append_codepoint(const MeUiPack& pack, const MeUiFont& font, uint32_t cp,
                         float scale, std::vector<UiAtom>& atoms) {
    if (cp == 0x2018 || cp == 0x2019) cp = '\'';
    else if (cp == 0x2013 || cp == 0x2014) cp = '-';
    else if (cp == 0x00a0 || cp == 0x202f || cp == '\t') cp = ' ';
    if (cp == 0x0152 || cp == 0x0153) {
        ui_append_codepoint(pack, font, cp == 0x0152 ? 'O' : 'o', scale, atoms);
        ui_append_codepoint(pack, font, cp == 0x0152 ? 'E' : 'e', scale, atoms);
        return;
    }
    if (cp == 0x2026) {
        for (int i = 0; i < 3; ++i) ui_append_codepoint(pack, font, '.', scale, atoms);
        return;
    }
    const MeUiGlyph* glyph = pack.glyph(font, cp);
    if (!glyph) glyph = pack.glyph(font, ' ');
    if (!glyph) return;
    atoms.push_back({glyph, scale, (glyph->w + font.kerning) * scale, false});
}

std::string ui_button_token(const std::string& token) {
    for (int i = 0; i < kMeLanguages; ++i)
        for (const auto& [text, key] : {std::pair{MeText::Cross, "A"}, {MeText::Circle, "B"}, {MeText::Square, "X"},
                                        {MeText::Triangle, "Y"}, {MeText::LeftStick, "L"}, {MeText::RightStick, "R"}})
            if (token == me_text(text, MeHudLanguage(i))) return key;
    std::string key;
    for (const unsigned char c : token) {
        if (std::isalnum(c)) key.push_back(char(std::toupper(c)));
    }
    if (key == "CROIX" || key == "CROSS" || key == "A") return "A";
    if (key == "ROND" || key == "CIRCLE" || key == "B") return "B";
    if (key == "CARRE" || key == "SQUARE" || key == "X") return "X";
    if (key == "TRIANGLE" || key == "Y") return "Y";
    if (key == "L1" || key == "LEFTBUMPER") return "0";
    if (key == "R1" || key == "RIGHTBUMPER") return "1";
    if (key == "L2" || key == "LEFTTRIGGER") return "2";
    if (key == "R2" || key == "RIGHTTRIGGER") return "3";
    if (key == "SELECT" || key == "BACK") return "4";
    if (key == "START") return "5";
    if (key == "RIGHTSTICKBUTTON") return "6";
    if (key == "LSTICK" || key == "STICKG" || key == "LEFTSTICK") return "L";
    if (key == "RSTICK" || key == "STICKD" || key == "RIGHTSTICK") return "R";
    if (key == "HSTICK" || key == "HORIZONTALSTICK") return "H";
    if (key == "VSTICK" || key == "VERTICALSTICK") return "V";
    if (key == "DISARM") return "D";
    if (key == "BALANCEWALK") return "W";
    if (key == "SKILLROLL") return "S";
    return {};
}

void ui_append_plain(const MeUiPack& pack, const MeUiFont& font, const std::string& text,
                     float scale, std::vector<UiAtom>& atoms) {
    for (const uint32_t cp : me_ui_decode_utf8(text)) {
        if (cp != '\r' && cp != '\n') ui_append_codepoint(pack, font, cp, scale, atoms);
    }
}

std::vector<UiAtom> ui_atoms(const MeUiPack& pack, const MeUiFont& font,
                             const MeUiFont* buttons, const std::string& text, float scale) {
    std::vector<UiAtom> atoms;
    const float button_scale = buttons && buttons->line_height && font.line_height
        ? scale * float(font.line_height) / float(buttons->line_height) * 1.10f
        : scale;
    size_t segment = 0;
    auto flush = [&](size_t end) {
        if (end > segment) ui_append_plain(pack, font, text.substr(segment, end - segment), scale, atoms);
    };
    for (size_t i = 0; i < text.size();) {
        if (text[i] != '[') { ++i; continue; }
        const size_t close = text.find(']', i + 1);
        if (close == std::string::npos || close - i > 28) { ++i; continue; }
        // The PC button font contains L1 / R1 / L2 / R2. The Vita has
        // just two shoulders. Draw their physical labels using the text
        // font so Crouch never asks the player to hold L2.
        const auto token = text.substr(i + 1, close - i - 1);
        if (token == "L" || token == "R") {
            if (const auto* glyph = pack.glyph(font, uint32_t(token[0]))) {
                flush(i);
                const float h = font.line_height * scale;
                atoms.push_back({glyph, scale, h * 1.5f, false, h});
                segment = i = close + 1;
                continue;
            }
        }
        const std::string keys = ui_button_token(token);
        if (keys.empty() || !buttons || !pack.glyph(*buttons, uint32_t(keys.front()))) {
            ++i;
            continue;
        }
        flush(i);
        for (const char key : keys) {
            if (const MeUiGlyph* glyph = pack.glyph(*buttons, uint32_t(key)))
                atoms.push_back({glyph, button_scale, (glyph->w + buttons->kerning) * button_scale, true});
        }
        i = close + 1;
        segment = i;
    }
    flush(text.size());
    return atoms;
}

float ui_atoms_width(const std::vector<UiAtom>& atoms) {
    float width = 0;
    for (const auto& atom : atoms) width += atom.advance;
    return width;
}

float ui_text_width(const MeUiPack& pack, const MeUiFont& font, const MeUiFont* buttons,
                    const std::string& text, float scale) {
    return ui_atoms_width(ui_atoms(pack, font, buttons, text, scale));
}

std::vector<std::string> ui_wrap_text(const MeUiPack& pack, const MeUiFont& font,
                                      const MeUiFont* buttons, const std::string& text,
                                      float scale, float max_width) {
    std::vector<std::string> lines;
    if (text.empty()) return lines;
    size_t line_start = 0;
    size_t last_space = std::string::npos;
    for (size_t i = 0; i <= text.size(); ++i) {
        const bool end = i == text.size();
        if (!end && text[i] != ' ' && text[i] != '\n') continue;
        const std::string candidate = text.substr(line_start, i - line_start);
        if (!end && text[i] == '\n') {
            lines.push_back(candidate);
            line_start = i + 1;
            last_space = std::string::npos;
            continue;
        }
        if (!end && ui_text_width(pack, font, buttons, candidate, scale) <= max_width) {
            last_space = i;
            continue;
        }
        if (!end) {
            if (last_space != std::string::npos && last_space > line_start) {
                lines.push_back(text.substr(line_start, last_space - line_start));
                line_start = last_space + 1;
            } else {
                lines.push_back(text.substr(line_start, i - line_start));
                line_start = i + 1;
            }
            last_space = std::string::npos;
            continue;
        }
        lines.push_back(candidate);
    }
    return lines;
}

bool ui_emit_sprite(const MeUiPack& pack, std::vector<MeHudSprite>& out, MeUiSpriteId id,
                    float x, float y, float w, float h, uint32_t rgba,
                    float rotation_deg = 0.0f, float pivot_x = 0.5f, float pivot_y = 0.5f) {
    const MeUiSprite* sprite = pack.sprite(id);
    if (!sprite) return false;
    const MeUiTextureDesc* texture = pack.texture(sprite->texture);
    if (!texture || !texture->width || !texture->height || !w || !h || !(rgba & 255)) return false;
    MeHudSprite quad;
    quad.x = x;
    quad.y = y;
    quad.w = w;
    quad.h = h;
    quad.u0 = float(sprite->u) / float(texture->width);
    quad.v0 = float(sprite->v) / float(texture->height);
    quad.u1 = float(sprite->u + sprite->w) / float(texture->width);
    quad.v1 = float(sprite->v + sprite->h) / float(texture->height);
    quad.rgba = rgba;
    quad.texture_id = sprite->texture;
    quad.rotation_deg = rotation_deg;
    quad.pivot_x = pivot_x;
    quad.pivot_y = pivot_y;
    out.push_back(quad);
    return true;
}

bool ui_emit_fill(const MeUiPack& pack, std::vector<MeHudSprite>& out,
                  float x, float y, float w, float h, uint32_t rgba) {
    return ui_emit_sprite(pack, out, MeUiSpriteId::White, x, y, w, h, rgba);
}

float ui_emit_atoms(const MeUiPack& pack, std::vector<MeHudSprite>& out,
                    const std::vector<UiAtom>& atoms, float x, float y, uint32_t color) {
    float pen = x;
    for (const auto& atom : atoms) {
        const MeUiGlyph* glyph = atom.glyph;
        if (!glyph) continue;
        const MeUiTextureDesc* texture = pack.texture(glyph->texture);
        if (!texture || !texture->width || !texture->height) {
            pen += atom.advance;
            continue;
        }
        MeHudSprite quad;
        quad.x = pen;
        quad.y = y + glyph->vertical_offset * atom.scale;
        quad.w = glyph->w * atom.scale;
        quad.h = glyph->h * atom.scale;
        quad.u0 = float(glyph->u) / float(texture->width);
        quad.v0 = float(glyph->v) / float(texture->height);
        quad.u1 = float(glyph->u + glyph->w) / float(texture->width);
        quad.v1 = float(glyph->v + glyph->h) / float(texture->height);
        quad.rgba = atom.button ? 0xffffffffu : color;
        quad.texture_id = glyph->texture;
        if (atom.shoulder_height > 0) {
            const float h = atom.shoulder_height;
            const float w = atom.advance;
            const float edge = std::max(1.f, std::round(h * .09f));
            const uint32_t white = 0xffffff00u | (color & 255);
            ui_emit_fill(pack, out, pen + edge, y, w - edge * 2.f, h, white);
            ui_emit_fill(pack, out, pen, y + edge, w, h - edge * 2.f, white);
            quad.x = pen + .5f * (w - quad.w);
            quad.rgba = 0x101b2c00u | (color & 255);
        }
        out.push_back(quad);
        pen += atom.advance;
    }
    return pen - x;
}

float ui_emit_text_line(const MeUiPack& pack, std::vector<MeHudSprite>& out,
                        const MeUiFont& font, const MeUiFont* buttons,
                        const std::string& text, float x, float y, float scale,
                        uint32_t color, int align = -1) {
    const auto atoms = ui_atoms(pack, font, buttons, text, scale);
    const float width = ui_atoms_width(atoms);
    if (align == 0) x -= width * 0.5f;
    else if (align > 0) x -= width;
    ui_emit_atoms(pack, out, atoms, x, y, color);
    return width;
}

float ui_emit_text(const MeUiPack& pack, std::vector<MeHudSprite>& out,
                   const MeUiFont& font, const MeUiFont* buttons,
                   const std::string& text, float x, float y, float scale,
                   uint32_t color, float max_width = 0.0f, int align = -1) {
    std::vector<std::string> lines;
    if (max_width > 0.0f) lines = ui_wrap_text(pack, font, buttons, text, scale, max_width);
    else if (!text.empty()) lines.push_back(text);
    float width = 0;
    const float leading = font.line_height * scale + 5.0f;
    for (size_t i = 0; i < lines.size(); ++i) {
        width = std::max(width, ui_emit_text_line(pack, out, font, buttons, lines[i],
                                                  x, y + leading * float(i), scale, color, align));
    }
    return width;
}

// The key of the message, a picture of the font of the buttons. SELECT skips a scene and opens the page, as on the PC. The zoom
// is on an arrow here, which has no picture: its name goes before the text, as the PC does with the keys of a keyboard.
char popup_button(MePopUp::Kind kind) {
    return kind == MePopUp::Skip || kind == MePopUp::Tutorial || kind == MePopUp::Objective ? '4' : 0;
}
std::string popup_text(const MePopUp& p, MeHudLanguage language) {
    return p.kind == MePopUp::Sniper ? std::string(me_text(MeText::ArrowUp, language)) + " " + p.text : p.text;
}

// TdSPHUD.DrawPopUp. The letters go as in 0x00c3d510: no space of the font before a blank.
void ui_emit_pop_up(const MeUiPack& pack, std::vector<MeHudSprite>& out, const MeUiFont& font, const MeUiFont& buttons,
                    const MePopUp& p, MeHudLanguage language) {
    const char key = popup_button(p.kind);
    const auto* picture = key ? pack.glyph(buttons, uint32_t(key)) : nullptr;
    const auto at = me_pop_up_place(p.kind, picture ? float(picture->w) : 0.f, 960, 544);
    const uint32_t color = 0xffffff00u | uint8_t(p.alpha * 255);
    if (at.icon[2] > 0)
        ui_emit_sprite(pack, out, p.kind == MePopUp::Bag ? MeUiSpriteId::IconBagWhiteOutline : MeUiSpriteId::IconCheckWhiteOutline,
                       at.icon[0], at.icon[1], at.icon[2], at.icon[3], color);
    if (picture) ui_emit_atoms(pack, out, {{picture, at.scale, 0.f, false}}, at.button[0], at.button[1], color);
    std::vector<UiAtom> letters;
    ui_append_plain(pack, font, popup_text(p, language), at.scale, letters);
    const auto* blank = pack.glyph(font, ' ');
    for (size_t i = 0; i + 1 < letters.size(); ++i)
        if (letters[i + 1].glyph == blank) letters[i].advance = letters[i].glyph->w * at.scale;
    if (p.alpha == 1.f)
        ui_emit_atoms(pack, out, letters, at.text[0] + at.shadow, at.text[1] + at.shadow,
                      ui_rgba(0, 80, 130, uint8_t(128 * p.fade * p.fade)));
    ui_emit_atoms(pack, out, letters, at.text[0], at.text[1], color);
}

}  // namespace

bool MeHud::draw_textured(const MeUiPack& pack, std::vector<MeHudSprite>& out) const {
    out.clear();
    const MeUiFont* headline = pack.font(MeUiFontRole::Headline);
    const MeUiFont* menu_font = pack.font(MeUiFontRole::Menu);
    const MeUiFont* small_bold = pack.font(MeUiFontRole::SmallBold);
    const MeUiFont* small = pack.font(MeUiFontRole::Small);
    const MeUiFont* buttons = pack.font(MeUiFontRole::Buttons);
    if (!pack.valid() || !headline || !menu_font || !small_bold || !small || !buttons ||
        !pack.sprite(MeUiSpriteId::White) || state_.menu == MeHudMenu::Message)
        return false;
    // The pack has the letters of the west. Without the others the caller draws them with me_glyph.
    static constexpr struct { MeHudLanguage language; uint32_t letter; } kProbes[] = {
        {MeHudLanguage::POL, 0x142}, {MeHudLanguage::RUS, 0x430}, {MeHudLanguage::CZE, 0x11b}, {MeHudLanguage::HUN, 0x151}};
    for (const auto& probe : kProbes)
        if (state_.language == probe.language && !pack.glyph(*small, probe.letter)) return false;

    constexpr uint32_t red = 0xe31b23ff;
    constexpr uint32_t deep_red = 0xc8102eff;
    constexpr uint32_t paper = 0xf7f7f2ff;
    constexpr uint32_t paper_soft = 0xf7f7f2ee;
    constexpr uint32_t charcoal = 0x171b22ff;
    constexpr uint32_t ink = 0x081623d8;
    constexpr uint32_t white = 0xffffffff;
    constexpr uint32_t reaction_blue = 0x48b7ffff;
    const bool fr = state_.language == MeHudLanguage::FRA;
    const float headline_scale = 0.82f;
    const float menu_scale = 0.74f;
    const float small_scale = 0.78f;

    auto menu_rows = [&](float x, float y, float width, float row_height, bool light) {
        for (size_t i = 0; i < state_.items.size(); ++i) {
            const bool selected = state_.selection == int(i);
            const float row_y = y + row_height * float(i);
            if (selected) {
                ui_emit_fill(pack, out, x, row_y, width, row_height - 5.0f,
                             light ? ui_rgba(227, 27, 35, 232) : ui_rgba(227, 27, 35, 224));
                ui_emit_sprite(pack, out, MeUiSpriteId::SelectArrow, x - 34.0f, row_y + 5.0f,
                               24.0f, 24.0f, white);
            } else {
                ui_emit_fill(pack, out, x, row_y, 5.0f, row_height - 5.0f,
                             ui_rgba(227, 27, 35, 150));
            }
            ui_emit_text(pack, out, *menu_font, buttons, state_.items[i], x + 22.0f,
                         row_y + 7.0f, menu_scale, selected ? white : (light ? charcoal : white));
        }
    };

    auto button_bar = [&](const std::string& text, bool light) {
        ui_emit_fill(pack, out, 0, 506, 960, 38, light ? ui_rgba(8, 22, 35, 28)
                                                        : ui_rgba(8, 22, 35, 185));
        ui_emit_text(pack, out, *small, buttons, text, 480, 515, small_scale,
                     light ? charcoal : white, 0, 0);
    };

    auto save_toast = [&] {
        if (!state_.save_toast_ms && !state_.loading) return;
        const std::string text = state_.loading ? catalogs_[int(state_.language)].labels[Loading]
                                                : save_text(state_);
        const float x = state_.loading || state_.save_failed
            ? std::min(742.f, 922.f - 48.f - ui_text_width(pack, *small_bold, buttons, text, small_scale)) : 742.f;
        ui_emit_fill(pack, out, x, 16, 936.f - x, 42, ink);
        ui_emit_fill(pack, out, x, 16, 4, 42, red);
        ui_emit_sprite(pack, out, MeUiSpriteId::SavingRing, x + 10, 23, 28, 28, white,
                       state_.save_spin_deg);
        ui_emit_sprite(pack, out, MeUiSpriteId::SavingArrow, x + 10, 23, 28, 28, white);
        ui_emit_text(pack, out, *small_bold, buttons, text, x + 48, 27, small_scale, white);
    };

    if (state_.menu == MeHudMenu::Main) {
        ui_emit_fill(pack, out, 0, 0, 960, 544, paper);
        ui_emit_fill(pack, out, 0, 0, 12, 544, deep_red);
        ui_emit_sprite(pack, out, MeUiSpriteId::StartTitleImage, 128, 54, 704, 176, white);
        ui_emit_fill(pack, out, 82, 248, 344, 5, red);
        ui_emit_text(pack, out, *small_bold, buttons,
                     save_notice_.empty() ? (fr ? "COURSE LIBRE" : "RUNNER NETWORK") : save_notice_,
                     84, 262, small_scale, deep_red);
        menu_rows(126, 304, 700, state_.items.size() > 4 ? 38 : 46, true);
        button_bar(fr ? "[CROIX] CHOISIR   [ROND] RETOUR" : "[CROSS] SELECT   [CIRCLE] BACK", true);
        if (profile_ && profile_->sp00_completed)
            ui_emit_sprite(pack, out, MeUiSpriteId::IconCheckWhiteOutline, 830, 258, 24, 24, red);
        save_toast();
        return true;
    }

    if (state_.menu == MeHudMenu::Pause || state_.menu == MeHudMenu::Complete) {
        ui_emit_fill(pack, out, 0, 0, 960, 544, paper_soft);
        ui_emit_fill(pack, out, 0, 0, 12, 544, deep_red);
        ui_emit_sprite(pack, out, MeUiSpriteId::Panel1024x128, 0, 48, 960, 96,
                       ui_rgba(255, 255, 255, 70));
        ui_emit_text(pack, out, *headline, buttons, state_.title, 82, 82, headline_scale, charcoal);
        ui_emit_fill(pack, out, 82, 134, 292, 4, red);
        menu_rows(112, 176, 560, 48, true);
        if (state_.menu == MeHudMenu::Complete)
            button_bar(fr ? "[CROIX] CONTINUER" : "[CROSS] CONTINUE", true);
        else
            button_bar(fr ? "[CROIX] CHOISIR   [ROND] REPRENDRE" : "[CROSS] SELECT   [CIRCLE] RESUME", true);
        save_toast();
        return true;
    }

    if (state_.menu == MeHudMenu::Options) {
        ui_emit_fill(pack, out, 0, 0, 960, 544, paper_soft);
        ui_emit_fill(pack, out, 0, 0, 12, 544, deep_red);
        ui_emit_text(pack, out, *headline, buttons, state_.title, 82, 70, headline_scale, charcoal);
        ui_emit_fill(pack, out, 82, 122, 236, 4, red);
        menu_rows(92, 144, 720, 39, true);
        button_bar(fr ? "[HSTICK] MODIFIER   [ROND] RETOUR"
                      : "[HSTICK] CHANGE   [CIRCLE] BACK", true);
        save_toast();
        return true;
    }

    if (state_.menu == MeHudMenu::Objectives) {
        ui_emit_fill(pack, out, 0, 0, 960, 544, paper);
        ui_emit_fill(pack, out, 0, 0, 12, 544, deep_red);
        ui_emit_text(pack, out, *headline, buttons, state_.title, 72, 58, headline_scale, charcoal);
        ui_emit_fill(pack, out, 72, 112, 260, 4, red);
        const bool training = state_.chapter_id.empty() || state_.chapter_id == me_chapter_id(MeChapter::SP00);
        const bool prologue = state_.chapter_id == "SP01" || state_.chapter_id == "SP01B" ||
                              state_.chapter_id == me_chapter_id(MeChapter::SP01);
        const float width = training || prologue ? 480.f : 844.f;
        ui_emit_fill(pack, out, 58, 142, width, 342, ui_rgba(8, 22, 35, 24));
        for (size_t i = 0; i < state_.items.size(); ++i) {
            const bool selected = state_.selection == int(i);
            const float y = 158 + float(i) * 43;
            if (selected)
                ui_emit_sprite(pack, out, MeUiSpriteId::ListMarkerBar, 64, y - 4, 10, 34, red);
            ui_emit_text(pack, out, *small_bold, buttons, state_.items[i], 86, y, small_scale,
                         selected ? deep_red : charcoal, width - 60);
        }
        if (prologue) {
            ui_emit_sprite(pack, out, MeUiSpriteId::Objective1A, 574, 148, 330, 165, white);
            ui_emit_sprite(pack, out, MeUiSpriteId::Objective1B, 574, 322, 330, 165, white);
        } else if (training) {
            ui_emit_sprite(pack, out, MeUiSpriteId::Objective0A, 574, 204, 330, 165, white);
        }
        button_bar(fr ? "[CROIX] FERMER" : "[CROSS] CLOSE", true);
        save_toast();
        return true;
    }

    if (state_.covered) {
        save_toast();
        return true;
    }
    auto centered_panel = [&](const std::string& text, float top, bool bottom) {
        if (text.empty()) return;
        constexpr float max_width = 720.0f;
        const auto lines = ui_wrap_text(pack, *small_bold, buttons, text, small_scale, max_width);
        if (lines.empty()) return;
        float width = 0;
        for (const auto& line : lines)
            width = std::max(width, ui_text_width(pack, *small_bold, buttons, line, small_scale));
        const float leading = small_bold->line_height * small_scale + 5.0f;
        const float height = leading * float(lines.size()) + 15.0f;
        if (bottom) top -= height;
        const float x = 480.0f - width * 0.5f - 18.0f;
        ui_emit_fill(pack, out, x, top, width + 36.0f, height, ink);
        if (!bottom) ui_emit_fill(pack, out, x, top, 4.0f, height, red);
        for (size_t i = 0; i < lines.size(); ++i)
            ui_emit_text_line(pack, out, *small_bold, buttons, lines[i], 480,
                              top + 7.0f + leading * float(i), small_scale, white, 0);
    };

    const auto fill = [&](int x, int y, int w, int h, uint32_t color) {
        ui_emit_fill(pack, out, x, y, w, h, color);
    };
    draw_damage_bands(state_, fill);
    if (state_.reaction_ratio > 0.01f) {
        const uint32_t edge_alpha = under_fade(state_, uint32_t(18 + state_.reaction_ratio * 58));
        ui_emit_fill(pack, out, 0, 0, 960, 5, ui_rgba(72, 183, 255, edge_alpha));
        ui_emit_fill(pack, out, 0, 539, 960, 5, ui_rgba(72, 183, 255, edge_alpha));
        ui_emit_fill(pack, out, 0, 0, 5, 544, ui_rgba(72, 183, 255, edge_alpha));
        ui_emit_fill(pack, out, 955, 0, 5, 544, ui_rgba(72, 183, 255, edge_alpha));
        ui_emit_fill(pack, out, 714, 508, 210, 5, ui_rgba(8, 22, 35, 150));
        ui_emit_fill(pack, out, 714, 508, 210 * state_.reaction_ratio, 5, reaction_blue);
    }

    if (!state_.objective.empty() || !state_.checkpoint.empty()) {
        const std::string text = state_.checkpoint + (state_.checkpoint.empty() || state_.objective.empty() ? "" : "  ") + state_.objective;
        const float width = ui_text_width(pack, *small, buttons, text, small_scale);
        ui_emit_fill(pack, out, 24, 16, width + 36, 32, ink);
        ui_emit_fill(pack, out, 24, 16, 4, 32, red);
        ui_emit_text(pack, out, *small, buttons, text, 40, 22, small_scale, white);
    }
    centered_panel(state_.prompt, 66, false);
    centered_panel(state_.subtitle, 516, true);
    if (state_.popup.shown() && !state_.dying)
        ui_emit_pop_up(pack, out, *small_bold, *buttons, state_.popup, state_.language);
    if (state_.show_reticle()) {
        // DrawLivingHUD. The PC draws the pictures pixel for pixel; here they take the share of a screen of 1280 x 720.
        const auto mark = [&](MeUiSpriteId id, uint32_t color) {
            const auto* picture = pack.sprite(id);
            if (!picture) return false;
            const float w = picture->w * .75f, h = picture->h * .75f;
            return ui_emit_sprite(pack, out, id, 480 - w * .5f, 272 - h * .5f, w, h, color);
        };
        if (state_.mark.armed) mark(MeUiSpriteId::CrossHairWeapon, state_.mark.hit ? ui_rgba(255, 51, 0, 255) : white);
        if (!mark(state_.mark.charged ? MeUiSpriteId::CrossHairReaction : MeUiSpriteId::CrossHairUnarmed, white)) {  // an older pack
            const uint32_t color = state_.enemy_targeted ? red : ui_rgba(255, 255, 255, 232);
            ui_emit_fill(pack, out, 477, 269, 6, 6, ui_rgba(8, 22, 35, 130));
            ui_emit_fill(pack, out, 478, 270, 4, 4, color);
        }
    }
    if (!state_.loading) save_toast();
    draw_player_effects(state_, fill);
    if (state_.loading) save_toast();  // above the black of a respawn
    return true;
}


}  // namespace amr
