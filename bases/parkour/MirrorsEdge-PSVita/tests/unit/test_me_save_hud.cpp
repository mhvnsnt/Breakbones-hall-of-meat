#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>
#ifndef _WIN32
#include <csignal>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "core/card_writer.h"
#include "core/me_hud.h"
#include "core/me_menus.h"
#include "core/me_save.h"
#include "temp_dir.h"
#include "test.h"
#include "vita/me_hud_gxm.h"
#include "vita/me_menu_start.h"
#include "vita/me_ui_gxm.h"

using namespace amr;

namespace {

std::vector<uint8_t> read_bytes(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void write_bytes(const std::string& path, const std::vector<uint8_t>& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
}

void check_same_profile(const MeProfile& a, const MeProfile& b) {
    CHECK(a.perf_mode == b.perf_mode);
    CHECK(a.language == b.language);
    CHECK_NEAR(a.look_sensitivity, b.look_sensitivity, 0.00001);
    CHECK(a.invert_y == b.invert_y);
    CHECK(a.reticle == b.reticle);
    CHECK(a.subtitles_enabled == b.subtitles_enabled);
    CHECK_EQ(a.audio_volume, b.audio_volume);
    CHECK(a.sp00_completed == b.sp00_completed);
    CHECK_EQ(a.sp00_best_challenge, b.sp00_best_challenge);
    CHECK(a.current_chapter == b.current_chapter);
    CHECK(a.last_checkpoint_name == b.last_checkpoint_name);
    CHECK(a.saved_pawn_pos.valid == b.saved_pawn_pos.valid);
    CHECK_NEAR(a.saved_pawn_pos.x, b.saved_pawn_pos.x, 0.00001);
    CHECK_NEAR(a.saved_pawn_pos.y, b.saved_pawn_pos.y, 0.00001);
    CHECK_NEAR(a.saved_pawn_pos.z, b.saved_pawn_pos.z, 0.00001);
    CHECK_NEAR(a.saved_pawn_pos.yaw, b.saved_pawn_pos.yaw, 0.00001);
    CHECK_EQ(a.total_play_seconds, b.total_play_seconds);
}

void check_rects_in_bounds(const std::vector<MeHudRect>& rects) {
    CHECK(!rects.empty());
    CHECK(rects.size() < vita::MeHudGxm::max_quads);
    for (const auto& r : rects) {
        CHECK(r.x >= 0 && r.y >= 0 && r.w > 0 && r.h > 0);
        CHECK(r.x + r.w <= 960 && r.y + r.h <= 544);
    }
}

void open_options_from_main(MeHud& hud) {
    hud.press(MeHudKey::Down);
    hud.press(MeHudKey::Down);
    hud.press(MeHudKey::Down);
    CHECK(hud.press(MeHudKey::Cross) == MeHudAction::Options);
    CHECK(hud.state().menu == MeHudMenu::Options);
}

}  // namespace

TEST(me_save_profile_roundtrip_binary_layout_and_reset) {
    CHECK(std::string(kMeVitaSaveDir) == "ux0:data/MirrorsEdge/save");
    amrtest::TempDir root("me-save-round-XXXXXX");
    const std::string dir = root.path + "/nested/save";
    MeProfile p = default_me_profile();
    CHECK(p.perf_mode == MePerfMode::Quality30);
    CHECK(p.language == MeHudLanguage::FRA);
    CHECK_NEAR(p.look_sensitivity, 1.0, 0.00001);
    CHECK(!p.invert_y && p.reticle == MeReticle::Dot);
    CHECK(p.subtitles_enabled && p.audio_volume == 100);
    CHECK(!p.sp00_completed && p.current_chapter == MeChapter::SP00);
    const auto performance = me_perf_video_mode(MePerfMode::Performance60);
    const auto quality = me_perf_video_mode(MePerfMode::Quality30);
    CHECK_EQ(performance.width, 960);
    CHECK_EQ(performance.height, 544);
    CHECK_NEAR(performance.render_scale, 1.0, 0.00001);
    CHECK_NEAR(quality.render_scale, 1.0, 0.00001);
    CHECK_EQ(me_present_interval(MePerfMode::Performance60), 1u);
    CHECK_EQ(me_present_interval(MePerfMode::Quality30), 2u);
    CHECK_EQ(performance.fps_cap, 60);
    CHECK_EQ(quality.width, 960);
    CHECK_EQ(quality.height, 544);
    CHECK_EQ(quality.fps_cap, 30);

    p.perf_mode = MePerfMode::Performance60;
    p.language = MeHudLanguage::INT;
    p.look_sensitivity = 1.7f;
    p.invert_y = true;
    p.reticle = MeReticle::Off;
    p.subtitles_enabled = false;
    p.audio_volume = 80;
    p.sp00_completed = true;
    p.sp00_best_challenge = 3;
    p.current_chapter = MeChapter::SP01;
    p.last_checkpoint_name = "CP-04 roof";
    p.saved_pawn_pos = {-123.5f, 42.25f, 900.75f, 1.75f, true};
    p.total_play_seconds = 123456;

    std::string error;
    CHECK(save_me_profile(dir, p, error));
    CHECK(error.empty());
    const auto path = me_profile_path(dir);
    CHECK(std::filesystem::exists(path));
    CHECK(!std::filesystem::exists(path + ".tmp"));
    CHECK_EQ(std::filesystem::file_size(path), kMeProfileFileBytes);

    const auto bytes = read_bytes(path);
    CHECK_EQ(bytes.size(), kMeProfileFileBytes);
    CHECK(bytes[0] == 'M' && bytes[1] == 'E' && bytes[2] == 'P' && bytes[3] == '1');
    CHECK_EQ(bytes[4], 1u);
    CHECK_EQ(bytes[8], uint8_t(kMeProfileFileBytes));
    MeProfile loaded;
    CHECK(load_me_profile(dir, loaded, error));
    CHECK(error.empty());
    check_same_profile(p, loaded);

    amrtest::TempDir second_root("me-save-deterministic-XXXXXX");
    const std::string second = second_root.path + "/save";
    CHECK(save_me_profile(second, p, error));
    CHECK(read_bytes(path) == read_bytes(me_profile_path(second)));

    reset_me_profile_progress(loaded);
    CHECK(!loaded.sp00_completed && loaded.sp00_best_challenge == 0);
    CHECK(loaded.current_chapter == MeChapter::SP00);
    CHECK(loaded.last_checkpoint_name.empty() && !loaded.saved_pawn_pos.valid);
    CHECK_EQ(loaded.total_play_seconds, 0u);
    CHECK(loaded.perf_mode == MePerfMode::Performance60);
    CHECK_NEAR(loaded.look_sensitivity, 1.7, 0.00001);
    CHECK_EQ(loaded.audio_volume, 80u);
}

TEST(me_save_hud_flight_and_q14_profile) {
    amrtest::TempDir root("me-save-flight-XXXXXX");
    // Literal v1 Edge profile, including the original CRC. Do not generate
    // this fixture with the encoder under test.
    std::vector<uint8_t> legacy{
        'M','E','P','1', 1,0,0,0, 144,0,0,0, 0xb8,0xe2,0xb9,0xd6,
        1,0,10,14,100,0,1,0, 0,0,0,0, 12,0,0,0,
        'N','e','w','s','_','C','h','o','p','p','e','r'
    };
    legacy.resize(144);
    const auto path = me_profile_path(root.path);
    write_bytes(path, legacy);
    MeProfile profile, loaded;
    std::string error;
    CHECK(load_me_profile(root.path, profile, error));
    CHECK(profile.current_chapter == MeChapter::SP01 && profile.last_checkpoint_name == "News_Chopper");
    CHECK(save_me_profile(root.path, profile, error));
    CHECK(read_bytes(path) == legacy);
    profile.current_chapter = MeChapter::SP01b;
    profile.last_checkpoint_name = "Office";
    CHECK(save_me_profile(root.path, profile, error));
    CHECK(load_me_profile(root.path, loaded, error));
    check_same_profile(profile, loaded);
    CHECK(read_bytes(path + ".bak") == legacy);
    for (size_t i = 0; i < std::size(kMeChapterIds); ++i) {
        loaded.current_chapter = MeChapter(i);
        MeChapter found{};
        CHECK(me_chapter_for_id(me_chapter_id(loaded.current_chapter), found) && found == loaded.current_chapter);
        CHECK(save_me_profile(root.path, loaded, error) && load_me_profile(root.path, profile, error));
        CHECK(profile.current_chapter == loaded.current_chapter);
    }
    loaded.current_chapter = MeChapter(std::size(kMeChapterIds));
    CHECK(!save_me_profile(root.path, loaded, error));
}

TEST(me_save_hud_flight_menu_installation) {
    MeProfile profile;
    profile.sp00_completed = true;
    profile.last_checkpoint_name = "Office";
    ConfigDb db;
    MeHud hud(db, MeHudLanguage::FRA);
    hud.bind_profile(&profile);
    hud.main_menu(true);
    const auto original = hud.state().items;
    CHECK_EQ(original.size(), 4u);
    CHECK(original.back() == "Options");
    hud.main_menu(true, true);
    CHECK_EQ(hud.state().items.size(), 5u);
    CHECK(hud.state().items[3] == "Chapitre 1 : Flight");
    std::vector<MeHudRect> spans;
    hud.draw(spans);
    check_rects_in_bounds(spans);
    int bars = 0, bottom = 0;
    for (const auto& r : spans) {
        if (r.x != 88 || r.w != 756) continue;
        ++bars;
        bottom = r.y + r.h;
    }
    CHECK_EQ(bars, 5);
    CHECK(bottom < 448); // SP00 summary and checkpoint start at 448 and 464.
    for (int i = 0; i < 3; ++i) hud.press(MeHudKey::Down);
    CHECK(hud.press(MeHudKey::Cross) == MeHudAction::StartChapter);
    CHECK(hud.chosen_chapter() == MeChapter::SP01b);
    // One row for all chapters, changed with Left and Right; it opens on the saved one.
    profile.current_chapter = MeChapter::SP02;
    hud.main_menu(true, {MeChapter::SP01b, MeChapter::SP02});
    CHECK_EQ(hud.state().items.size(), 5u);
    CHECK(hud.state().items[3] == "< Chapitre 2 : Jacknife >");
    for (int i = 0; i < 3; ++i) hud.press(MeHudKey::Down);
    CHECK(hud.press(MeHudKey::Cross) == MeHudAction::StartChapter && hud.chosen_chapter() == MeChapter::SP02);
    CHECK(hud.press(MeHudKey::Right) == MeHudAction::None && hud.chosen_chapter() == MeChapter::SP01b);
    CHECK(hud.state().items[3] == "< Chapitre 1 : Flight >" && hud.state().selection == 3);
    hud.press(MeHudKey::Left);
    CHECK(hud.chosen_chapter() == MeChapter::SP02);
    profile.current_chapter = MeChapter::SP00;
    hud.main_menu(true, false);
    CHECK(hud.state().items == original);
    hud.bind_profile(nullptr);
    hud.main_menu(false, true);
    hud.press(MeHudKey::Down);
    CHECK(hud.press(MeHudKey::Cross) == MeHudAction::StartChapter);
}

TEST(me_save_corruption_uses_backup_then_defaults) {
    amrtest::TempDir root("me-save-corrupt-XXXXXX");
    const std::string dir = root.path + "/save";
    const auto path = me_profile_path(dir);
    std::string error;

    MeProfile first = default_me_profile();
    first.audio_volume = 80;
    first.look_sensitivity = 1.3f;
    CHECK(save_me_profile(dir, first, error));
    MeProfile newer = first;
    newer.audio_volume = 90;
    newer.look_sensitivity = 1.4f;
    CHECK(save_me_profile(dir, newer, error));
    CHECK(std::filesystem::exists(path + ".bak"));

    auto corrupted = read_bytes(path);
    corrupted[40] ^= 0x5a;
    write_bytes(path, corrupted);
    MeProfile loaded;
    CHECK(load_me_profile(dir, loaded, error));
    check_same_profile(first, loaded);

    std::filesystem::resize_file(path, 20);
    loaded = default_me_profile();
    CHECK(load_me_profile(dir, loaded, error));
    check_same_profile(first, loaded);

    corrupted = read_bytes(path + ".bak");
    corrupted[0] = 'X';
    write_bytes(path + ".bak", corrupted);
    CHECK(!load_me_profile(dir, loaded, error));
    CHECK(!error.empty());
    MeProfile defaults = default_me_profile();
    check_same_profile(defaults, loaded);

    amrtest::TempDir empty_root("me-save-empty-XXXXXX");
    error.clear();
    CHECK(!load_me_profile(empty_root.path + "/missing", loaded, error));
    CHECK(!error.empty());
    check_same_profile(defaults, loaded);
}

TEST(me_save_rejects_out_of_range_profiles) {
    amrtest::TempDir root("me-save-invalid-XXXXXX");
    std::string error;
    MeProfile p = default_me_profile();
    p.look_sensitivity = 0.49f;
    CHECK(!save_me_profile(root.path, p, error));
    p = default_me_profile();
    p.look_sensitivity = 1.75f;
    CHECK(!save_me_profile(root.path, p, error));
    p = default_me_profile();
    p.audio_volume = 55;
    CHECK(!save_me_profile(root.path, p, error));
    p = default_me_profile();
    p.last_checkpoint_name.assign(65, 'x');
    CHECK(!save_me_profile(root.path, p, error));
    p = default_me_profile();
    p.perf_mode = MePerfMode(7);
    CHECK(!save_me_profile(root.path, p, error));
    CHECK(!std::filesystem::exists(me_profile_path(root.path)));
}

TEST(me_updater_settings_are_accessible_with_the_real_menu_installed) {
    using namespace amr::vita;
    CHECK(!use_real_title(false, 0));
    CHECK(use_real_title(true, 0));
    CHECK(use_real_title(true, MeMenuPad::L | MeMenuPad::Start));
    CHECK(use_real_title(true, MeMenuPad::R));
    CHECK(!use_real_title(true, MeMenuPad::L | MeMenuPad::R));
    amrtest::TempDir root("me-menu-settings-XXXXXX");
    MeProfile profile{};
    read_menu_settings(profile, root.path);
    CHECK(profile.check_updates && profile.chosen_language.empty());
    save_me_language(root.path, "ITA");
    CHECK(save_me_updates(root.path, false));
    read_menu_settings(profile, root.path);
    CHECK(!profile.check_updates && profile.chosen_language == "ITA");
    CHECK(!std::filesystem::exists(me_profile_path(root.path)));
}

TEST(me_updater_option_preserves_language_and_profile) {
    amrtest::TempDir root("me-updates-XXXXXX");
    MeProfile profile = default_me_profile();
    profile.language = MeHudLanguage::INT;
    std::string error;
    CHECK(save_me_profile(root.path, profile, error));
    const auto before = read_bytes(me_profile_path(root.path));
    CHECK_EQ(before.size(), 144u);
    save_me_language(root.path, "ITA");
    CHECK(load_me_updates(root.path));
    ConfigDb db;
    MeHud hud(db, MeHudLanguage::INT);
    hud.bind_profile(&profile, root.path);
    hud.main_menu(false);
    hud.press(MeHudKey::Up);
    CHECK(hud.press(MeHudKey::Cross) == MeHudAction::Options);
    hud.press(MeHudKey::Up);
    CHECK(hud.state().items.back() == "Check for Updates : On");
    CHECK(hud.press(MeHudKey::Cross) == MeHudAction::OptionChanged);
    CHECK(hud.state().items.back() == "Check for Updates : Off");
    CHECK(!load_me_updates(root.path));
    CHECK(load_me_language(root.path) == "ITA");
    save_me_language(root.path, "FRA");
    CHECK(!load_me_updates(root.path));
    CHECK(hud.press(MeHudKey::Left) == MeHudAction::OptionChanged);
    CHECK(load_me_updates(root.path));
    CHECK(read_bytes(me_profile_path(root.path)) == before);
}

TEST(me_save_hud_options_navigation_fra_int_and_pause) {
    ConfigDb db;
    MeProfile profile = default_me_profile();
    MeHud hud(db, MeHudLanguage::FRA);
    hud.bind_profile(&profile);
    hud.main_menu(true);

    CHECK(hud.state().menu == MeHudMenu::Main);
    CHECK_EQ(hud.state().items.size(), 4u);
    CHECK(hud.state().items[0] == "Continuer");
    CHECK(hud.state().items[1] == "SP00 - Entraînement");
    CHECK(hud.state().items[2] == "SP01 - Prologue");
    CHECK(hud.state().items[3] == "Options");
    CHECK(hud.press(MeHudKey::Cross) == MeHudAction::Continue);
    hud.press(MeHudKey::Down);
    CHECK(hud.press(MeHudKey::Cross) == MeHudAction::StartSP00);
    hud.press(MeHudKey::Down);
    CHECK(hud.press(MeHudKey::Cross) == MeHudAction::StartSP01);
    hud.press(MeHudKey::Down);
    CHECK(hud.press(MeHudKey::Cross) == MeHudAction::Options);
    CHECK(hud.state().menu == MeHudMenu::Options);
    CHECK_EQ(hud.state().items.size(), 8u);
    CHECK(hud.state().items[0].find("Mode graphique : Qualité (30 FPS)") == 0);
    CHECK(hud.state().items[1].find("Langue : Français (FRA)") == 0);
    CHECK(hud.state().items.back() == "Vérifier les mises à jour : Oui");
    hud.press(MeHudKey::Up);
    CHECK(hud.press(MeHudKey::Cross) == MeHudAction::OptionChanged);
    CHECK(hud.state().items.back() == "Vérifier les mises à jour : Non");
    hud.press(MeHudKey::Down);

    CHECK(hud.press(MeHudKey::Cross) == MeHudAction::PerformanceMode);
    CHECK(profile.perf_mode == MePerfMode::Performance60);
    CHECK(hud.state().items[0].find("60 FPS (débloqué)") != std::string::npos);
    hud.press(MeHudKey::Down);
    CHECK(hud.press(MeHudKey::Cross) == MeHudAction::Language);
    CHECK(profile.language == MeHudLanguage::INT);
    CHECK(hud.state().language == MeHudLanguage::INT);
    CHECK(hud.state().items[1].find("Language : English (INT)") == 0);

    hud.press(MeHudKey::Down);
    CHECK(hud.press(MeHudKey::Right) == MeHudAction::OptionChanged);
    CHECK_NEAR(profile.look_sensitivity, 1.1, 0.00001);
    for (int i = 0; i < 10; ++i) hud.press(MeHudKey::Right);
    CHECK_NEAR(profile.look_sensitivity, 2.0, 0.00001);
    for (int i = 0; i < 20; ++i) hud.press(MeHudKey::Left);
    CHECK_NEAR(profile.look_sensitivity, 0.5, 0.00001);
    CHECK(hud.press(MeHudKey::Left) == MeHudAction::None);
    CHECK_NEAR(profile.look_sensitivity, 0.5, 0.00001);
    CHECK(hud.state().items[2].find("50%") != std::string::npos);

    hud.press(MeHudKey::Down);
    hud.press(MeHudKey::Cross);
    CHECK(profile.invert_y);
    hud.press(MeHudKey::Down);
    hud.press(MeHudKey::Cross);
    CHECK(!profile.subtitles_enabled);
    hud.press(MeHudKey::Down);
    hud.press(MeHudKey::Cross);
    CHECK(profile.reticle == MeReticle::Off);
    CHECK(hud.state().reticle == MeHudState::Reticle::Off);
    hud.press(MeHudKey::Down);
    CHECK(hud.press(MeHudKey::Right) == MeHudAction::None);
    CHECK_EQ(profile.audio_volume, 100u);
    CHECK(hud.press(MeHudKey::Left) == MeHudAction::OptionChanged);
    CHECK_EQ(profile.audio_volume, 90u);

    hud.press(MeHudKey::Circle);
    CHECK(hud.state().menu == MeHudMenu::Main);
    CHECK(hud.state().items[0] == "Continue");
    hud.enter_game();
    hud.set_checkpoint_available(true);
    CHECK(hud.press(MeHudKey::Start) == MeHudAction::Pause);
    CHECK_EQ(hud.state().items.size(), 5u);
    CHECK(hud.state().items[3] == "Options");
    hud.press(MeHudKey::Down);
    hud.press(MeHudKey::Down);
    hud.press(MeHudKey::Down);
    CHECK(hud.press(MeHudKey::Cross) == MeHudAction::Options);
    CHECK(hud.state().menu == MeHudMenu::Options);
    hud.press(MeHudKey::Down);
    CHECK(hud.press(MeHudKey::Right) == MeHudAction::None);
    CHECK(profile.language == MeHudLanguage::INT);
    CHECK(hud.state().items[1].find("Main menu only") != std::string::npos);
    hud.press(MeHudKey::Circle);
    CHECK(hud.state().menu == MeHudMenu::Pause);

    hud.main_menu(false);
    CHECK_EQ(hud.state().items.size(), 3u);
    CHECK(hud.state().items[1] == "SP00 - Training");
    CHECK(hud.state().items[2] == "Options");
    hud.press(MeHudKey::Down);
    hud.press(MeHudKey::Down);
    CHECK(hud.press(MeHudKey::Cross) == MeHudAction::Options);
    hud.bind_profile(nullptr);
    CHECK(hud.state().menu == MeHudMenu::Main);
    CHECK(hud.press(MeHudKey::Down) == MeHudAction::None);
}

TEST(me_save_hud_tutorial_only_completes_on_level_event) {
    amrtest::TempDir root("me-save-tutorial-XXXXXX");
    ConfigDb db;
    MeProfile profile;
    MeHud hud(db, MeHudLanguage::INT);
    hud.bind_profile(&profile, root.path);
    hud.enter_game();
    hud.tutorial_challenge_started(36);
    CHECK(!profile.sp00_completed && profile.sp00_best_challenge == 0);
    CHECK(hud.press(MeHudKey::Start) == MeHudAction::Pause);
    CHECK_EQ(hud.state().items.size(), 4u);
    hud.press(MeHudKey::Down);
    CHECK(hud.press(MeHudKey::Cross) == MeHudAction::Restart);
    CHECK(hud.press(MeHudKey::Circle) == MeHudAction::Resume);
    profile.sp00_best_challenge = 36; // Legacy high watermark from ButtonTest.
    for (int id : {1, 2, 0, 3, 5, 6, 8, 4, 36, 3, 38}) hud.tutorial_challenge_started(uint8_t(id));
    CHECK_EQ(profile.sp00_best_challenge, 4);
    CHECK(!std::filesystem::exists(me_profile_path(root.path)));
    hud.set_checkpoint_available(true);
    CHECK(hud.press(MeHudKey::Start) == MeHudAction::Pause);
    hud.press(MeHudKey::Down);
    CHECK(hud.press(MeHudKey::Cross) == MeHudAction::LastCheckpoint);
    CHECK(hud.press(MeHudKey::Circle) == MeHudAction::Resume);
    std::string error;
    MeProfile saved;
    CHECK(load_me_profile(root.path, saved, error));
    CHECK(!saved.sp00_completed && saved.sp00_best_challenge == 4);
    for (int id : {35, 12, 15, 17, 34, 18, 19, 37, 23, 21, 24, 33})
        hud.tutorial_challenge_started(uint8_t(id));
    CHECK(!profile.sp00_completed && profile.sp00_best_challenge == 33);
    hud.chapter_complete(MeChapter::SP00);
    CHECK(load_me_profile(root.path, saved, error));
    CHECK(saved.sp00_completed && saved.sp00_best_challenge == 33);
    CHECK(saved.current_chapter == MeChapter::SP01);
}

TEST(me_save_tutorial_practice_keeps_story_continue) {
    amrtest::TempDir root("me-save-practice-XXXXXX");
    MeProfile profile = default_me_profile();
    profile.current_chapter = MeChapter::SP01;
    profile.last_checkpoint_name = "Rooftop_Action";
    std::string error;
    CHECK(save_me_profile(root.path, profile, error));

    ConfigDb db;
    MeHud hud(db, MeHudLanguage::FRA);
    hud.bind_profile(&profile, root.path);
    hud.enter_game();
    hud.tutorial_challenge_started(17);
    CHECK(hud.press(MeHudKey::Start) == MeHudAction::Pause);
    MeProfile saved;
    CHECK(load_me_profile(root.path, saved, error));
    CHECK(saved.current_chapter == MeChapter::SP01);
    CHECK(saved.last_checkpoint_name == "Rooftop_Action");
    CHECK_EQ(saved.sp00_best_challenge, 17);
    hud.chapter_complete(MeChapter::SP00);
    CHECK(load_me_profile(root.path, saved, error));
    CHECK(saved.sp00_completed && saved.current_chapter == MeChapter::SP01);
    CHECK(saved.last_checkpoint_name == "Rooftop_Action");
}

// What the card does while a test runs. Each step calls step().
namespace card {
std::thread::id game;
std::atomic<bool> held{false};
std::atomic<int> steps{0}, on_game{0}, stop_at{-1};
bool step(const char*) {
    const int n = steps++;
    // Never hold the thread that has to let go.
    if (std::this_thread::get_id() == game) ++on_game;
    else while (held) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return stop_at < 0 || n < stop_at;
}
struct Watch {
    explicit Watch(bool hold = false, int stop = -1) {
        MeProfileReceipt old;
        while (take_me_profile_receipt(old)) {}
        game = std::this_thread::get_id();
        steps = on_game = 0;
        stop_at = stop;
        held = hold;
        me_save_inline = std::getenv("ME_SAVE_INLINE") != nullptr;
        me_save_step = step;
    }
    ~Watch() {
        held = false;
        CHECK(finish_me_profile_saves(kMeSaveLimitMs));
        me_save_step = nullptr;
        me_save_inline = false;
    }
};
std::vector<MeProfileReceipt> receipts() {
    std::vector<MeProfileReceipt> out;
    for (MeProfileReceipt r; take_me_profile_receipt(r);) out.push_back(r);
    return out;
}
MeProfile at(const char* checkpoint, uint8_t volume = 50) {
    MeProfile p = default_me_profile();
    p.current_chapter = MeChapter::SP01b;
    p.last_checkpoint_name = checkpoint;
    p.audio_volume = volume;
    return p;
}
}  // namespace card

TEST(me_save_checkpoint_leaves_the_card_to_another_thread) {
    amrtest::TempDir root("me-save-later-XXXXXX");
    const std::string dir = root.path + "/save";
    std::string error;
    CHECK(save_me_profile(dir, card::at("Start"), error));
    card::Watch watch(true);
    auto profile = card::at("Office", 60);
    save_me_profile_later(dir, profile);
    // The frame goes on and changes the live profile.
    profile.audio_volume = 10;
    if (!me_save_inline) while (!card::steps) std::this_thread::yield();
    CHECK(card::receipts().empty());  // nothing is said before the file is there
    CHECK(!finish_me_profile_saves(20));
    // Two more while the first one is with the card: the last one takes the waiting place.
    save_me_profile_later(dir, card::at("After_Office", 70));
    save_me_profile_later(dir, card::at("Plaza", 80));
    CHECK_EQ(card::on_game.load(), 0);
    card::held = false;
    CHECK(finish_me_profile_saves(kMeSaveLimitMs));
    const auto saved = card::receipts();
    CHECK(saved.size() == 2);
    if (!(saved.size() == 2)) return;
    CHECK(saved[0].ok && saved[0].checkpoint == "Office" && saved[0].replaced == 0);
    CHECK(saved[1].ok && saved[1].checkpoint == "Plaza" && saved[1].replaced == 1);
    MeProfile loaded;
    CHECK(load_me_profile(dir, loaded, error));
    CHECK(loaded.last_checkpoint_name == "Plaza" && loaded.audio_volume == 80);
    // The backup is the save before it, as the frame of the checkpoint saw it.
    write_bytes(me_profile_path(dir), {});
    CHECK(load_me_profile(dir, loaded, error));
    CHECK(loaded.last_checkpoint_name == "Office" && loaded.audio_volume == 60);
}

// A flight route and a replay of the pad run with the menus of the game too: their script saves, but never over the player.
TEST(me_save_an_automatic_run_never_reaches_the_save_of_the_player) {
    const std::string player = "player", routes = "routes";
    CHECK(me_save_folder(false, false, player.c_str(), routes.c_str()) == player);
    CHECK(me_save_folder(true, false, player.c_str(), routes.c_str()) == routes);
    CHECK(me_save_folder(true, true, player.c_str(), routes.c_str()) == routes);
    const std::string none = me_save_folder(false, true, player.c_str(), routes.c_str());
    CHECK(none.empty());
    card::Watch watch(false);
    save_me_profile_later(none, card::at("Office", 60));
    save_me_settings_later(none, {1, 2, 3});
    CHECK(finish_me_profile_saves(kMeSaveLimitMs));
    CHECK_EQ(int(card::steps), 0);
    CHECK(card::receipts().empty());
    std::vector<uint8_t> content;
    std::string error;
    CHECK(load_me_settings(none, content, error) == MeSettingsFile::None);
}

// The card holds a save for longer than a reader waits: the reader gets that save, not the file of before.
TEST(me_save_a_reader_gets_what_a_slow_card_does_not_have_yet) {
    if (me_save_inline) return;
    amrtest::TempDir root("me-save-slow-XXXXXX");
    std::string error;
    std::vector<uint8_t> content;
    CHECK(save_me_profile(root.path, card::at("Start"), error));
    save_me_settings_later(root.path, {1, 2, 3});
    CHECK(finish_me_profile_saves(kMeSaveLimitMs));
    card::Watch watch(true);
    save_me_settings_later(root.path, {4, 5});
    save_me_profile_later(root.path, card::at("Office"));
    save_me_profile_later(root.path, card::at("Plaza"));
    MeProfile loaded;
    std::thread profile([&] { CHECK(load_me_profile(root.path, loaded, error) && loaded.last_checkpoint_name == "Plaza"); });
    CHECK(load_me_settings(root.path, content, error) == MeSettingsFile::Good && content == std::vector<uint8_t>({4, 5}));
    profile.join();
    card::held = false;
    CHECK(finish_me_profile_saves(kMeSaveLimitMs));
    CHECK(load_me_profile(root.path, loaded, error) && loaded.last_checkpoint_name == "Plaza");
    CHECK(load_me_settings(root.path, content, error) == MeSettingsFile::Good && content == std::vector<uint8_t>({4, 5}));
}

TEST(me_save_menu_save_comes_after_the_one_of_the_checkpoint) {
    amrtest::TempDir root("me-save-order-XXXXXX");
    std::string error;
    card::Watch watch(true);
    save_me_profile_later(root.path, card::at("Office"));
    std::thread release([] {
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        card::held = false;
    });
    CHECK(save_me_profile(root.path, card::at("Office", 20), error));
    release.join();
    MeProfile loaded;
    CHECK(load_me_profile(root.path, loaded, error));
    CHECK_EQ(loaded.audio_volume, 20u);
}

TEST(me_save_full_card_keeps_a_profile_and_tells_the_player) {
    std::string error;
    int stop = 0;
    for (;; ++stop) {
        amrtest::TempDir root("me-save-full-XXXXXX");
        CHECK(save_me_profile(root.path, card::at("Start"), error));
        CHECK(save_me_profile(root.path, card::at("Office"), error));
        card::Watch watch(false, stop);
        save_me_profile_later(root.path, card::at("Plaza"));
        CHECK(finish_me_profile_saves(kMeSaveLimitMs));
        const auto saved = card::receipts();
        CHECK(saved.size() == 1);
        if (!(saved.size() == 1)) return;
        if (saved[0].ok) break;
        CHECK(!saved[0].error.empty() && saved[0].tries == 2);
        me_save_step = nullptr;
        MeProfile loaded;
        CHECK(load_me_profile(root.path, loaded, error));
        CHECK(loaded.last_checkpoint_name == "Office" || loaded.last_checkpoint_name == "Start");
        // The next one goes through.
        CHECK(save_me_profile(root.path, card::at("Plaza"), error));
        CHECK(load_me_profile(root.path, loaded, error) && loaded.last_checkpoint_name == "Plaza");
    }
    CHECK_EQ(stop, 10);  // two files of three steps, two renames of two

    ConfigDb db;
    MeProfile profile;
    MeHud hud(db, MeHudLanguage::FRA);
    hud.bind_profile(&profile);
    hud.enter_game();
    std::vector<MeHudRect> good, bad;
    hud.notify_saved(1200);
    hud.draw(good);
    hud.notify_save_failed(4000, "write-temp rc=-28");
    hud.draw(bad);
    CHECK(hud.save_error() == "write-temp rc=-28");
    CHECK(good.size() != bad.size());
    check_rects_in_bounds(bad);
}

#ifndef _WIN32
TEST(me_save_profile_loads_after_the_program_ends_at_any_step) {
    std::string error;
    int stop = 0;
    for (;; ++stop) {
        amrtest::TempDir root("me-save-killed-XXXXXX");
        CHECK(save_me_profile(root.path, card::at("Start"), error));
        CHECK(save_me_profile(root.path, card::at("Office"), error));
        card::Watch watch;
        const pid_t child = fork();
        if (!child) {
            card::stop_at = stop;
            me_save_step = [](const char* name) { return card::step(name) ? true : (_exit(9), false); };
            std::string why;
            _exit(save_me_profile(root.path, card::at("Plaza"), why) ? 0 : 1);
        }
        int status = 0;
        CHECK(waitpid(child, &status, 0) == child && WIFEXITED(status));
        MeProfile loaded;
        CHECK(load_me_profile(root.path, loaded, error));
        const auto& name = loaded.last_checkpoint_name;
        if (!WEXITSTATUS(status)) {
            CHECK(name == "Plaza");
            break;
        }
        CHECK_EQ(WEXITSTATUS(status), 9);
        CHECK(name == "Office");
    }
    CHECK_EQ(stop, 10);
}
#endif

#ifndef _WIN32
TEST(card_log_keeps_the_last_lines_of_a_program_that_dies) {
    for (const int way : {0, 1, 2, 3, 4, 5}) {  // from 3 on the thread of the card has nothing else to do
        amrtest::TempDir root("card-last-XXXXXX");
        const auto path = root.path + "/boot.log";
        const pid_t child = fork();
        if (!child) {
            std::fclose(stderr);
            new (&CardWriter::shared()) CardWriter;  // a fork has no thread of its parent
            card_log_gather_ms = 60000;  // the end of the program must not wait for it
            std::FILE* log = open_card_log(path.c_str(), "ab");
            keep_last_lines(log);
            if (way < 3) CardWriter::shared().post([] { std::this_thread::sleep_for(std::chrono::milliseconds(50)); });
            std::fprintf(log, "the last line\n");
            if (way % 3 == 0) std::abort();
            if (way % 3 == 1) [] () noexcept { throw std::runtime_error("nobody catches it"); }();
            std::thread([] { throw std::runtime_error("on another thread"); }).join();
            _exit(0);
        }
        int state = 0;
        CHECK(child > 0 && waitpid(child, &state, 0) == child && WIFSIGNALED(state) && WTERMSIG(state) == SIGABRT);
        const auto text = read_bytes(path);
        CHECK(std::string(text.begin(), text.end()) == "the last line\n");
    }
}
#endif

TEST(me_boot_log_truncates_and_bounds_even_one_large_batch) {
    amrtest::TempDir root("card-boot-XXXXXX");
    const auto path = root.path + "/boot.log";
    const auto previous = path + ".prev";
    write_bytes(path, std::vector<uint8_t>(8192, 'x'));
    for (bool synchronous : {false, true}) {
        auto* log = open_boot_log(path.c_str(), synchronous, 16);
        CHECK(log != nullptr);
        if (!log) return;
        CHECK(read_bytes(path).empty() && !std::filesystem::exists(previous));
        const std::string lines = "0123456789abcdefABCDEFGHIJKLMNOPend\n";
        const auto written = std::fwrite(lines.data(), 1, lines.size(), log);
        const auto closed = std::fclose(log);
        auto bytes = read_bytes(path);
#ifndef _WIN32
        if (synchronous) {
            CHECK(written < lines.size() || closed != 0);
            CHECK(std::string(bytes.begin(), bytes.end()) == lines.substr(0, 16));
            continue;
        }
        const auto prev = read_bytes(previous);
        CHECK(std::string(prev.begin(), prev.end()) == lines.substr(16, 16));
        CHECK(std::string(bytes.begin(), bytes.end()) == lines.substr(32));
#else
        CHECK(std::string(bytes.begin(), bytes.end()) == lines);
#endif
        CHECK_EQ(written, lines.size());
        CHECK_EQ(closed, 0);
    }
}

#ifndef _WIN32
TEST(me_boot_log_repeats_launch_across_ten_segments) {
    amrtest::TempDir root("card-rotate-XXXXXX");
    const auto path = root.path + "/boot.log";
    const std::string start = "MEDGE0001 boot v536/43 log=bounded\nbuild receipt: 123\n"
        "frame probe: ux0:data/MirrorsEdge/frames/123.bin\nFlight window Office frames=1800\n";
    const std::string marker = "boot continuation bytes=" + std::to_string(start.size()) + "\n";
    auto* log = open_boot_log(path.c_str(), false);
    CHECK(log);
    if (!log) return;
    for (char c : start) std::fputc(c, log);
    const std::string block(1 << 19, 'x');
    for (int i = 0; i < 39; ++i) {
        CHECK_EQ(std::fwrite(block.data(), 1, block.size(), log), block.size());
        CHECK(finish_card_log(log, 10000));
        if (i < 4) continue;
        for (const auto& file : {path, path + ".prev"}) {
            std::ifstream in(file, std::ios::binary);
            std::string prefix(start.size() + marker.size(), '\0');
            in.read(prefix.data(), prefix.size());
            CHECK(prefix.substr(0, start.size()) == start);
            if (i >= 8 || file == path) CHECK(prefix == start + marker);
            CHECK(std::filesystem::file_size(file) <= (2u << 20));
        }
    }
    std::fputs("\nFlight window complete\n", log);
    CHECK_EQ(std::fclose(log), 0);
    const auto tail = read_bytes(path);
    CHECK(std::string(tail.begin(), tail.end()).find("Flight window complete\n") != std::string::npos);
}

TEST(me_boot_log_continues_when_previous_is_locked) {
    amrtest::TempDir root("card-locked-XXXXXX");
    const auto path = root.path + "/boot.log", previous = path + ".prev";
    auto* log = open_boot_log(path.c_str(), false, 16);
    CHECK(log);
    if (!log) return;
    // POSIX advisory locks do not prevent rename. A nonempty directory
    // refuses both unlink and replacement, even when running as root.
    std::filesystem::create_directory(previous);
    write_bytes(previous + "/locked", {'x'});
    std::fputs("abcdefghijklmnopafter\n", log);
    CHECK(finish_card_log(log, 5000));
    std::fputs("later\n", log);
    CHECK(std::fclose(log) != 0);
    const auto bytes = read_bytes(path);
    CHECK(std::string(bytes.begin(), bytes.end()) == "abcdefghijklmnopafter\nlater\n");
    CHECK(std::filesystem::exists(previous + "/locked"));
}

TEST(me_boot_log_keeps_previous_after_transient_write_error) {
    amrtest::TempDir root("card-short-XXXXXX");
    const auto path = root.path + "/boot.log";
    auto* log = open_boot_log(path.c_str(), false, 16);
    CHECK(log);
    if (!log) return;
    std::fputs("abcdefghijklmnopgood", log);
    CHECK(finish_card_log(log, 5000));
    // Let the card accept only four bytes, then lift the restriction
    // before the next batch. fflush on the card thread reports EFBIG.
    struct rlimit saved{};
    CHECK_EQ(getrlimit(RLIMIT_FSIZE, &saved), 0);
    auto limit = saved;
    limit.rlim_cur = 4;
    const auto handler = std::signal(SIGXFSZ, SIG_IGN);
    CHECK_EQ(setrlimit(RLIMIT_FSIZE, &limit), 0);
    std::fputs("bad\n", log);
    const bool drained = finish_card_log(log, 5000);
    const int restored = setrlimit(RLIMIT_FSIZE, &saved);
    std::signal(SIGXFSZ, handler);
    CHECK(drained && !restored);
    std::fputs("abcdefghijklmnopqrstuv\n", log);
    CHECK(finish_card_log(log, 5000));
    std::fputs("last\n", log);
    CHECK(std::fclose(log) != 0);
    const auto bytes = read_bytes(path), previous = read_bytes(path + ".prev");
    // What becomes of the refused bytes is the choice of the C library. glibc drops them. macOS keeps them
    // for the next flush. In both, every later line is whole and in order.
#ifdef __APPLE__
    const std::string refused = "bad\n";
#else
    const std::string refused;
#endif
    CHECK(std::string(bytes.begin(), bytes.end()) == "good" + refused + "abcdefghijklmnopqrstuv\nlast\n");
    CHECK(std::string(previous.begin(), previous.end()) == "abcdefghijklmnop");
}
#endif

TEST(card_log_gathers_lines_and_never_keeps_them) {
    amrtest::TempDir root("card-gather-XXXXXX");
    const auto path = root.path + "/boot.log";
    const auto now = [] { return std::chrono::steady_clock::now(); };
    const auto on_card = [&] { return read_bytes(path).size(); };
    const auto until = [&](size_t size) {
        const auto start = now();
        while (on_card() < size && now() - start < std::chrono::seconds(20)) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return on_card() >= size;
    };
    struct Restore { unsigned ms = card_log_gather_ms; ~Restore() { card_log_gather_ms = ms; } } restore;
    std::FILE* log = open_card_log(path.c_str(), "ab");
    CHECK(log != nullptr);
    if (!log) return;
    card_log_gather_ms = 60000;
    std::fprintf(log, "one\n");
    std::fprintf(log, "two\n");
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK_EQ(on_card(), size_t(0));
    // Who waits for the card gets the lines at once.
    const auto start = now();
    CHECK(finish_card_log(log, 5000));
    CHECK(now() - start < std::chrono::seconds(5));
    CHECK_EQ(on_card(), size_t(8));
    // So does another job, and it finds them on the card.
    std::fprintf(log, "three\n");
#ifdef _WIN32
    CHECK(std::fflush(log) == 0);
#endif
    size_t before_save = 0;
    CardWriter::shared().post([&] { before_save = on_card(); });
    CHECK(CardWriter::shared().wait(5000));
    CHECK_EQ(before_save, size_t(14));
    // A full block does not wait.
    const std::string wide(16 << 10, 'w');
    std::fprintf(log, "%s\n", wide.c_str());
#ifdef _WIN32
    // Windows uses a synchronous FILE instead of the cookie-backed card queue.
    CHECK(std::fflush(log) == 0);
#endif
    CHECK(until(14 + wide.size()));
    CHECK(finish_card_log(log, 5000));
    // The last line before a silence comes by itself.
    const size_t size = on_card();
    card_log_gather_ms = 30;
    std::fprintf(log, "four\n");
#ifdef _WIN32
    CHECK(std::fflush(log) == 0);
#endif
    CHECK(until(size + 5));
    card_log_gather_ms = 60000;
    std::fprintf(log, "five\n");
    CHECK_EQ(std::fclose(log), 0);
    CHECK_EQ(on_card(), size + 10);
}

TEST(card_log_table_sends_each_row_at_once) {
    amrtest::TempDir root("card-table-XXXXXX");
    const auto path = root.path + "/flight.tsv";
    struct Restore { unsigned ms = card_log_gather_ms; ~Restore() { card_log_gather_ms = ms; } } restore;
    card_log_gather_ms = 60000;
    std::FILE* table = open_card_log(path.c_str(), "wb", false);
    CHECK(table != nullptr);
    if (!table) return;
    for (size_t rows = 1; rows <= 3; ++rows) {
        std::fprintf(table, "row\n");
        std::fflush(table);
        const auto start = std::chrono::steady_clock::now();
        while (read_bytes(path).size() < 4 * rows && std::chrono::steady_clock::now() - start < std::chrono::seconds(20))
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        CHECK_EQ(read_bytes(path).size(), 4 * rows);
    }
    CHECK_EQ(std::fclose(table), 0);
#ifdef __linux__
    std::FILE* full = open_card_log("/dev/full", "w", false);
    std::fprintf(full, "a card without room\n");
    CHECK(std::fclose(full) != 0);
#endif
}

TEST(card_log_prints_without_the_card_and_loses_no_line) {
    amrtest::TempDir root("card-log-XXXXXX");
    const auto path = root.path + "/boot.log";
    write_bytes(path, {'o', 'l', 'd', '\n'});
    std::FILE* log = open_card_log(path.c_str(), "ab");
    CHECK(log != nullptr);
    if (!(log != nullptr)) return;
    std::atomic<bool> held{true}, reached{false};
    CardWriter::shared().post([&] {
        reached = true;
        while (held) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    });
    while (!reached) std::this_thread::yield();
    std::string expect = "old\n";
    for (int i = 0; i < 3000; ++i) {
        std::fprintf(log, "line %d\n", i);
        expect += "line " + std::to_string(i) + "\n";
    }
    const std::string wide(5000, 'w');
    std::fprintf(log, "%s\nno end", wide.c_str());
    expect += wide + "\nno end";
    std::fflush(log);
#ifdef _WIN32
    CHECK(read_bytes(path).size() == expect.size());
#else
    CHECK(read_bytes(path).size() == 4);  // the card still has nothing
#endif
    CHECK(!finish_card_log(log, 20));
    held = false;
    CHECK(finish_card_log(log, 5000));
    auto text = read_bytes(path);
    CHECK(std::string(text.begin(), text.end()) == expect);
    std::fprintf(log, " here\n");
    CHECK_EQ(std::fclose(log), 0);  // closing waits for the last line
    text = read_bytes(path);
    CHECK(std::string(text.begin(), text.end()) == expect + " here\n");
}

TEST(me_save_hud_immediate_persistence_and_toast) {
    amrtest::TempDir root("me-save-hud-write-XXXXXX");
    ConfigDb db;
    MeProfile profile = default_me_profile();
    MeHud hud(db, MeHudLanguage::FRA);
    hud.bind_profile(&profile, root.path + "/save");
    hud.main_menu(true);
    open_options_from_main(hud);
    for (int i = 0; i < 6; ++i) hud.press(MeHudKey::Down);
    hud.press(MeHudKey::Left);

    CHECK_EQ(profile.audio_volume, 90u);
    CHECK(hud.save_error().empty());
    CHECK(hud.state().save_toast_ms == 900u);
    MeProfile loaded;
    std::string error;
    CHECK(load_me_profile(root.path + "/save", loaded, error));
    CHECK_EQ(loaded.audio_volume, 90u);
    hud.tick(400);
    CHECK_EQ(hud.state().save_toast_ms, 500u);
    hud.tick(500);
    CHECK_EQ(hud.state().save_toast_ms, 0u);

    hud.notify_saved(120);
    CHECK_EQ(hud.state().save_toast_ms, 120u);
    hud.tick(121);
    CHECK_EQ(hud.state().save_toast_ms, 0u);
}

TEST(me_save_hud_level_loading_panel_turns_without_game_time) {
    ConfigDb db;
    MeProfile profile = default_me_profile();
    MeHud hud(db, MeHudLanguage::FRA);
    hud.bind_profile(&profile);
    hud.enter_game();
    std::vector<MeHudRect> without, with;
    hud.draw(without);
    hud.set_loading(true);
    hud.tick_loading(100);
    CHECK_NEAR(hud.state().save_spin_deg, 18.0, 0.0001);
    hud.draw(with);
    check_rects_in_bounds(with);
    CHECK(with.size() > without.size());

    vita::MeHudGxm stream;
    CHECK(stream.init());
    CHECK(stream.sync(hud));
    const auto drawn = stream.batch_count();
    hud.set_loading(false);
    CHECK(stream.sync(hud));
    CHECK(stream.batch_count() <= drawn);
    hud.draw(with);
    CHECK_EQ(with.size(), without.size());
    stream.shutdown();
}

TEST(me_save_hud_main_options_pause_draw_and_gxm_capacity) {
    ConfigDb db;
    MeProfile profile = default_me_profile();
    profile.sp00_completed = true;
    profile.sp00_best_challenge = 2;
    profile.last_checkpoint_name = "CP-07-atrium";
    MeHud hud(db, MeHudLanguage::FRA);
    hud.bind_profile(&profile);
    hud.main_menu(true);
    hud.notify_saved(500);

    std::vector<MeHudRect> spans;
    hud.draw(spans);
    check_rects_in_bounds(spans);
    bool paper = false, runner_red = false;
    for (const auto& r : spans) {
        paper = paper || r.rgba == 0xf7f7f2f4;
        runner_red = runner_red || r.rgba == 0xd91e2aff;
    }
    CHECK(paper && runner_red);
    CHECK(hud.state().items[1].find("[OK]") != std::string::npos);

    vita::MeHudGxm stream;
    CHECK(stream.init());
    CHECK(stream.sync(hud));
    CHECK(stream.batch_count() > 0);

    open_options_from_main(hud);
    hud.draw(spans);
    check_rects_in_bounds(spans);
    CHECK(stream.sync(hud));

    hud.press(MeHudKey::Circle);
    hud.enter_game();
    hud.press(MeHudKey::Start);
    hud.notify_saved(100);
    hud.draw(spans);
    check_rects_in_bounds(spans);
    CHECK(stream.sync(hud));
    hud.tick(100);
    CHECK_EQ(hud.state().save_toast_ms, 0u);
    stream.shutdown();
}

TEST(me_vita_ux_boot_policy) {
    for (int mask = 0; mask < 32; ++mask) {
        const bool direct = mask & 1, opt_in = mask & 2, old = mask & 4, locked = mask & 8, pack = mask & 16;
        CHECK(me_use_retail_title(direct, opt_in, old, locked, pack) ==
              (pack && !locked && !old && (!direct || opt_in)));
    }
    CHECK(should_enable_real_menus(false, true));
    CHECK(!should_enable_real_menus(true, true));
    CHECK(!should_enable_real_menus(false, false));
    CHECK(!should_enable_real_menus(true, false));
    CHECK(recover_chapter_failure(false, true, false));
    CHECK(!recover_chapter_failure(true, true, false));
    CHECK(!recover_chapter_failure(false, false, false));
    CHECK(!recover_chapter_failure(false, true, true));
}

TEST(me_vita_ux_reads_v004_profile_and_settings) {
    // Frozen output of 34b4f1e2's encoders. MEP1 and MEST v1 have their own CRCs,
    // independent of the revision of the collision cache. Never regenerate here.
    const std::vector<uint8_t> profile_bytes = {
        0x4d, 0x45, 0x50, 0x31, 0x01, 0x00, 0x00, 0x00, 0x90, 0x00, 0x00, 0x00, 0x45, 0xfc, 0x3a, 0x74,
        0x01, 0x01, 0x0a, 0x1e, 0x64, 0x00, 0x01, 0x00, 0xd2, 0x04, 0x00, 0x00, 0x0a, 0x00, 0x00, 0x00,
        0x45, 0x64, 0x67, 0x65, 0x5f, 0x53, 0x74, 0x61, 0x72, 0x74, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x20, 0x41, 0x00, 0x00, 0xa0, 0x41, 0x00, 0x00, 0xf0, 0x41, 0x00, 0x00, 0xb4, 0x42,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    };
    const std::vector<uint8_t> settings_bytes = {
        0x4d, 0x45, 0x53, 0x54, 0x01, 0x00, 0x00, 0x00, 0x22, 0x00, 0x00, 0x00, 0xb0, 0x23, 0xb8, 0xdd,
        0x02, 0x00, 0x00, 0x00, 0x4e, 0x4c, 0x45, 0x4d, 0x04, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00,
        0x44, 0x45, 0x55, 0x50, 0x55, 0x45, 0x4d, 0x04, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x6f,
        0x66, 0x66,
    };
    amrtest::TempDir root("me-v004-XXXXXX");
    const auto settings = root.path + "/" + kMeSettingsFilename;
    write_bytes(me_profile_path(root.path), profile_bytes);
    write_bytes(settings, settings_bytes);
    MeProfile profile;
    std::string error;
    CHECK(load_me_profile(root.path, profile, error));
    CHECK(profile.sp00_completed && profile.current_chapter == MeChapter::SP01);
    CHECK(profile.last_checkpoint_name == "Edge_Start" && profile.total_play_seconds == 1234);
    CHECK(profile.saved_pawn_pos.valid && profile.saved_pawn_pos.yaw == 90.f);
    CHECK(profile.perf_mode == MePerfMode::Quality30);
    profile.chosen_language = load_me_language(root.path);
    CHECK(profile.chosen_language == "DEU");
    CHECK(me_language_for_code(profile.chosen_language, profile.language));
    profile.check_updates = load_me_updates(root.path);
    CHECK(!profile.check_updates);
    profile.perf_mode = MePerfMode::Performance60;
    CHECK(save_me_vita_options(root.path, profile, error));
    CHECK(read_bytes(settings) == settings_bytes);
    CHECK(load_me_profile(root.path, profile, error));
    CHECK(profile.perf_mode == MePerfMode::Performance60 && profile.last_checkpoint_name == "Edge_Start");
    CHECK(profile.saved_pawn_pos.valid && profile.total_play_seconds == 1234);
    CHECK(load_me_language(root.path) == "DEU" && !load_me_updates(root.path));
}

TEST(me_vita_ux_first_launch) {
    ConfigDb db;
    MeProfile profile = default_me_profile();
    for (auto lang : {MeHudLanguage::INT, MeHudLanguage::FRA}) {
        profile.language = lang;
        MeHud hud(db, lang);
        hud.bind_profile(&profile);
        hud.main_menu(false, std::vector<MeChapter>{}, false);
        CHECK(hud.state().items.front() == (lang == MeHudLanguage::INT ? "New Game" : "Nouvelle partie"));
        CHECK(hud.press(MeHudKey::Cross) == MeHudAction::StartSP00);
        hud.main_menu(false, std::vector<MeChapter>{}, true);
        CHECK(hud.state().items.front() == (lang == MeHudLanguage::INT ? "Continue" : "Continuer"));
        CHECK(hud.press(MeHudKey::Cross) == MeHudAction::Continue);
    }
}

TEST(me_vita_ux_localized_overlay) {
    for (int i = 0; i < kMeLanguages; ++i) {
        auto profile = default_me_profile();
        profile.language = MeHudLanguage(i);
        MeVitaSettings panel;
        panel.bind(&profile, "", {profile.language});
        CHECK(panel.badge.find(U"[SELECT] ") == 0);
        for (int id = int(MeText::NewGame); id < int(MeText::Count); ++id) {
            const auto line = me_letters(me_text(MeText(id), profile.language));
            CHECK(!line.empty());
            for (auto c : line) CHECK(me_has_glyph(c));
        }
        ui::UiBatches out;
        out.vertices.reserve(vita::MeUiGxm::kQuads * 4);
        out.batches.reserve(128);
        const auto* bank = out.vertices.data();
        vita::stage_settings(out, panel);
        CHECK(out.vertices.size() / 4 < vita::MeUiGxm::kQuads - 780);
        panel.open = panel.failed = true;
        for (int row = 0; row < 4; ++row) {
            panel.row = row;
            vita::stage_settings(out, panel);
            CHECK(out.vertices.data() == bank);
            CHECK(out.batches.size() == 1 && out.batches.front().quads > 4);
            CHECK(out.vertices.size() == out.batches.front().quads * 4);
            CHECK(out.vertices.size() <= vita::MeUiGxm::kQuads * 4);
            for (const auto& v : out.vertices)
                CHECK(v.x >= 0 && v.x <= 960 && v.y >= 0 && v.y <= 544);
        }
    }
}

TEST(me_vita_ux_modal) {
    using P = MeMenuPad;
    for (const char* scene : {"TdMainMenu", "TdSPPause", "TdTutorialPause"}) {
        amrtest::TempDir root("me-panel-XXXXXX");
        auto profile = default_me_profile();
        profile.language = MeHudLanguage::INT;
        const auto mode = profile.perf_mode;
        const auto updates = profile.check_updates;
        MeVitaSettings panel;
        panel.bind(&profile, root.path, {MeHudLanguage::INT, MeHudLanguage::FRA});
        CHECK(!panel.input("", false, {P::Select}));
        CHECK(!panel.input(scene, true, {P::Select}));
        CHECK(!panel.input("TdPauseOptions", false, {}));
        CHECK(!panel.visible);
        CHECK(panel.input(scene, false, {P::Select | P::Cross}));
        CHECK(panel.open && panel.visible);
        CHECK(panel.input(scene, false, {P::Select}));
        CHECK(panel.open && profile.perf_mode == mode);
        auto tap = [&](uint32_t button) {
            CHECK(panel.input(scene, false, {}));
            CHECK(panel.input(scene, false, {button}));
        };
        tap(P::Right);
        CHECK(profile.perf_mode != mode);
        MeProfile read;
        std::string why;
        CHECK(load_me_profile(root.path, read, why) && read.perf_mode == profile.perf_mode);
        tap(P::Down);
        tap(P::Left);
        if (std::string(scene) == "TdMainMenu") {
            CHECK(profile.language == MeHudLanguage::FRA && load_me_language(root.path) == "FRA");
        } else {
            CHECK(profile.language == MeHudLanguage::INT && load_me_language(root.path).empty());
            CHECK(panel.values[1] == me_letters("Main menu only"));
        }
        tap(P::Down);
        tap(P::Cross);
        CHECK(profile.check_updates != updates && load_me_updates(root.path) == profile.check_updates);
        tap(P::Select);
        CHECK(!panel.open && !panel.failed);
        CHECK(panel.input(scene, false, {P::Cross}));
        panel.input(scene, false, {});
        CHECK(!panel.input(scene, false, {P::Down}));
        panel.input(scene, false, {});
        CHECK(panel.input(scene, false, {P::Select}));
        tap(P::Up);
        tap(P::Cross);
        CHECK(!panel.open);
        panel.bind(&profile, me_profile_path(root.path) + "/bad", {profile.language});
        CHECK(panel.input(scene, false, {P::Select}));
        tap(P::Right);
        CHECK(panel.failed && profile.perf_mode == read.perf_mode);
        tap(P::Circle);
        CHECK(!panel.open);
    }
}

TEST(me_vita_ux_all_text_is_utf8) {
    // No question is currently in the catalog. Allow future questions by exact sentence only.
    for (int l = 0; l < kMeLanguages; ++l) {
        for (int i = 0; i < int(MeText::Count); ++i) {
            const std::string line(me_text(MeText(i), MeHudLanguage(l)));
            CHECK(line.find('?') == std::string::npos);
            for (size_t j = 0; j < line.size();) {
                const auto lead = uint8_t(line[j++]);
                if (lead < 128) continue;
                CHECK(lead >= 0xc2 && lead <= 0xf4);
                const unsigned n = lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
                CHECK(j + n <= line.size());
                unsigned cp = lead & (63u >> n);
                for (unsigned k = 0; k < n; ++k) {
                    const auto byte = uint8_t(line.at(j++));
                    CHECK((byte & 192) == 128);
                    cp = cp * 64 + (byte & 63);
                }
                CHECK(cp >= (n == 1 ? 128u : n == 2 ? 2048u : 65536u));
                CHECK(cp <= 0x10ffff && !(cp >= 0xd800 && cp <= 0xdfff) && cp != 0xfffd);
            }
        }
    }
}

TEST(me_vita_ux_scene_and_film) {
    MeProfile profile;
    MeVitaSettings panel;
    panel.bind(&profile, "", {});
    CHECK(panel.input("TdMainMenu", false, {MeMenuPad::Select}));
    CHECK(panel.input("TdMainMenu", false, {MeMenuPad::Cross}));
    CHECK(!panel.input("Other", false, {}));
    CHECK(!panel.open && !panel.visible);
    CHECK(!panel.input("TdMainMenu", true, {}));
    CHECK(!panel.visible);
}

TEST(me_vita_ux_damaged_settings_cannot_commit_profile) {
    amrtest::TempDir root("me-pair-XXXXXX");
    MeProfile p;
    std::string why;
    CHECK(save_me_profile(root.path, p, why));
    const auto before = read_bytes(me_profile_path(root.path));
    const auto settings = root.path + "/" + kMeSettingsFilename;
    write_bytes(settings, {1, 2, 3});
    p.chosen_language = "INT";
    p.language = MeHudLanguage::INT;
    CHECK(!save_me_vita_options(root.path, p, why));
    CHECK(read_bytes(me_profile_path(root.path)) == before);
    CHECK(read_bytes(settings) == std::vector<uint8_t>({1, 2, 3}));
}

TEST(me_vita_ux_capture_releases_held_key) {
    MeProfile profile;
    MeVitaSettings panel;
    panel.bind(&profile, "", {});
    uint32_t down = MeMenuPad::Cross, taken = 0, released = 0;
    auto capture = [&](uint32_t pad) {
        return panel.capture("TdMainMenu", false, {pad}, down, taken, [&](uint32_t bits) { released = bits; });
    };
    CHECK(capture(MeMenuPad::Select));
    CHECK(!down && taken == MeMenuPad::Select && released == MeMenuPad::Cross);
    released = 0;
    CHECK(capture(MeMenuPad::Down));
    CHECK(!down && taken == MeMenuPad::Down && !released);
    CHECK(!panel.input("TdSPPause", false, {}));
    CHECK(!panel.open);
}

namespace {
std::string refused_read;
int read_errno, primary_count;
int refuse_read(const char* path) { return path == refused_read ? read_errno : 0; }
bool fail_second_publish(const char* stage) {
    return std::string_view(stage) != "rename-primary" || ++primary_count != 2;
}

struct SaveSet {
    amrtest::TempDir root{"me-protect-XXXXXX"};
    std::string why;
    MeProfile p;
    const std::string profile = me_profile_path(root.path), settings = root.path + "/" + kMeSettingsFilename;
    const std::string files[4] = {profile, profile + ".bak", settings, settings + ".bak"};
    std::vector<uint8_t> before[4];

    SaveSet() {
        // Retail LevelsOpen record (1001). Both generations must retain it
        // alongside the language and update records managed by the port.
        const std::vector<uint8_t> levels = {
            1, 0, 0, 0, 0xe9, 3, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0xff, 7, 0, 0
        };
        save_me_settings_later(root.path, levels);
        CHECK(finish_me_profile_saves(kMeSaveLimitMs));
        p.current_chapter = MeChapter::SP05;
        p.last_checkpoint_name = "Mall_mid";
        p.chosen_language = "FRA";
        CHECK(save_me_vita_options(root.path, p, why));
        p.chosen_language = "INT";
        p.language = MeHudLanguage::INT;
        CHECK(save_me_vita_options(root.path, p, why));
        for (int i = 0; i < 4; ++i) {
            before[i] = read_bytes(files[i]);
            CHECK(!before[i].empty());
            if (i >= 2)
                CHECK(std::search(before[i].begin(), before[i].end(), levels.begin() + 4, levels.end()) != before[i].end());
        }
    }
    void unchanged() {
        for (int i = 0; i < 4; ++i) CHECK(read_bytes(files[i]) == before[i]);
    }
};
}

TEST(me_vita_ux_installation_never_changes_retail_unlocks) {
    // Fresh install, played v0.0.4 without record 1001, and retail with
    // just the first two bits earned. Use the same filters as both stores.
    for (int kind = 0; kind < 3; ++kind) {
        amrtest::TempDir root("me-chapters-XXXXXX");
        const auto& dir = root.path;
        const auto path = dir + "/" + kMeSettingsFilename;
        std::string error;
        MeProfile p;
        if (kind) CHECK(save_me_profile(dir, card::at("Office"), error));
        std::vector<uint8_t> records;
        if (kind == 2) records = {1,0,0,0, 0xe9,3,0,0, 1,0,0,0, 0,0,0,0, 3,0,0,0};
        if (kind) {
            set_settings_language(records, "INT");
            save_me_settings_later(dir, records);
            CHECK(finish_me_profile_saves(kMeSaveLimitMs));
        }
        const auto before = read_bytes(path);
        CHECK(boot_me_saves(dir, p, error) == (kind ? MeFileState::Good : MeFileState::Absent));
        MeVitaSettings panel;
        panel.bind(&p, dir, {p.language});
        panel.installed = 0x7ff;
        for (int row = 0; row < 11; ++row) {
            CHECK(me_extra_chapter(kMeChapterPolicy, "TdMaps", panel.installed, row));
            for (const auto* field : {"UnlockedArtwork", "UnlockedVideos", "UnlockedMusic"}) {
                CHECK(!me_extra_chapter(kMeChapterPolicy, field, panel.installed, row));
                CHECK(me_bonus_unlocked(kind == 2 ? 3u : 0u, row) == (kind == 2 && row < 2));
            }
            CHECK(!me_extra_chapter(MeChapterPolicy::Retail, "TdMaps", panel.installed, row));
            CHECK(!me_extra_chapter(kMeChapterPolicy, "TdMaps", panel.installed ^ (1u << row), row));
        }
        CHECK(!me_extra_chapter(kMeChapterPolicy, "TdMaps", panel.installed, -1));
        CHECK(!me_extra_chapter(kMeChapterPolicy, "TdMaps", panel.installed, 32));
        CHECK(save_me_vita_options(dir, p, error));
        CHECK(read_bytes(path) == before);
        if (!kind) CHECK(!std::filesystem::exists(path));
    }
}

namespace {
int read_count;
bool once;
int inject_read(const char* path) {
    if (path != refused_read) return 0;
    ++read_count;
    return once && read_count > 1 ? 0 : read_errno;
}
bool deny_quarantine(const char* stage) { return std::string_view(stage) != "quarantine"; }
}

TEST(me_vita_ux_generation_matrix) {
    for (int i = 0; i < 4; ++i) for (int fault = 0; fault < 7; ++fault) {
        SaveSet set;
        const auto& dir = set.root.path;
        const auto& file = set.files[i];
        auto damaged = set.before[i];
        if (fault == 0 || fault == 6) damaged[12] ^= 0x80;
        if (fault == 1) damaged.resize(10);
        if (fault == 2) damaged.clear();
        write_bytes(file, damaged);
        write_bytes(file + ".damaged", {42});
        refused_read = file;
        read_count = 0;
        read_errno = EIO;
        once = fault == 3;
        if (fault >= 3 && fault <= 5) me_read_fault = inject_read;
        if (fault == 5) me_save_step = deny_quarantine;
        MeProfile p;
        const auto state = boot_me_saves(dir, p, set.why);
        me_read_fault = nullptr;
        me_save_step = nullptr;
        CHECK(state == MeFileState::Good && p.last_checkpoint_name == "Mall_mid");
        if (fault >= 3 && fault <= 5) CHECK(read_count == 2);
        const auto status = me_save_status(dir);
        CHECK(status.profile_locked == (i < 2 && fault == 5));
        CHECK(status.settings_locked == (i >= 2 && fault == 5));
        CHECK(me_use_retail_title(false, false, false, me_save_read_blocked(dir), true) == (fault != 5));
        if (fault == 3 || fault == 5) set.unchanged();
        else {
            CHECK(status.recovered && !std::filesystem::exists(file));
            CHECK(std::filesystem::exists(file + ".damaged") && read_bytes(file + ".damaged") == damaged);
            CHECK(!std::filesystem::exists(file + ".damaged.damaged"));
        }
        if (fault == 5) {
            // The read fault has cleared. Admission must still protect the original.
            p.audio_volume = 30;
            save_me_profile_later(dir, p);
            save_me_settings_later(dir, {1, 2, 3});
            CHECK(finish_me_profile_saves(kMeSaveLimitMs));
            card::receipts();
            CHECK(read_bytes(file) == set.before[i]);
            CHECK(read_bytes(set.files[i < 2 ? 2 : 0]) != set.before[i < 2 ? 2 : 0]);
        } else if (fault != 6) {
            p.chosen_language = "DEU";
            CHECK(save_me_vita_options(dir, p, set.why));
            for (const auto& path : set.files) CHECK(!read_bytes(path).empty());
        }
        // Fault 6 restarts immediately after quarantine, before any write.
        CHECK(boot_me_saves(dir, p, set.why) == MeFileState::Good);
        CHECK(!me_save_read_blocked(dir));
        ConfigDb db;
        MeHud hud(db, p.language);
        hud.bind_profile(&p, dir);
        hud.saved_title(true, {});
        CHECK(hud.press(MeHudKey::Cross) == MeHudAction::Continue);
    }
}

TEST(me_vita_ux_transient_read_refuses_only_one_operation) {
    for (int fault : {EIO, EACCES, EMFILE}) for (int i = 0; i < 4; ++i) {
        SaveSet set;
        const auto& dir = set.root.path;
        MeProfile p;
        CHECK(boot_me_saves(dir, p, set.why) == MeFileState::Good);
        refused_read = set.files[i];
        read_errno = fault;
        me_read_fault = refuse_read;
        MeProfile spare;
        std::vector<uint8_t> data;
        const auto state = i < 2 ? load_me_profile_state(dir, spare, set.why)
                                 : load_me_settings(dir, data, set.why);
        me_read_fault = nullptr;
        CHECK(state == MeFileState::ReadError && !me_save_read_blocked(dir));
        set.unchanged();
        CHECK(save_me_profile(dir, p, set.why));
        CHECK(save_me_updates(dir, false));
        CHECK(finish_me_profile_saves(kMeSaveLimitMs));
        CHECK(!load_me_updates(dir));
    }
}

TEST(me_vita_ux_timeout_is_not_a_session_lock) {
    SaveSet set;
    const auto& dir = set.root.path;
    CHECK(boot_me_saves(dir, set.p, set.why) == MeFileState::Good);
    CardWriter::shared().post([] { std::this_thread::sleep_for(std::chrono::milliseconds(kMeSaveLimitMs + 500)); });
    std::vector<uint8_t> data;
    std::thread profile([&] {
        MeProfile spare;
        std::string error;
        CHECK(load_me_profile_state(dir, spare, error) == MeFileState::ReadError);
        CHECK(error == "profile read timed out");
    });
    CHECK(load_me_settings(dir, data, set.why) == MeFileState::ReadError);
    CHECK(set.why == "settings read timed out");
    profile.join();
    CHECK(!me_save_read_blocked(dir));
    for (const auto* name : {"Next", "Further"}) {
        save_me_profile_later(dir, card::at(name));
        CHECK(finish_me_profile_saves(kMeSaveLimitMs));
        CHECK(load_me_profile(dir, set.p, set.why) && set.p.last_checkpoint_name == name);
    }
    card::receipts();
    CHECK(load_me_profile_state("", set.p, set.why) == MeFileState::Absent);
}

TEST(me_vita_ux_pair_rollback) {
    SaveSet set;
    set.p.chosen_language = "DEU";
    set.p.perf_mode = MePerfMode::Performance60;
    primary_count = 0;
    me_save_step = fail_second_publish;
    const bool saved = save_me_vita_options(set.root.path, set.p, set.why);
    me_save_step = nullptr;
    CHECK(primary_count == 2 && !saved);
    set.unchanged();
    CHECK(!std::filesystem::exists(set.profile + ".undo"));
}

TEST(me_vita_ux_explicit_file_states) {
    amrtest::TempDir root("me-states-XXXXXX");
    const auto path = me_profile_path(root.path);
    const auto settings = root.path + "/" + kMeSettingsFilename;
    MeProfile p;
    std::string why;
    std::vector<uint8_t> data;
    CHECK(load_me_profile_state(root.path, p, why) == MeFileState::Absent);
    CHECK(load_me_settings(root.path, data, why) == MeFileState::Absent);
    p.chosen_language = "FRA";
    CHECK(save_me_vita_options(root.path, p, why));
    CHECK(load_me_profile_state(root.path, p, why) == MeFileState::Good);
    CHECK(load_me_settings(root.path, data, why) == MeFileState::Good);
    for (const auto& file : {path, settings}) {
        auto bytes = read_bytes(file);
        CHECK(bytes.size() >= 16);
        if (bytes.size() < 16) return;
        bytes[12] ^= 0x80;
        write_bytes(file, bytes);
    }
    CHECK(load_me_profile_state(root.path, p, why) == MeFileState::Corrupt);
    CHECK(load_me_settings(root.path, data, why) == MeFileState::Corrupt);
    CHECK(!save_me_vita_options(root.path, p, why));
}

TEST(me_vita_ux_interrupted_rollback_replays_journal) {
    SaveSet set;
    set.p.chosen_language = "DEU";
    primary_count = 0;
    me_save_step = [](const char* stage) {
        return fail_second_publish(stage) && std::string_view(stage) != "restore-options";
    };
    const bool saved = save_me_vita_options(set.root.path, set.p, set.why);
    me_save_step = nullptr;
    CHECK(!saved && me_save_read_blocked(set.root.path));
    CHECK(std::filesystem::exists(set.profile + ".undo"));
    MeProfile restored;
    CHECK(load_me_profile(set.root.path, restored, set.why));
    CHECK(restored.current_chapter == MeChapter::SP05 && restored.last_checkpoint_name == "Mall_mid");
    CHECK(!std::filesystem::exists(set.profile + ".undo"));
    set.unchanged();
}

TEST(me_vita_ux_title_adopts_checkpoint_and_preserves_session) {
    SaveSet set;
    ConfigDb db;
    MeProfile player;
    player.language = MeHudLanguage::FRA;
    player.chosen_language = "FRA";
    player.check_updates = false;
    MeHud hud(db, player.language);
    hud.bind_profile(&player, set.root.path);
    hud.saved_title(true, {MeChapter::SP05});
    CHECK(player.current_chapter == MeChapter::SP05 && player.last_checkpoint_name == "Mall_mid");
    CHECK(player.language == MeHudLanguage::FRA && player.chosen_language == "FRA" && !player.check_updates);
    CHECK(hud.press(MeHudKey::Cross) == MeHudAction::Continue);
    refused_read = set.profile;
    read_errno = EIO;
    me_read_fault = refuse_read;
    hud.saved_title(true, {MeChapter::SP05});
    me_read_fault = nullptr;
    CHECK(player.current_chapter == MeChapter::SP05 && player.last_checkpoint_name == "Mall_mid");
    CHECK(hud.state().items.front() == me_text(MeText::Retry, player.language));
    CHECK(hud.press(MeHudKey::Cross) == MeHudAction::None);
    set.unchanged();
}

TEST(me_vita_ux_locked_title_choices) {
    for (int fault = 0; fault < 4; ++fault) for (int choice = 0; choice < 3; ++choice) {
        SaveSet set;
        const auto& dir = set.root.path;
        const bool absent = fault & 1;
        if (absent) std::filesystem::remove(set.files[1]);
        if (fault < 2) {
            write_bytes(set.profile, {1});
            if (!absent) write_bytes(set.files[1], {2});
        } else {
            me_read_fault = [](const char* path) {
                return std::string_view(path).find("profile.sav") != std::string_view::npos &&
                       std::string_view(path).find(".undo") == std::string_view::npos &&
                       std::filesystem::exists(path) ? EIO : 0;
            };
        }
        MeProfile p;
        CHECK(!me_writable(boot_me_saves(dir, p, set.why)));
        CHECK(me_save_status(dir).profile_locked && me_save_status(dir).can_settings());
        ConfigDb db;
        MeHud hud(db, p.language);
        hud.bind_profile(&p, dir);
        hud.saved_title(true, {});
        CHECK(hud.state().items.size() >= 3);
        CHECK(hud.state().items.at(0) == me_text(MeText::Retry, p.language));
        CHECK(hud.state().items.at(1) == me_text(MeText::PlayOffline, p.language));
        CHECK(!std::filesystem::exists(set.profile + ".damaged"));
        if (!choice) {
            me_read_fault = nullptr;
            write_bytes(set.profile, set.before[0]);
            if (!absent) write_bytes(set.files[1], set.before[1]);
        }
        for (int n = 0; n < choice; ++n) hud.press(MeHudKey::Down);
        hud.press(MeHudKey::Cross);
        me_read_fault = nullptr;
        if (!choice) {
            CHECK(!me_save_read_blocked(dir));
            CHECK(hud.press(MeHudKey::Cross) == MeHudAction::Continue);
        } else if (choice == 1) {
            CHECK(me_save_status(dir).offline);
            CHECK(!save_me_profile(dir, p, set.why));
            save_me_settings_later(dir, {0});
            CHECK(finish_me_profile_saves(kMeSaveLimitMs));
            CHECK(read_bytes(set.settings) == set.before[2]);
            CHECK(std::filesystem::exists(set.profile));
            CHECK(hud.press(MeHudKey::Cross) == MeHudAction::StartSP00);
        } else {
            CHECK(!me_save_read_blocked(dir));
            CHECK(std::filesystem::exists(set.profile + ".damaged"));
            CHECK(std::filesystem::exists(set.files[1] + ".damaged") == !absent);
            CHECK(!std::filesystem::exists(set.profile));
            CHECK(hud.press(MeHudKey::Cross) == MeHudAction::StartSP00);
            CHECK(save_me_profile(dir, p, set.why));
        }
    }
}

TEST(me_vita_ux_refuse_overwrite_and_failed_language) {
    SaveSet set;
    const auto& dir = set.root.path;
    ConfigDb db;
    MeHud hud(db, set.p.language);
    hud.bind_profile(&set.p, dir);
    hud.main_menu(true);
    open_options_from_main(hud);
    hud.press(MeHudKey::Down);
    me_save_step = [](const char* stage) { return std::string_view(stage) != "publish-undo"; };
    CHECK(hud.press(MeHudKey::Cross) == MeHudAction::None);
    me_save_step = nullptr;
    CHECK(set.p.language == MeHudLanguage::INT && set.p.chosen_language == "INT");
    CHECK(hud.state().language == MeHudLanguage::INT && hud.state().save_failed && hud.state().save_toast_ms);
    set.unchanged();
    write_bytes(set.profile, {9});
    CHECK(!save_me_profile(dir, set.p, set.why));
    CHECK(read_bytes(set.profile) == std::vector<uint8_t>{9});
}

namespace {
void leave_undo(SaveSet& set) {
    set.p.chosen_language = "DEU";
    set.p.audio_volume = 30;
    primary_count = 0;
    me_save_step = [](const char* stage) {
        return fail_second_publish(stage) && std::string_view(stage) != "restore-options";
    };
    CHECK(!save_me_vita_options(set.root.path, set.p, set.why));
    me_save_step = nullptr;
    CHECK(std::filesystem::exists(set.profile + ".undo"));
}
}

TEST(me_vita_ux_stale_or_damaged_undo) {
    for (int test = 0; test < 6; ++test) {
        SaveSet set;
        leave_undo(set);
        const auto undo = set.profile + ".undo";
        if (test < 4) {
            SaveSet other;
            other.p.audio_volume = 70;
            other.p.chosen_language = "POR";
            CHECK(save_me_vita_options(other.root.path, other.p, other.why));
            write_bytes(set.files[test], read_bytes(other.files[test < 2 ? 0 : 2]));
        } else {
            auto bytes = read_bytes(undo);
            if (test == 4) bytes.resize(100);
            else bytes[0] ^= 1;
            write_bytes(undo, bytes);
        }
        const auto journal = read_bytes(undo);
        for (int i = 0; i < 4; ++i) set.before[i] = read_bytes(set.files[i]);
        MeProfile p;
        boot_me_saves(set.root.path, p, set.why);
        CHECK(!me_save_read_blocked(set.root.path));
        CHECK(!std::filesystem::exists(undo) && read_bytes(undo + ".damaged") == journal);
        set.unchanged();
    }
}

TEST(me_vita_ux_undo_empty_and_missing) {
    for (int i = 0; i < 4; ++i) {
        SaveSet set;
        leave_undo(set);
        write_bytes(set.files[i], {});
        CHECK(boot_me_saves(set.root.path, set.p, set.why) == MeFileState::Good);
        set.unchanged();
    }
    SaveSet set;
    std::filesystem::remove(set.files[3]);
    // The edit creates the missing settings backup. Observe ordering before
    // interrupting the profile publication and undoing the settings edit.
    refused_read = set.settings;
    primary_count = 0;
    set.p.chosen_language = "DEU";
    me_save_step = [](const char* stage) {
        if (std::string_view(stage) == "rename-primary" && ++primary_count == 2) {
            CHECK(std::filesystem::exists(refused_read));
            return false;
        }
        return true;
    };
    CHECK(!save_me_vita_options(set.root.path, set.p, set.why));
    me_save_step = nullptr;
    CHECK(primary_count == 2 && !std::filesystem::exists(set.files[3]));
    CHECK(read_bytes(set.profile) == set.before[0] && read_bytes(set.settings) == set.before[2]);
}

TEST(me_vita_ux_failed_replay_is_retryable) {
    SaveSet set;
    leave_undo(set);
    me_save_step = [](const char* stage) { return std::string_view(stage) != "restore-options"; };
    CHECK(boot_me_saves(set.root.path, set.p, set.why) == MeFileState::ReadError);
    CHECK(me_save_status(set.root.path).pending);
    CHECK(!save_me_profile(set.root.path, set.p, set.why));
    me_save_step = nullptr;
    CHECK(boot_me_saves(set.root.path, set.p, set.why) == MeFileState::Good);
    CHECK(!me_save_read_blocked(set.root.path));
    set.unchanged();
}

TEST(me_vita_ux_both_settings_damaged_keep_checkpoints_writable) {
    SaveSet set;
    const auto& dir = set.root.path;
    for (int i : {2, 3}) write_bytes(set.files[i], {uint8_t(i)});
    MeProfile p;
    CHECK(boot_me_saves(dir, p, set.why) == MeFileState::Good);
    CHECK(me_save_status(dir).settings_locked && me_save_status(dir).can_profile());
    ConfigDb db;
    MeHud hud(db, p.language);
    hud.bind_profile(&p, dir);
    hud.saved_title(true, {});
    for (int i = 0; i < 3; ++i) hud.press(MeHudKey::Down);
    CHECK(hud.press(MeHudKey::Cross) == MeHudAction::Continue);
    CHECK(!save_me_updates(dir, false));
    save_me_profile_later(dir, card::at("Further"));
    CHECK(finish_me_profile_saves(kMeSaveLimitMs));
    CHECK(load_me_profile(dir, p, set.why) && p.last_checkpoint_name == "Further");
    for (int i : {2, 3}) CHECK(read_bytes(set.files[i]) == std::vector<uint8_t>{uint8_t(i)});
    card::receipts();
    hud.saved_title(true, {});
    hud.press(MeHudKey::Down);
    hud.press(MeHudKey::Down);
    hud.press(MeHudKey::Cross);
    CHECK(!me_save_read_blocked(dir));
    CHECK(p.last_checkpoint_name == "Further");
    for (int i : {2, 3}) CHECK(read_bytes(set.files[i] + ".damaged") == std::vector<uint8_t>{uint8_t(i)});
}

TEST(me_vita_ux_broken_journal_four_good_generations) {
    SaveSet set;
    leave_undo(set);
    const auto undo = set.profile + ".undo";
    auto bytes = read_bytes(undo);
    bytes.resize(100);
    write_bytes(undo, bytes);
    for (int i = 0; i < 4; ++i) write_bytes(set.files[i], set.before[i]);
    CHECK(boot_me_saves(set.root.path, set.p, set.why) == MeFileState::Good);
    CHECK(!me_save_read_blocked(set.root.path));
    CHECK(read_bytes(undo + ".damaged") == bytes && !std::filesystem::exists(undo));
    set.unchanged();
    CHECK(save_me_profile(set.root.path, set.p, set.why));
}

TEST(me_vita_ux_two_refusals_then_checkpoints) {
    for (int first = 1; first <= 25; ++first) {
        SaveSet set;
        const auto& dir = set.root.path;
        CHECK(boot_me_saves(dir, set.p, set.why) == MeFileState::Good);
        auto edit = set.p;
        edit.chosen_language = "ITA";
        static int until_failure;
        until_failure = first;
        me_save_step = [](const char*) {
            --until_failure;
            return until_failure > 0 || until_failure < -1;
        };
        CHECK(!save_me_vita_options(dir, edit, set.why));
        me_save_step = nullptr;
        int saved = 0;
        for (int i = 0; i < 3; ++i) {
            set.p.last_checkpoint_name = "Later_" + std::to_string(i);
            saved += save_me_profile(dir, set.p, set.why);
        }
        std::printf("    step %d, %d/3 checkpoints saved\n", first, saved);
        CHECK_EQ(saved, 3);
        CHECK(!me_save_status(dir).pending && !std::filesystem::exists(set.profile + ".undo"));
        CHECK(read_bytes(set.settings) == set.before[2]);
        CHECK(load_me_profile(dir, set.p, set.why) && set.p.last_checkpoint_name == "Later_2");
    }
}

TEST(me_vita_ux_next_write_replays_without_a_load) {
    for (int action = 0; action < 3; ++action) {
        SaveSet set;
        const auto& dir = set.root.path;
        auto next = set.p;
        leave_undo(set);
        CHECK(me_save_status(dir).pending);
        if (action == 0) {
            next.chosen_language = "ITA";
            CHECK(save_me_vita_options(dir, next, set.why));
        } else if (action == 1) {
            next.last_checkpoint_name = "Later";
            save_me_profile_later(dir, next);
        } else {
            std::vector<uint8_t> content;
            set_settings_language(content, "ITA");
            save_me_settings_later(dir, content);
        }
        CHECK(finish_me_profile_saves(kMeSaveLimitMs));
        CHECK(!me_save_status(dir).pending && !std::filesystem::exists(set.profile + ".undo"));
        CHECK(boot_me_saves(dir, set.p, set.why) == MeFileState::Good);
        CHECK(set.p.last_checkpoint_name == next.last_checkpoint_name);
        CHECK(set.p.chosen_language == (action == 1 ? "INT" : "ITA"));
    }
}

TEST(me_vita_ux_unreadable_journal_three_starts) {
    SaveSet set;
    const auto& dir = set.root.path;
    const auto journal = set.profile + ".undo";
    const std::vector<uint8_t> bytes(200, 7);
    write_bytes(journal, bytes);
    write_bytes(journal + ".damaged", {1});
    refused_read = journal;
    read_errno = EIO;
    once = false;
    me_read_fault = inject_read;
    for (int start = 1; start <= 3; ++start) {
        read_count = 0;
        const auto state = boot_me_saves(dir, set.p, set.why);
        CHECK(state == MeFileState::Good && !me_save_read_blocked(dir));
        if (start == 1) {
            CHECK_EQ(read_count, 2);
            set.unchanged();
        }
        CHECK(!std::filesystem::exists(journal) && read_bytes(journal + ".damaged") == bytes);
        const bool saved = save_me_profile(dir, set.p, set.why);
        std::printf("    start %d, saved=%d\n", start, int(saved));
        CHECK(saved);
    }
    me_read_fault = nullptr;
}

TEST(me_vita_ux_empty_profile_directory_never_reads) {
    MeProfile p;
    std::string error;
    read_count = 0;
    me_read_fault = [](const char*) { ++read_count; return EIO; };
    CHECK(load_me_profile_state("", p, error) == MeFileState::Absent);
    me_read_fault = nullptr;
    CHECK_EQ(read_count, 0);
}

TEST(me_vita_ux_journal_read_retry_and_refused_quarantine) {
    for (bool transient : {true, false}) {
        SaveSet set;
        const auto& dir = set.root.path;
        leave_undo(set);
        const auto journal = set.profile + ".undo";
        const auto bytes = read_bytes(journal);
        refused_read = journal;
        read_count = 0;
        read_errno = EIO;
        once = transient;
        me_read_fault = inject_read;
        me_save_step = deny_quarantine;
        const auto state = boot_me_saves(dir, set.p, set.why);
        CHECK_EQ(read_count, 2);
        if (!transient) {
            CHECK(state == MeFileState::ReadError && me_save_status(dir).pending);
            CHECK(!save_me_profile(dir, set.p, set.why));
            CHECK(read_bytes(journal) == bytes);
        } else {
            CHECK(state == MeFileState::Good && !me_save_status(dir).pending);
        }
        me_read_fault = nullptr;
        me_save_step = nullptr;
        CHECK(boot_me_saves(dir, set.p, set.why) == MeFileState::Good);
        CHECK(!std::filesystem::exists(journal) && !std::filesystem::exists(journal + ".damaged"));
        set.unchanged();
    }
}

TEST(me_vita_ux_pending_offline_never_replays) {
    SaveSet set;
    const auto& dir = set.root.path;
    leave_undo(set);
    play_me_offline(dir);
    CHECK(!save_me_profile(dir, set.p, set.why));
    CHECK(!save_me_vita_options(dir, set.p, set.why));
    save_me_settings_later(dir, {1});
    CHECK(finish_me_profile_saves(kMeSaveLimitMs));
    CHECK(me_save_status(dir).pending && std::filesystem::exists(set.profile + ".undo"));
}
