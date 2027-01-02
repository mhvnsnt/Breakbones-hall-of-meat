// The films over the whole screen: which one plays, how long, who may stop it, and its subtitles.
// docs/engine/rule-films-over-the-screen.md
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "core/config.h"
#include "core/kismet.h"

namespace amr {

// A film of the folder that tools/me_cook_films.py makes. `films.tsv` holds them.
struct MeFilm {
    std::string name;  // lower case, "scene_01"
    double seconds = 0.;
    std::string sound;  // MovieVoice, MovieEffects, empty without sound. The settings of the game have no such group: full volume, 00ac6080
    std::string file;  // the film itself, in the language of the player
};
struct MeFilmLine {
    uint32_t from = 0, to = 0;  // milliseconds, both shown
    std::string key;            // of the section Subtitles
};
struct MeFilmLines {
    std::vector<MeFilmLine> all;
    bool one_for_all = false;  // a line from 0 to 0: one line, taken by chance, stays for the whole film
    int32_t taken = -1;
    // The line of a moment in milliseconds, or null. 00f920d0
    const MeFilmLine* at(uint32_t now) const;
};
MeFilmLines me_film_lines(const std::string& text);

// Who shows the pictures. Without one, a film is only its length.
class MeFilmScreen {
public:
    virtual ~MeFilmScreen() = default;
    virtual bool open(const MeFilm& film, bool loop) = 0;
    virtual double seconds() = 0;  // since the first picture of this turn
    virtual bool over() = 0;       // a film that does not loop has shown its last picture
    virtual void close() = 0;      // gives back all it took, also after a failed open
};

class MeFilms final : public BinkMovieBackend {
public:
    // `folder` holds films.tsv, the films and their subtitles; `language` is "INT", "FRA"...
    MeFilms(const std::string& folder, const std::string& language, MeFilmScreen* screen = nullptr);
    ~MeFilms() override { stop(); }
    // Keeps a copy of the few settings and texts of the game that the films need. Without them a film plays to its end.
    void settings(const ConfigDb& config);

    // The film before a chapter, 011c6040 with the option PlayCutSceneMovie.
    std::string story_film(const std::string& map) const;
    // The film while a map loads; `dice` gives 1 to its argument.
    std::string loading_film(const std::string& map, const std::function<int(int)>& dice) const;

    bool start(const std::string& name) override { return play(name, false); }
    bool start_skippable(const std::string& name) override { return play(name, false, true); }
    // 00ac9f20. False: nothing plays, and the caller goes on. A film that plays keeps the screen.
    bool play(const std::string& name, bool loop, bool may_skip = false);
    bool playing() override { return playing_; }
    void stop() override;
    void step(float dt);
    // A button was let go: MeMenuPad::Button. True if the film ends by it. 00ac9d80, 00ac9cc0
    bool released(uint32_t button);
    // Off while the program is not ready for what follows. 011c4d00, 011c51b0
    void allow_skip(bool on) { skip_allowed_ = on; }

    double seconds() const { return seconds_; }
    const MeFilm* film() const { return playing_; }
    bool installed(const std::string& name) const;
    // The line to show now, or null. 00ac9710
    const MeFilmLine* line() const;
    std::string subtitle() const;  // its text
    const ConfigDb& texts() const { return config_; }

    std::function<void(const std::string&)> log;

private:
    ConfigDb config_;
    std::string folder_;
    MeFilmScreen* screen_;
    std::map<std::string, MeFilm> films_;
    MeFilmLines lines_;
    const MeFilm* playing_ = nullptr;
    double seconds_ = 0.;
    bool loop_ = false, may_skip_ = false, skip_allowed_ = true;
};

}  // namespace amr
