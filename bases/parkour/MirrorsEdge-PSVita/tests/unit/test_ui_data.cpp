// The data behind the menus: texts, stores, lists, profile.
#include <filesystem>
#include <fstream>

#include "core/me_save.h"
#include "temp_dir.h"
#include "core/config.h"
#include "test.h"
using namespace amr;
using namespace amrtest;

TEST(ui_data_localized_text) {
    // Each answer is the one of 0113ab20, run beside it.
    CHECK(localized_text("plain") == "plain");
    CHECK(localized_text("\"quoted\"") == "quoted");
    CHECK(localized_text("\"open") == "open");
    CHECK(localized_text("a \"b\"") == "a \"b\"");
    CHECK(localized_text("\"a\\\\b\\\"c\"") == "a\\b\"c");
    CHECK(localized_text("\"a\\41b\"") == "aAb");
    CHECK(localized_text("\"a\\nxb\"") == "ab");
    CHECK(localized_text("\"a\\n\xe8\xa7\x92\xe5\xba\xa6\"") == "a\xe5\xba\xa6");  // a letter is one step
    CHECK(localized_text("a\\nb\\tc\\rd\\N\\\"") == "a\nb\tc\rd\\N\\\"");
    CHECK(localized_text("%GAME%Font") == "TdFont");
    CHECK(localized_text("%game%Font") == "%game%Font");
}

TEST(ui_data_localize_order) {
    ConfigDb db; std::string err;
    CHECK(merge_pc_config("Test.int", "[Menu]\r\nOne=\"English\"\r\nTwo=\"Kept ### note\"\r\n", &db, &err));
    CHECK(merge_pc_config("Test.deu", "[Menu]\r\nOne=Erste\r\nOne=Letzte\r\n", &db, &err));
    CHECK(localize(db, "menu", "ONE", "test") == "Letzte");
    CHECK(localize(db, "Menu", "Two", "Test") == "Kept ");
    CHECK(localize(db, "Menu", "Three", "Test").empty());
    CHECK(localize(db, "Menu", "One", "Other").empty());
}

TEST(ui_data_settings_file) {
    amrtest::TempDir root("ui-data-settings-XXXXXX");
    const std::string path = root.path + "/settings.sav";
    auto damage = [](const std::string& file) {
        std::fstream stream(file, std::ios::in | std::ios::out | std::ios::binary);
        stream.seekp(-1, std::ios::end);
        stream.put('\x7f');
    };
    std::vector<uint8_t> content;
    std::string error;
    CHECK(load_me_settings(root.path, content, error) == MeSettingsFile::None);

    MeProfile old;  // the save that a player has today: no settings.sav beside it
    old.audio_volume = 70;
    old.current_chapter = MeChapter::SP04;
    CHECK(save_me_profile(root.path, old, error));
    CHECK(load_me_settings(root.path, content, error) == MeSettingsFile::None);

    const std::vector<uint8_t> first{1, 2, 3}, second{4, 5, 6, 7};
    for (const auto& one : {first, second}) {
        save_me_settings_later(root.path, one);
        CHECK(finish_me_profile_saves(kMeSaveLimitMs));
        CHECK(load_me_settings(root.path, content, error) == MeSettingsFile::Good);
        CHECK(content == one);
    }
    MeProfile kept;
    CHECK(load_me_profile(root.path, kept, error));
    CHECK(kept.audio_volume == 70);
    CHECK(kept.current_chapter == MeChapter::SP04);

    damage(path);  // the copy of the save before takes over
    CHECK(load_me_settings(root.path, content, error) == MeSettingsFile::Good);
    CHECK(content == first);
    damage(path + ".bak");
    CHECK(load_me_settings(root.path, content, error) == MeSettingsFile::Bad);
}
