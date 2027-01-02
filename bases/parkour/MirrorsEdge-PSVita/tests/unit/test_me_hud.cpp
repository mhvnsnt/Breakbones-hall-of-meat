#include <cstdlib>

#include "core/me_hud.h"
#include "test.h"

using namespace amr;

TEST(me_hud_select_reads_the_chapter_and_both_objectives_from_the_card) {
    const char* root = std::getenv("ME_DATA_ROOT");
    if (!root) {
        amrtest::skip("ME_DATA_ROOT unset");
        return;
    }
    const char* const ids[] = {"SP01b", "SP02", "SP03", "SP04", "SP05", "SP06", "SP07", "SP08", "SP09"};
    const char* const providers[] = {"OBJ_1", "OBJ_2", "OBJ_3", "OBJ4", "OBJ5", "OBJ_6", "OBJ_7", "OBJ_8", "OBJ_9"};
    for (auto language : {MeHudLanguage::FRA, MeHudLanguage::INT}) {
        ConfigDb db;
        std::string why;
        CHECK(load_pc_config(std::string(root) + "/game", me_language_code(language), &db, &why));
        MeHud hud(db, language);
        hud.enter_game();
        for (size_t i = 0; i < std::size(ids); ++i) {
            hud.set_chapter_id(ids[i]);
            CHECK(hud.press(MeHudKey::Select) == MeHudAction::Objectives);
            const auto& page = hud.state();
            CHECK(page.title == (language == MeHudLanguage::FRA ? "OBJECTIFS" : "OBJECTIVES"));
            const auto field = [&](const std::string& section, const char* key) {
                const auto* group = db.section("TdGame", section);
                const auto* value = group ? group->find(key) : nullptr;
                CHECK(value && !value->value.empty());
                return value ? localized_text(value->value) : std::string{};
            };
            const auto title = field(std::string(ids[i]) + " UIDataProvider_TdMaps", "MapName");
            const auto a = field(std::string(providers[i]) + "A UIDataProvider_TdGameObjectiveProvider", "FriendlyName");
            const auto b = field(std::string(providers[i]) + "B UIDataProvider_TdGameObjectiveProvider", "FriendlyName");
            CHECK(page.items.size() == 4 && page.items[0] == title && page.items[1] == a && page.items[2] == b);
            CHECK(page.selection == 3 && page.items.back().find("[SELECT]") == 0);
            CHECK(hud.press(MeHudKey::Select) == MeHudAction::Resume);
        }
    }
}

TEST(me_hud_select_never_shows_training_for_a_story_without_texts) {
    ConfigDb db;
    std::string why;
    CHECK(merge_pc_config("TdGame.int", "[CHALLENGE1 UIDataProvider_TdTutorialChallenge]\nFriendlyName=Drill\n", &db, &why));
    MeHud hud(db, MeHudLanguage::INT);
    hud.enter_game();
    hud.set_chapter_id("SP00");
    hud.press(MeHudKey::Select);
    CHECK(hud.state().items.front() == "Drill");
    hud.set_chapter_id("SP05");
    CHECK(hud.state().items.front() == "SP05");
    hud.set_chapter_id("SP01B");
    CHECK(hud.state().items.size() == 5);
}

TEST(me_hud_game_time_stops_in_pause_and_voice_uses_offsets) {
    ConfigDb db;
    std::string why;
    CHECK(merge_pc_config("TdGameUI.int", "[TdTutorialMessages]\nStep=<StringAliasBindings:GBA_Jump> up\n"
                          "[TdPause]\nResumeGameText=Continue\n", &db, &why));
    CHECK(merge_pc_config("A_VO_SP00.int", "[Sample SoundNodeWave]\n"
                          "Subtitles[0]=(Text=\" \", Time=0)\n"
                          "Subtitles[1]=(Text=\"One, two\", Time=0.25)\n"
                          "Subtitles[2]=(Text=\"Three\", Time=1)\n", &db, &why));
    MeHud hud(db, MeHudLanguage::INT);
    const auto& state = hud.state();
    CHECK(hud.prompt("Step", 1200));
    CHECK(state.prompt == "[L] up");
    CHECK(hud.voice("Sample", 1800));
    CHECK(state.subtitle.empty());
    hud.tick(250);
    CHECK(state.subtitle == "One, two");
    CHECK(hud.press(MeHudKey::Start) == MeHudAction::Pause);
    CHECK(state.items.size() == 5 && state.items[0] == "Continue");
    hud.tick(5000);
    CHECK(state.subtitle_ms == 750 && state.prompt_ms == 950);
    CHECK(hud.press(MeHudKey::Up) == MeHudAction::None);
    CHECK(state.selection == 4);
    CHECK(hud.press(MeHudKey::Circle) == MeHudAction::Resume);
    hud.tick(950);
    CHECK(state.subtitle == "Three" && state.prompt.empty());
    hud.tick(600);
    CHECK(state.subtitle.empty() && state.subtitle_ms == 0);
    CHECK(!hud.voice("missing", 1000) && !hud.prompt("missing"));
    hud.main_menu(false);
    hud.press(MeHudKey::Down);
    CHECK(state.items.size() == 1 && hud.press(MeHudKey::Cross) == MeHudAction::StartSP00);
    hud.main_menu(true);
    hud.press(MeHudKey::Down);
    CHECK(hud.press(MeHudKey::Cross) == MeHudAction::StartSP01);
    hud.enter_game();
    hud.press(MeHudKey::Start);
    hud.press(MeHudKey::Down);
    CHECK(hud.press(MeHudKey::Cross) == MeHudAction::LastCheckpoint);
    hud.press(MeHudKey::Down);
    CHECK(hud.press(MeHudKey::Cross) == MeHudAction::Restart);
    hud.press(MeHudKey::Up);
    hud.press(MeHudKey::Up);
    CHECK(hud.press(MeHudKey::Cross) == MeHudAction::Resume);
}

TEST(me_hud_wallrun_retry_explains_the_angle_and_keeps_script_timing) {
    ConfigDb db;
    std::string why;
    CHECK(merge_pc_config("TdGameUI.int", "[TdTutorialMessages]\nVJumpGrab=First\nBalance=Second\n",
                          &db, &why));
    for (auto lang : {MeHudLanguage::FRA, MeHudLanguage::INT}) {
        MeHud hud(db, lang);
        const auto& state = hud.state();
        hud.enter_game();
        hud.tutorial_challenge_started(17);
        CHECK(hud.prompt("VJumpGrab", 1600));
        hud.tutorial_move_changed(15, 50);
        hud.tutorial_move_changed(17, 5);
        hud.tutorial_move_changed(17, 12);
        CHECK(state.prompt == "First");
        hud.tick(200);
        hud.tutorial_move_changed(17, 50);
        CHECK_EQ(state.prompt_ms, 1400u);
        CHECK(state.prompt.find(lang == MeHudLanguage::FRA ? "gauche" : "left") != std::string::npos);
        CHECK(state.prompt.find(lang == MeHudLanguage::FRA ? "[DROITE]" : "[RIGHT]") != std::string::npos);
        CHECK(state.prompt.find("[L]") != state.prompt.rfind("[L]"));
        hud.tick(1400);
        CHECK(state.prompt.empty());
        hud.tutorial_challenge_started(0);
        hud.tutorial_challenge_started(17);
        CHECK(hud.prompt("Balance"));
        CHECK(state.prompt == "Second");
        CHECK(hud.prompt("VJumpGrab"));
        CHECK(state.prompt != "First");
        hud.tutorial_challenge_started(34);
        CHECK(hud.prompt("VJumpGrab"));
        CHECK(state.prompt == "First");
        hud.tutorial_move_changed(17, 50);
        hud.enter_game();
        CHECK(hud.prompt("VJumpGrab"));
        CHECK(state.prompt == "First");
    }
}

TEST(me_hud_gog_fra_int_labels_aliases_and_active_cues) {
    const char* root = std::getenv("ME_DATA_ROOT");
    if (!root) return;
    ConfigDb db;
    std::string why;
    const auto game = std::string(root) + "/game";
    CHECK(load_pc_config(game, "FRA", &db, &why));
    MeHud hud(db, MeHudLanguage::FRA);
    auto check_prompts = [&] {
        const auto* section = db.section("TdGameUI", "TdTutorialMessages");
        CHECK(section && section->keys.size() >= 40);
        if (!section) return;
        std::vector<MeHudRect> spans;
        CHECK(hud.prompt("VJumpGrab"));
        hud.tutorial_move_changed(17, 50);
        CHECK(hud.state().prompt.find(hud.state().language == MeHudLanguage::FRA
                                     ? "gauche" : "left") != std::string::npos);
        hud.draw(spans);
        for (const auto& r : spans)
            CHECK(r.x >= 0 && r.y >= 0 && r.x+r.w <= 960 && r.y+r.h <= 544);
        hud.tutorial_challenge_started(34);
        for (const auto& key : section->keys) {
            CHECK(hud.prompt(key.key));
            CHECK(hud.state().prompt.find("<StringAlias") == std::string::npos);
            CHECK(hud.state().prompt.find("%SixAxis") == std::string::npos);
            hud.draw(spans);
            for (const auto& r : spans)
                CHECK(r.x >= 0 && r.y >= 0 && r.x+r.w <= 960 && r.y+r.h <= 544);
        }
    };
    check_prompts();
    db = {};
    CHECK(load_pc_config(game, "INT", &db, &why));
    hud.load_catalog(db, MeHudLanguage::INT);
    const auto& state = hud.state();
    hud.main_menu(true);
    CHECK(state.items.size() == 2 && state.items[0].find("ENTRAINEMENT") != std::string::npos);
    CHECK(state.items.size() == 2 && state.items[1].find("LE FIL") != std::string::npos);
    hud.enter_game();
    CHECK(hud.prompt("Balance"));
    CHECK(state.prompt.find("[STICK G]") == 0 && state.prompt.find('%') == std::string::npos);
    CHECK(hud.prompt("FirstJump") && state.prompt.find("[L] pour") == 0);
    CHECK(hud.voice("A_VO_SP00_Opening_1_1_Merc_", 15000));
    CHECK(state.subtitle.find("Entra\xc3\xaenement") == 0);
    hud.tick(4200);
    CHECK(state.subtitle.find("alors") == 0);
    hud.press(MeHudKey::Start);
    CHECK(state.items.size() == 5 && state.items[0] == "REPRENDRE");
    hud.press(MeHudKey::Up);
    hud.press(MeHudKey::Up);
    CHECK(hud.press(MeHudKey::Right) == MeHudAction::Language);
    CHECK(state.language == MeHudLanguage::INT);
    CHECK(state.items.size() == 5 && state.items[0] == "RESUME GAME");
    CHECK(state.prompt.find("[L] to jump") == 0);
    CHECK(state.subtitle.find("and now") == 0);
    hud.press(MeHudKey::Circle);
    hud.tick(5900);
    CHECK(state.subtitle.find("Celeste") == 0);
    CHECK(hud.caption("Scene01[0]", 2000) && state.subtitle.find("Once") == 0);
    CHECK(hud.prompt("MCDesc[0]") && state.prompt.find("[CROSS]") == 0);
    check_prompts();
    CHECK(MeHud::button("SpaceBar", state.language) == MeHud::button("XboxTypeS_LeftShoulder", state.language));
    CHECK(MeHud::button("GBA_Jump", state.language, true) == "[R]" && MeHud::button("GBA_Jump", state.language) == "[L]");
    CHECK(MeHud::button("GBA_Crouch", state.language, true) == "[L]" && MeHud::button("GBA_Crouch", state.language) == "[R]");
}

TEST(me_hud_bitmap_reticle_accents_and_wrapping) {
    ConfigDb db;
    MeHud hud(db, MeHudLanguage::FRA);
    std::vector<MeHudRect> spans;
    hud.draw(spans);
    CHECK(!spans.empty() && spans.back().x * 2 + spans.back().w == 960);
    CHECK(!spans.empty() && spans.back().y * 2 + spans.back().h == 544);
    hud.set_scope(true, true);
    hud.draw(spans);
    CHECK(spans.empty());
    hud.set_reticle(MeHudState::Reticle::Off);
    hud.set_scope(true, false);  // the rifle asked for a sight, but the texture or shader was unavailable
    hud.draw(spans);
    CHECK(!spans.empty());
    hud.set_scope(false, false);
    hud.draw(spans);
    CHECK(spans.empty());
    hud.set_progress("E", {});
    hud.draw(spans);
    const auto plain = spans.size();
    hud.set_progress("\xc3\xa9", {});
    hud.draw(spans);
    CHECK(spans.size() > plain);
    hud.set_progress(std::string(250, 'A'), "CP 01");
    hud.draw(spans);
    CHECK(spans.size() > 100);
    for (const auto& r : spans) {
        CHECK(r.x >= 0 && r.y >= 0 && r.w > 0 && r.h > 0);
        CHECK(r.x + r.w <= 960 && r.y + r.h <= 544);
    }
    hud.press(MeHudKey::Start);
    hud.press(MeHudKey::Up);
    CHECK(hud.press(MeHudKey::Cross) == MeHudAction::QuitToMenu);
}
