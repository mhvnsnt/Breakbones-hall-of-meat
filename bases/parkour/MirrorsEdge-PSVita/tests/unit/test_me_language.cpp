// The ten languages: which one starts, how the save keeps it, and our own texts.
#include <filesystem>
#include <fstream>
#include <map>
#include <set>

#include "core/me_hud.h"
#include "core/me_save.h"
#include "core/me_texts.h"
#include "temp_dir.h"
#include "test.h"
using namespace amr;
using L = MeHudLanguage;

namespace {
void put(const std::string& path, const std::string& bytes) {
    std::filesystem::create_directories(std::filesystem::path(path).parent_path());
    std::ofstream(path, std::ios::binary) << bytes;
}
std::vector<uint8_t> setting(int32_t id, uint32_t type, const std::string& rest) {
    std::vector<uint8_t> out;
    for (uint32_t word : {uint32_t(id), type})
        for (int i = 0; i < 32; i += 8) out.push_back(uint8_t(word >> i));
    out.insert(out.end(), rest.begin(), rest.end());
    return out;
}
uint8_t byte_of_file(const std::string& dir) {
    std::ifstream file(me_profile_path(dir), std::ios::binary);
    std::string bytes((std::istreambuf_iterator<char>(file)), {});
    return uint8_t(bytes.at(17));
}
}  // namespace

TEST(me_language_name_in_the_settings) {
    std::vector<uint8_t> content;
    set_settings_language(content, "");
    CHECK(content.empty());
    CHECK(settings_language(content).empty());
    set_settings_language(content, "POL");
    CHECK(settings_language(content) == "POL");
    CHECK_EQ(content[0], 1u);

    // A number and a text of the game before ours: they stay as they are.
    std::vector<uint8_t> game{2, 0, 0, 0};
    for (const auto& one : {setting(250, 1, std::string("\1\0\0\0\0\0\0\0", 8)), setting(500, 4, std::string("\3\0\0\0abc", 7))})
        game.insert(game.end(), one.begin(), one.end());
    content = game;
    set_settings_language(content, "CZE");
    set_settings_language(content, "RUS");
    CHECK_EQ(content[0], 3u);
    CHECK(settings_language(content) == "RUS");
    CHECK(std::equal(game.begin() + 4, game.end(), content.begin() + 4));
    set_settings_language(content, "");
    CHECK(content == game);

    content = {9, 0, 0, 0, 1};  // damaged: left alone
    const auto damaged = content;
    set_settings_language(content, "RUS");
    CHECK(content == damaged);
    CHECK(settings_language(content).empty());
}

TEST(me_language_saves_are_good_both_ways) {
    amrtest::TempDir root("me-language-XXXXXX");
    std::string error;
    for (int i = 0; i < kMeLanguages; ++i) {
        MeProfile p = default_me_profile(), read;
        p.language = L(i);
        CHECK(save_me_profile(root.path, p, error));
        // The builds before this one refuse any other byte than these two.
        CHECK_EQ(byte_of_file(root.path), unsigned(L(i) == L::FRA ? 0 : 1));
        CHECK(load_me_profile(root.path, read, error));
        CHECK(read.language == (L(i) == L::FRA ? L::FRA : L::INT));
        CHECK(read.chosen_language.empty());
    }
    CHECK(load_me_language(root.path).empty());  // an old save has no name
    save_me_language(root.path, "ITA");
    CHECK(load_me_language(root.path) == "ITA");
}

TEST(me_language_option_keeps_its_name) {
    amrtest::TempDir root("me-language-option-XXXXXX");
    ConfigDb db;
    MeProfile profile = default_me_profile();
    profile.language = L::POL;
    MeHud hud(db, L::POL);
    hud.set_languages({L::POL, L::RUS, L::INT});
    hud.bind_profile(&profile, root.path);
    hud.main_menu(false);
    hud.press(MeHudKey::Up);
    CHECK(hud.press(MeHudKey::Cross) == MeHudAction::Options);
    hud.press(MeHudKey::Down);
    CHECK(hud.press(MeHudKey::Right) == MeHudAction::Language);
    CHECK(hud.state().language == L::RUS);
    CHECK(finish_me_profile_saves(kMeSaveLimitMs));
    CHECK(load_me_language(root.path) == "RUS");
    hud.press(MeHudKey::Left);
    hud.press(MeHudKey::Left);
    CHECK(hud.state().language == L::INT);
    CHECK(profile.chosen_language == "INT");
}

TEST(me_language_start_never_stops) {
    amrtest::TempDir root("me-language-card-XXXXXX");
    CHECK(me_languages_on_card(root.path) == std::vector<L>{L::INT});  // nothing there
    for (const char* code : {"FRA", "INT", "POL", "CZE"}) put(root.path + "/game/TdGame/Localization/" + code + "/a", "");
    CHECK((me_languages_on_card(root.path) == std::vector<L>{L::FRA, L::INT}));  // a card from before the list
    put(root.path + "/languages.txt", "CZE\r\nRUS POL XXX CZE\nINT");
    CHECK(me_languages_on_card(root.path) == std::vector<L>{L::INT});  // their letters are not there
    for (const char* code : {"POL", "CZE"}) put(root.path + "/menus/" + code + "/UI_Fonts_Final.upk", "");
    const auto card = me_languages_on_card(root.path);  // no Russian texts, no language XXX
    CHECK((card == std::vector<L>{L::CZE, L::POL, L::INT}));
    put(root.path + "/languages.txt", "nothing good");
    CHECK(me_languages_on_card(root.path) == std::vector<L>{L::INT});

    CHECK(me_start_language(card, "", 16) == L::POL);     // the console is Polish
    CHECK(me_start_language(card, "INT", 16) == L::INT);  // the player chose
    CHECK(me_start_language(card, "RUS", 18) == L::INT);  // the choice is gone, the console is English
    CHECK(me_start_language(card, "", 2) == L::CZE);      // no French on the card: the first one
    CHECK(me_start_language(card, "???", -1) == L::CZE);
    CHECK(me_start_language({}, "", 0) == L::INT);

    // Each value that the console can give, and some that it cannot: always a language that is there.
    const std::vector<L> all{L::CZE, L::FRA, L::INT, L::DEU, L::ESN, L::ITA, L::POL, L::RUS, L::HUN, L::POR};
    const std::map<int, L> known{{1, L::INT}, {18, L::INT}, {2, L::FRA}, {3, L::ESN}, {4, L::DEU}, {5, L::ITA},
                                 {7, L::POR}, {17, L::POR}, {8, L::RUS}, {16, L::POL}};
    for (int value = -2; value < 70; ++value) {
        const auto found = known.find(value);
        CHECK(me_start_language(all, "", value) == (found == known.end() ? L::CZE : found->second));
        const auto two = me_start_language({L::INT, L::FRA}, "", value);
        CHECK(two == (value == 2 ? L::FRA : L::INT));
    }

    const auto voices = root.path + "/audio";
    CHECK(me_voice_dir(voices, L::CZE).empty());
    put(voices + "/FRA/audio.vap", "");
    CHECK(me_voice_dir(voices, L::CZE) == voices + "/FRA");
    put(voices + "/INT/audio.vap", "");
    CHECK(me_voice_dir(voices, L::CZE) == voices + "/INT");
    put(voices + "/CZE/audio.vap", "");
    CHECK(me_voice_dir(voices, L::CZE) == voices + "/CZE");
}

TEST(me_language_missing_voices_are_named_and_the_menu_comes_back) {
    amrtest::TempDir root("me-language-voices-XXXXXX");
    const auto& r = root.path;
    CHECK(me_missing_voices(r, "SP00", L::FRA) == r + "/audio/FRA");
    CHECK(me_missing_voices(r, "SP00", L::CZE) == r + "/audio/INT");  // it speaks English
    CHECK(me_missing_voices(r, "SP01a", L::RUS) == r + "/sp01_z0/audio/RUS");
    CHECK(me_missing_voices(r, "SP01b", L::INT) == r + "/sp01b/audio/INT");
    for (const char* dir : {"/audio/INT", "/sp01_z0/audio/DEU", "/sp01b/audio/INT"}) put(r + dir + "/audio.vap", "");
    for (const char* chapter : {"SP00", "SP01a", "SP01b"})
        for (int i = 0; i < kMeLanguages; ++i) CHECK(me_missing_voices(r, chapter, L(i)).empty());  // any voices do
    put(r + "/sp01_z2/scene", "");
    CHECK(me_missing_voices(r, "SP01a", L::FRA) == r + "/sp01_z2/audio/FRA");

    ConfigDb db;
    constexpr MeText messages[] = {MeText::NoVoices, MeText::NoChapter, MeText::OtherChapter};
    for (int i = 0; i < 3 * kMeLanguages; ++i) {
        MeHud hud(db, L(i / 3));
        hud.message(messages[i % 3], "ux0:data/MirrorsEdge/sp01_z0/audio/FRA");
        std::vector<MeHudRect> spans;
        hud.draw(spans);
        CHECK(spans.size() > 500 && spans.size() < 10000);
        int bottom = 0;
        for (const auto& s : spans) {
            CHECK(s.x >= 0 && s.y >= 0 && s.x + s.w <= 960 && s.y + s.h <= 544);
            if (s.y < 370 && s.h < 100) bottom = std::max(bottom, s.y + s.h);
        }
        CHECK(bottom < 370);  // the folder ends above the line of the button
        CHECK(hud.press(MeHudKey::Down) == MeHudAction::None);
        CHECK(hud.state().menu == MeHudMenu::Message);
        for (const auto key : {MeHudKey::Cross, MeHudKey::Circle, MeHudKey::Start}) CHECK(hud.press(key) == MeHudAction::QuitToMenu);
        if (const char* out = std::getenv("ME_MESSAGE_PICTURES")) {
            std::vector<uint8_t> image(960 * 544 * 3);
            for (const auto& s : spans)
                for (int y = s.y; y < s.y + s.h; ++y)
                    for (int x = s.x; x < s.x + s.w; ++x)
                        for (int k = 0; k < 3; ++k) image[size_t((y * 960 + x) * 3 + k)] = uint8_t(s.rgba >> (24 - 8 * k));
            std::ofstream file(std::string(out) + "/" + me_language_code(L(i / 3)) + std::to_string(i % 3) + ".ppm", std::ios::binary);
            file << "P6\n960 544\n255\n";
            file.write(reinterpret_cast<const char*>(image.data()), std::streamsize(image.size()));
        }
    }
}

TEST(me_language_texts_have_their_letters) {
    for (int text = 0; text < int(MeText::Count); ++text)
        for (int i = 0; i < kMeLanguages; ++i) {
            const std::string line = me_text(MeText(text), L(i));
            CHECK(!line.empty());
            for (const char32_t c : me_letters(line)) CHECK(me_has_glyph(c));
            if (MeText(text) == MeText::WallrunHint) {
                CHECK(line.find("%1") != std::string::npos);
                CHECK(line.find("%2") != std::string::npos);
            }
        }
    std::set<std::string> banners;
    for (int i = 0; i < kMeLanguages; ++i) {
        const std::string word = me_loading_banner(L(i));
        CHECK(word.size() > 9 && word.find(' ') == (L(i) == L::DEU ? 4 : std::string::npos));
        banners.insert(word);
    }
    CHECK_EQ(banners.size(), size_t(kMeLanguages));
    CHECK(me_letters("\xd1\x91\xc5\x82\xc5\xbc\xc3\x9f\xc5\x91\xd1\x8f") == U"\u0401\u0141\u017bSS\u0150\u042f");
    CHECK(MeHud::button("GBA_Accept", L::RUS) == std::string("[") + me_text(MeText::Cross, L::RUS) + "]");
}
