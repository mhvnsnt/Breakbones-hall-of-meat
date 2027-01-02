#pragma once

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <vector>

#include "core/host_checks.h"
#include "core/me_language.h"

namespace amr {

// Mirror's Edge profile format v1. The enum storage values are part of the
// on-disk format; never reorder them.
enum class MePerfMode : uint8_t { Performance60 = 0, Quality30 = 1 };
enum class MeReticle : uint8_t { Off = 0, Dot = 1 };
enum class MeChapter : uint8_t { SP00 = 0, SP01, SP01b, SP02, SP03, SP04, SP05, SP06, SP07, SP08, SP09 };

// The ids of campaign::ChapterSpec, in the order of the enum.
constexpr const char* kMeChapterIds[] = {"SP00", "SP01a", "SP01b", "SP02", "SP03", "SP04",
                                         "SP05", "SP06", "SP07", "SP08", "SP09"};
constexpr const char* me_chapter_id(MeChapter chapter) { return kMeChapterIds[size_t(chapter)]; }
inline bool me_chapter_for_id(const std::string& id, MeChapter& out) {
    for (size_t i = 0; i < std::size(kMeChapterIds); ++i)
        if (id == kMeChapterIds[i]) {
            out = MeChapter(i);
            return true;
        }
    return false;
}

struct MePerfVideoMode {
    int width, height;
    int fps_cap;
    float render_scale;
};

// Both modes render the scene and HUD at panel resolution. The cap only
// selects how many display refreshes each queued frame waits for.
constexpr MePerfVideoMode me_perf_video_mode(MePerfMode mode) {
    return {960, 544, mode == MePerfMode::Quality30 ? 30 : 60, 1.0f};
}

constexpr unsigned me_present_interval(MePerfMode mode) {
    return 60u / unsigned(me_perf_video_mode(mode).fps_cap);
}

struct MeSavedPawnPos {
    float x = 0, y = 0, z = 0, yaw = 0;
    bool valid = false;
};

struct MeProfile {
    MePerfMode perf_mode = MePerfMode::Quality30;
    MeHudLanguage language = MeHudLanguage::FRA;  // of the running game; the file has a byte for French and English
    std::string chosen_language;  // the code that the player chose, in settings.sav; empty: of the console
    float look_sensitivity = 1.0f;  // 0.5..2.0 in steps of 0.1
    bool invert_y = false;
    MeReticle reticle = MeReticle::Dot;
    bool subtitles_enabled = true;
    uint8_t audio_volume = 100;  // 0..100 in steps of 10

    bool check_updates = true;  // settings.sav only
    bool sp00_completed = false;
    uint8_t sp00_best_challenge = 0;
    MeChapter current_chapter = MeChapter::SP00;
    std::string last_checkpoint_name;  // at most kMeCheckpointNameMax bytes
    MeSavedPawnPos saved_pawn_pos;
    uint32_t total_play_seconds = 0;
};

constexpr const char* kMeVitaSaveDir = "ux0:data/MirrorsEdge/save";
constexpr const char* kMeProfileFilename = "profile.sav";
constexpr size_t kMeCheckpointNameMax = 64;
constexpr uint32_t kMeProfileFormatVersion = 1;
constexpr size_t kMeProfileFileBytes = 144;

MeProfile default_me_profile();
void reset_me_profile_progress(MeProfile& profile);
std::string me_profile_path(const std::string& dir);

// Creates every missing parent component. On Vita use ux0:data/MirrorsEdge/save.
bool ensure_me_save_dir(const std::string& dir, std::string& error);

// Saving is atomic with respect to profile.sav: profile.sav.tmp is fully
// written and synced before the primary is replaced. A valid previous primary
// is copied to profile.sav.bak first. Loading accepts the backup whenever the
// primary is absent, truncated, malformed, or CRC-invalid.
bool save_me_profile(const std::string& dir, const MeProfile& profile, std::string& error);
// The folder of a run. A flight route has one of its own, a replay of the pad has none: neither may touch the save of the player.
// An empty folder saves nothing: the two saves for a frame of play below ignore it, and it has no settings.
inline const char* me_save_folder(bool route, bool replay, const char* player, const char* routes) {
    return route ? routes : replay ? "" : player;
}
enum class MeFileState : uint8_t {
    Absent, Good, ReadError, Corrupt,
    None = Absent, Bad = Corrupt  // existing retail callers
};
constexpr bool me_writable(MeFileState state) {
    return state == MeFileState::Good || state == MeFileState::Absent;
}
MeFileState load_me_profile_state(const std::string& dir, MeProfile& out, std::string& error);
inline bool load_me_profile(const std::string& dir, MeProfile& out, std::string& error) {
    return load_me_profile_state(dir, out, error) == MeFileState::Good;
}
// Only boot and an explicit title retry may set a generation aside. Later
// reads can fail without changing the write permissions of either family.
struct MeSaveStatus {
    bool profile_locked = false, settings_locked = false;
    bool pending = false, offline = false, recovered = false, has_profile = false;
    bool can_profile() const { return !offline && !pending && !profile_locked; }
    bool can_settings() const { return !offline && !pending && !settings_locked; }
};
MeSaveStatus me_save_status(const std::string& dir);
MeFileState boot_me_saves(const std::string& dir, MeProfile& profile, std::string& error);
bool reset_me_damaged(const std::string& dir, std::string& error);
void play_me_offline(const std::string& dir);
bool me_save_read_blocked(const std::string& dir);

// The same save for a frame of play. The bytes are made now, a thread does the card work, and
// the receipt comes when the file is there or when it failed. A save that still waits is replaced
// by a newer one. save_me_profile and load_me_profile first let the card finish.
struct MeProfileReceipt {
    bool ok = false;
    std::string checkpoint, error;
    unsigned card_us = 0, tries = 0;
    unsigned replaced = 0;  // older saves that this one took the place of
};
std::string describe(const MeProfileReceipt& receipt);  // for the log
constexpr unsigned kMeSaveLimitMs = 5000;
inline bool me_save_inline = false;  // write in the frame, as before
void save_me_profile_later(const std::string& dir, const MeProfile& profile);
bool take_me_profile_receipt(MeProfileReceipt& out);
// False when the card needs longer than the limit.
bool finish_me_profile_saves(unsigned limit_ms);

// settings.sav, beside profile.sav: the settings of the PC's profile that the 144 bytes have no room for.
// The content is the business of core/ui/data_online.cpp. Bad: there is a file, but none that can be read.
using MeSettingsFile = MeFileState;
constexpr const char* kMeSettingsFilename = "settings.sav";
bool save_me_vita_options(const std::string& dir, const MeProfile& profile, std::string& error);
void save_me_settings_later(const std::string& dir, const std::vector<uint8_t>& content);
MeSettingsFile load_me_settings(const std::string& dir, std::vector<uint8_t>& content, std::string& error);

// MeProfile::chosen_language of this folder, and a new one beside the settings that are there.
bool load_me_updates(const std::string& dir);
bool save_me_updates(const std::string& dir, bool enabled);
std::string load_me_language(const std::string& dir);
void save_me_language(const std::string& dir, const std::string& code);

#if ME_HOST_CHECKS
// Called before each step on the card. False fails the step. A test can also end the process.
extern int (*me_read_fault)(const char* path);
extern bool (*me_save_step)(const char* step);
#endif

// std::string* convenience overloads matching the codebase's usual error-out
// style. nullptr discards the diagnostic.
inline bool ensure_me_save_dir(const std::string& dir, std::string* error) {
    std::string text;
    const bool ok = ensure_me_save_dir(dir, text);
    if (error) *error = text;
    return ok;
}
inline bool save_me_profile(const std::string& dir, const MeProfile& profile, std::string* error) {
    std::string text;
    const bool ok = save_me_profile(dir, profile, text);
    if (error) *error = text;
    return ok;
}
inline bool load_me_profile(const std::string& dir, MeProfile& out, std::string* error) {
    std::string text;
    const bool ok = load_me_profile(dir, out, text);
    if (error) *error = text;
    return ok;
}

}  // namespace amr
