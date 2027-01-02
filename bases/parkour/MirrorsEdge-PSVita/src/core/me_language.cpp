#include "core/vfs.h"
#include "core/me_language.h"

#include <algorithm>
#include <cstdio>

namespace amr {
namespace {
constexpr const char* kCodes[kMeLanguages] = {"FRA", "INT", "DEU", "ESN", "ITA", "POL", "RUS", "CZE", "HUN", "POR"};
constexpr uint8_t kText = 4, kBlock = 6;  // the types of a setting that have a size and bytes

bool folder_present(const std::string& path) {
    std::vector<std::string> files;
    return vfs::list_dir(path,&files);
}

struct Record {
    size_t at = 0, end = 0;
    bool ours = false;
};
uint32_t word(const std::vector<uint8_t>& content, size_t at) {
    uint32_t value = 0;
    for (int i = 0; i < 4; ++i) value |= uint32_t(content[at + size_t(i)]) << (8 * i);
    return value;
}
void put_word(std::vector<uint8_t>& content, size_t at, uint32_t value) {
    for (int i = 0; i < 4; ++i) content[at + size_t(i)] = uint8_t(value >> (8 * i));
}
// False: not the settings of the game.
bool find(const std::vector<uint8_t>& content, Record& found, uint32_t id) {
    if (content.size() < 4) return false;
    size_t at = 4;
    for (uint32_t left = word(content, 0); left; --left) {
        if (content.size() - at < 12) return false;
        const uint32_t type = word(content, at + 4), size = type == kText || type == kBlock ? word(content, at + 8) : 4;
        if (size > content.size() - at - 12) return false;
        const Record record{at, at + 12 + size, word(content, at) == id && type == kText};
        if (record.ours) found = record;
        at = record.end;
    }
    return at == content.size();
}
}  // namespace

const char* me_language_code(MeHudLanguage language) {
    return int(language) < kMeLanguages ? kCodes[int(language)] : "INT";
}

bool me_language_for_code(const std::string& code, MeHudLanguage& out) {
    for (int i = 0; i < kMeLanguages; ++i)
        if (code == kCodes[i]) return out = MeHudLanguage(i), true;
    return false;
}

bool me_language_for_console(int value, MeHudLanguage& out) {
    using L = MeHudLanguage;
    switch (value) {  // SceSystemParamLang of psp2/system_param.h
        case 1: case 18: out = L::INT; return true;  // of the United States, of Great Britain
        case 2: out = L::FRA; return true;
        case 3: out = L::ESN; return true;
        case 4: out = L::DEU; return true;
        case 5: out = L::ITA; return true;
        case 7: case 17: out = L::POR; return true;  // of Portugal, of Brazil
        case 8: out = L::RUS; return true;
        case 16: out = L::POL; return true;
        default: return false;
    }
}

static bool own_letters(MeHudLanguage language) {
    using L = MeHudLanguage;
    return language == L::POL || language == L::RUS || language == L::CZE || language == L::HUN;
}

std::vector<MeHudLanguage> me_languages_on_card(const std::string& root) {
    std::string list;
    if (auto* file = amr::vfs::open_stdio((root + "/" + kMeLanguagesFile).c_str())) {
        char bytes[256];
        list.assign(bytes, std::fread(bytes, 1, sizeof bytes, file));
        std::fclose(file);
    } else {
        list = "FRA INT";
    }
    std::vector<MeHudLanguage> out;
    for (size_t at = 0; at < list.size();) {
        const size_t from = list.find_first_not_of(" \t\r\n", at);
        if (from == std::string::npos) break;
        at = std::min(list.find_first_of(" \t\r\n", from), list.size());
        MeHudLanguage language;
        if (me_language_for_code(list.substr(from, at - from), language) &&
            std::find(out.begin(), out.end(), language) == out.end() &&
            folder_present(root + "/game/TdGame/Localization/" + me_language_code(language)) &&
            (!own_letters(language) || vfs::exists(root + "/menus/" + me_language_code(language) + "/UI_Fonts_Final.upk")))
            out.push_back(language);
    }
    if (out.empty()) out.push_back(MeHudLanguage::INT);
    return out;
}

MeHudLanguage me_start_language(const std::vector<MeHudLanguage>& card, const std::string& chosen, int console) {
    const auto has = [&](MeHudLanguage language) { return std::find(card.begin(), card.end(), language) != card.end(); };
    MeHudLanguage language;
    if (me_language_for_code(chosen, language) && has(language)) return language;
    if (me_language_for_console(console, language) && has(language)) return language;
    return card.empty() ? MeHudLanguage::INT : card.front();
}

MeLanguageStart me_language_start(const std::string& root, const std::string& chosen, int console) {
    MeLanguageStart out;
    out.card = me_languages_on_card(root);
    out.language = me_start_language(out.card, chosen, console);
    out.menus = {root + "/menus/" + me_language_code(out.language), root + "/menus"};
    return out;
}

std::string me_captions_path(const std::string& voices, const std::string& code) {
    return voices.substr(0, voices.find_last_of('/') + 1) + code + "/audio.vst";
}

std::string me_voice_dir(const std::string& dir, MeHudLanguage language, const char* file) {
    const auto of = [&](MeHudLanguage l) { return dir + "/" + me_language_code(l); };
    if (vfs::exists(of(language) + "/" + file)) return of(language);
    if (vfs::exists(of(MeHudLanguage::INT) + "/" + file)) return of(MeHudLanguage::INT);
    for (int i = 0; i < kMeLanguages; ++i)
        if (vfs::exists(of(MeHudLanguage(i)) + "/" + file)) return of(MeHudLanguage(i));
    return {};
}

std::string me_missing_voices(const std::string& root, const std::string& chapter, MeHudLanguage language) {
    std::string stage = chapter;
    for (char& ch : stage) ch = char(ch >= 'A' && ch <= 'Z' ? ch + 32 : ch);
    std::vector<std::string> parts{root + "/" + stage};
    if (chapter == "SP00") parts = {root};
    if (chapter == "SP01a") {  // the only one with voices beside each of its two parts
        parts = {root + "/sp01_z0"};
        if (folder_present(root + "/sp01_z2")) parts.push_back(root + "/sp01_z2");
    }
    const bool speaks = language != MeHudLanguage::CZE && language != MeHudLanguage::HUN && language != MeHudLanguage::POR;
    for (const auto& part : parts)
        if (me_voice_dir(part + "/audio", language).empty())
            return part + "/audio/" + me_language_code(speaks ? language : MeHudLanguage::INT);
    return {};
}

std::string settings_language(const std::vector<uint8_t>& content) {
    Record found;
    if (!find(content, found, kMeLanguageSetting) || !found.ours) return {};
    return {content.begin() + ptrdiff_t(found.at + 12), content.begin() + ptrdiff_t(found.end)};
}

static bool set_text(std::vector<uint8_t>& content, uint32_t id, const std::string& code) {
    if (content.empty()) {
        if (code.empty()) return true;
        content.assign(4, 0);
    }
    Record found;
    if (!find(content, found, id)) return false;
    uint32_t count = word(content, 0);
    if (found.ours) {
        content.erase(content.begin() + ptrdiff_t(found.at), content.begin() + ptrdiff_t(found.end));
        --count;
    }
    if (!code.empty()) {
        const size_t at = content.size();
        content.resize(at + 12);
        put_word(content, at, id);
        put_word(content, at + 4, kText);
        put_word(content, at + 8, uint32_t(code.size()));
        content.insert(content.end(), code.begin(), code.end());
        ++count;
    }
    put_word(content, 0, count);
    return true;
}

void set_settings_language(std::vector<uint8_t>& content, const std::string& code) {
    set_text(content, kMeLanguageSetting, code);
}

// Missing on older cards. Only the opt-out needs a record.
constexpr uint32_t kUpdateSetting = 0x4d455550;
bool settings_updates(const std::vector<uint8_t>& content) {
    Record found;
    return content.empty() || (find(content, found, kUpdateSetting) && !found.ours);
}

bool set_settings_updates(std::vector<uint8_t>& content, bool enabled) {
    return set_text(content, kUpdateSetting, enabled ? "" : "off");
}

}  // namespace amr
