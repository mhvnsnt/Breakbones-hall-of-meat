#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>

#include "core/config.h"
#include "core/me_films.h"
#include "core/me_menus.h"
#include "test.h"

using namespace amr;

namespace {

struct Folder {
    std::filesystem::path path = std::filesystem::temp_directory_path() /
        ("amr-films-test-" + std::to_string(getpid()));  // two runs of the suite never share it
    Folder() {
        std::filesystem::remove_all(path);
        std::filesystem::create_directories(path);
        std::ofstream(path / "films.tsv") << "name\tseconds\tsound\tlanguage\tfile\n"
                                             "scene_01\t76.009\tMovieVoice\tFRA\ta.mp4\nscene_01\t76.009\tMovieVoice\tINT\tb.mp4\n"
                                             "loadingfaith02\t2.9\t\t-\tc.mp4\nloadingsimple\t2\t\t-\td.mp4\n";
        std::ofstream(path / "scene_01.txt") << "1000\r\n7574,13880, Scene01[0]\r\n15281,17350, Scene01[1]\r\n";
    }
    ~Folder() { std::filesystem::remove_all(path); }
};

ConfigDb settings() {
    ConfigDb db;
    ConfigFile file;
    file.name = "TdEngine.ini", file.stem = "TdEngine";
    file.sections = {
        {"TdGame.TdGameEngine", {{"DefaultLoadGameMovie", "LoadingSimple"}, {"DefaultLoadSPMapMoviePrefix", "LoadingFaith"},
                                 {"NumberOfSPMovies", "3"}, {"DefaultLoadTTMapMoviePrefix", "LoadingRace"}, {"NumberOfTTMovies", "5"}}},
        {"FullScreenMovie", {{"SkippableMovies", "Attract_Movie"}, {"SkippableMovies", "scene_01"}}},
        {"LoadMovies", {{"tutorial_P", "scene_01"}}}};
    db.files.push_back(file);
    ConfigFile text;
    text.name = "Subtitles.fra", text.stem = "Subtitles";
    text.sections = {{"Subtitles", {{"Scene01[0]", "Un"}, {"Scene01[1]", "Deux"}}}};
    db.files.push_back(text);
    return db;
}

struct Screen final : MeFilmScreen {
    bool works = true, last = false;
    double now = 0.;
    int opened = 0, closed = 0;
    std::string file;
    bool open(const MeFilm& film, bool) override { return file = film.file, ++opened, works; }
    double seconds() override { return now; }
    bool over() override { return last; }
    void close() override { ++closed; }
};

void run(MeFilms& films, double seconds) {
    for (int i = 0; i < int(seconds * 30. + .5); ++i) films.step(1.f / 30.f);
}

}  // namespace

TEST(me_films_story_film_has_its_length_and_its_lines) {
    Folder folder;
    const auto db = settings();
    MeFilms films(folder.path.string(), "FRA");
    films.settings(db);
    CHECK(films.story_film("tutorial_p") == "scene_01");
    CHECK(films.play(films.story_film("Tutorial_P"), false) && films.playing());
    CHECK(films.film() && films.film()->file == (folder.path / "a.mp4").string() && films.film()->sound == "MovieVoice");
    CHECK(films.subtitle().empty());
    run(films, 7.6);
    CHECK(films.subtitle() == "Un");
    run(films, 7.);
    CHECK(films.subtitle().empty());
    run(films, 1.);
    CHECK(films.subtitle() == "Deux");
    run(films, 60.);
    CHECK(films.playing());
    run(films, .5);
    CHECK(!films.playing() && films.subtitle().empty());
}

TEST(me_films_without_the_sound_of_a_language_speak_english_then_any_other) {
    Folder folder;
    const auto file = [&](const char* language) {
        MeFilms films(folder.path.string(), language);
        return films.play("scene_01", false) ? std::filesystem::path(films.film()->file).filename().string() : std::string();
    };
    CHECK(file("FRA") == "a.mp4" && file("INT") == "b.mp4");
    CHECK(file("HUN") == "b.mp4");
    std::ofstream(folder.path / "films.tsv") << "name\tseconds\tsound\tlanguage\tfile\nscene_01\t76.009\tMovieVoice\tFRA\ta.mp4\n";
    CHECK(file("HUN") == "a.mp4" && file("INT") == "a.mp4");
}

TEST(me_films_loading_film_turns_until_it_is_stopped) {
    Folder folder;
    const auto db = settings();
    MeFilms films(folder.path.string(), "FRA");
    films.settings(db);
    const auto dice = [](int most) { return most - 1; };
    CHECK(films.loading_film("escape_p", dice) == "LoadingFaith02");
    CHECK(films.loading_film("TT_escape_p", dice) == "LoadingRace04");
    CHECK(films.loading_film("", dice) == "LoadingSimple");
    CHECK(films.story_film("edge_p") == "LoadingSimple");  // not in the list
    CHECK(films.play("LoadingFaith02", true));
    run(films, 100.);
    CHECK(films.playing() && films.seconds() < 2.9);
    CHECK(!films.play("scene_01", false) && films.film()->name == "loadingfaith02");  // the first one keeps the screen
    CHECK(!films.released(MeMenuPad::Cross));  // not in the list of the films to skip
    films.stop();
    CHECK(!films.playing());
}

TEST(me_films_skip_follows_the_program) {
    Folder folder;
    const auto db = settings();
    MeFilms films(folder.path.string(), "FRA");
    films.settings(db);
    CHECK(!films.released(MeMenuPad::Cross));
    films.allow_skip(false);
    CHECK(films.play("scene_01", false));
    CHECK(!films.released(MeMenuPad::Cross));
    films.allow_skip(true);
    CHECK(!films.released(MeMenuPad::Square) && films.playing());
    for (const auto button : {MeMenuPad::Start, MeMenuPad::Select, MeMenuPad::Cross, MeMenuPad::Circle}) {
        films.play("scene_01", false);
        CHECK(films.released(button) && !films.playing());
    }
    CHECK(films.play("loadingsimple", false, true) && films.released(MeMenuPad::Cross));  // the caller allows it
}

TEST(me_films_that_do_not_start_leave_one_line) {
    Folder folder;
    const auto db = settings();
    Screen screen;
    MeFilms films(folder.path.string(), "INT", &screen);
    films.settings(db);
    int lines = 0;
    films.log = [&](const std::string&) { ++lines; };
    CHECK(!films.play("scene_99", false) && lines == 1 && !screen.opened);
    screen.works = false;
    CHECK(!films.play("scene_01", false) && !films.playing() && lines == 2 && screen.closed == 1);
    screen.works = true;
    CHECK(films.play("scene_01", false) && screen.file == (folder.path / "b.mp4").string());
    screen.now = 15.3;
    films.step(5.f);
    CHECK(films.seconds() == 15.3 && films.playing());  // the time of the pictures, not of the frames
    screen.last = true;
    films.step(0.f);
    CHECK(!films.playing() && screen.closed == 2);
}

// The player's own films and settings.
TEST(me_films_of_the_player_have_every_chapter) {
    const char* folder = std::getenv("ME_FILMS");
    const char* game = std::getenv("ME_GAME");
    if (!folder || !game) return amrtest::skip("the films of the player are not given");
    ConfigDb db;
    std::string error;
    CHECK(load_pc_config(game, "FRA", &db, &error));
    MeFilms films(folder, "FRA");
    films.settings(db);
    const std::pair<const char*, double> chapters[] = {{"tutorial_p", 76.009}, {"escape_p", 97.631}, {"stormdrain_p", 83.216}, {"cranes_p", 92.659},
        {"subway_p", 100.033}, {"mall_p", 142.042}, {"factory_p", 131.398}, {"boat_p", 22.523}, {"convoy_p", 116.550}, {"scraper_p", 134.434}};
    for (const auto& [map, seconds] : chapters) {
        CHECK(films.play(films.story_film(map), false));
        CHECK(films.film() && !films.film()->sound.empty() && std::abs(films.film()->seconds - seconds) < .05);
        CHECK(films.released(MeMenuPad::Start));
    }
    films.play("scene_01", false);
    run(films, 8.);
    CHECK(!films.subtitle().empty() && films.subtitle().find("Scene01") == std::string::npos);
    films.stop();
    CHECK(films.play(films.loading_film("escape_p", [](int most) { return most; }), true));
    CHECK(films.film()->name == "loadingfaith03" && films.film()->sound.empty());
}
