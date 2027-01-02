// The languages of the game, and which one it starts in. A cook leaves languages.txt beside the game folder: the
// codes of the PC's folders, the first one first. Texts and voices are two things: Czech, Hungarian and
// Portuguese speak English on the PC too.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace amr {

// FRA and INT are bytes of profile.sav, never reorder them. The others are only for the running game: the file
// keeps INT for them, and settings.sav the name.
enum class MeHudLanguage : uint8_t { FRA = 0, INT = 1, DEU, ESN, ITA, POL, RUS, CZE, HUN, POR };
constexpr int kMeLanguages = 10;

const char* me_language_code(MeHudLanguage language);  // "FRA"
bool me_language_for_code(const std::string& code, MeHudLanguage& out);
// The value of SCE_SYSTEM_PARAM_ID_LANG. The console has no Czech and no Hungarian.
bool me_language_for_console(int value, MeHudLanguage& out);

constexpr const char* kMeLanguagesFile = "languages.txt";
// What the card of this data root can show: the texts are there, and the fonts of a language with letters of its own.
// A cook from before the file has French and English. Never empty:
// without any texts it is English, and the start says itself what is missing.
std::vector<MeHudLanguage> me_languages_on_card(const std::string& root);
// The name that the player chose, else the language of the console, else the first one on the card.
MeHudLanguage me_start_language(const std::vector<MeHudLanguage>& card, const std::string& chosen, int console);
// All that the start of the program decides, for the console and for the check on the PC.
struct MeLanguageStart {
    MeHudLanguage language;
    std::vector<MeHudLanguage> card;
    std::vector<std::string> menus;  // the folders of the packages of the menus, the first one wins
};
MeLanguageStart me_language_start(const std::string& root, const std::string& chosen, int console);
// The captions of a language beside the folder of the voices that speak: <dir>/<code>/audio.vst.
std::string me_captions_path(const std::string& voices, const std::string& code);
// The folder <dir>/<code> with the voices: of the language, else English, else any one. Empty: none.
std::string me_voice_dir(const std::string& dir, MeHudLanguage language, const char* file = "audio.vap");

// Before a chapter ("SP01a") starts: the folder of voices that is missing under <root>, the one of the language that would
// speak. Empty: each part of the chapter has voices, of any language.
std::string me_missing_voices(const std::string& root, const std::string& chapter, MeHudLanguage language);

// The name in the content of settings.sav (core/ui/data_profile.cpp has the format): one more text setting,
// with a number that the game does not have, so every build before this one passes over it.
constexpr int32_t kMeLanguageSetting = 0x4d454c4e;
bool settings_updates(const std::vector<uint8_t>& content);
bool set_settings_updates(std::vector<uint8_t>& content, bool enabled);
std::string settings_language(const std::vector<uint8_t>& content);
void set_settings_language(std::vector<uint8_t>& content, const std::string& code);  // empty: takes it out

}  // namespace amr
