// Shows the films of the televisions and computers of a level. docs/engine/rule-films-on-surfaces.md
// The renderer owns it and calls it from one thread. One thread of its own reads the card and unpacks.
#pragma once

#include <psp2/gxm.h>
#include <psp2/types.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "core/me_material_params.h"
#include "core/screen_film.h"

namespace amr::vita {

class MeScreenFilms {
public:
    using LogFn = std::function<void(const char*)>;
    MeScreenFilms() = default;
    MeScreenFilms(const MeScreenFilms&) = delete;
    MeScreenFilms& operator=(const MeScreenFilms&) = delete;
    ~MeScreenFilms() { shutdown(); }

    // The surfaces of the new scene come next: begin(), then use() for each, then end(). A film that is still used goes
    // on where it was, the others leave.
    void begin();
    // The number of the film `file` in this scene.
    int use(const std::string& file);
    void end(const LogFn& log);
    int count() const { return int(shown_.size()); }
    std::string folder;  // of the film files, before the first begin()

    // Between two frames of the game: what the scripts did to each film. `runs`: the level is not paused.
    void state(const MeMaterialParams& params, bool runs);
    void seen(int film) { shown_[size_t(film)]->seen = true; }

    // The GPU has read all that it was given. Calls `show(film, picture, width, height)` for each new picture (swizzled
    // BC1), and orders the next ones.
    using Show = std::function<void(int film, void* picture, unsigned width, unsigned height)>;
    void turn(uint64_t now_us, const Show& show);
    // For a view that was made again: the picture that shows now, null when the film has none yet.
    const void* picture(int film, unsigned* width, unsigned* height) const;

    void shutdown();  // the GPU reads nothing any more

private:
    enum Work : int { Idle, Asked, Done, Failed };
    struct Film {
        std::string file;
        ScreenFilm reader;       // of the thread while `work` is Asked
        std::string why;
        std::atomic<int> work{Idle};
        int pictures = 0;        // to read, 0: open the file
        bool rewind = false;
        uint8_t* target = nullptr;
        // Of the renderer.
        std::string key;         // of its state in MeMaterialParams
        float set = kFilmStopped;
        ScreenFilmClock clock;
        float waited = 0;        // seconds in sight since the last order
        SceUID block = -1;
        void* base = nullptr;
        bool mapped = false, open = false, seen = false, used = false, dead = false, first = true;
        int front = -1;          // the picture that the GPU reads
    };
    bool room(Film& film);
    void drop(Film& film);
    void ask(Film& film, int pictures, bool rewind);
    static int entry(unsigned, void* arg);
    void work();

    std::vector<std::unique_ptr<Film>> films_;
    std::vector<Film*> shown_;  // by number
    LogFn log_;
    uint64_t revision_ = 0, last_us_ = 0;
    bool runs_ = false, fresh_ = true;
    SceUID thread_ = -1, wake_ = -1;
    std::atomic<bool> stop_{false};
    std::atomic<Film*> queue_[16] = {};  // a film has at most one order
};

}  // namespace amr::vita
