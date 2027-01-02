// Shows a film of tools/me_cook_films.py with the player of the console's system (sceAvPlayer): its chip decodes the pictures,
// our renderer draws them, a thread gives the sound to a port of its own. All it takes, it takes in `open` and gives back in
// `close`; `bytes` tells how much that was. docs/engine/rule-films-over-the-screen.md
#pragma once

#include <psp2/gxm.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>

#include "core/me_films.h"

namespace amr::vita {

class Renderer;

class MeFilmGxm final : public MeFilmScreen {
public:
    explicit MeFilmGxm(void (*log)(const char*)) : log_(log) {}
    ~MeFilmGxm() override { close(); }

    // The renderer that is alive now, or null before it goes: a film of that renderer ends with it.
    void attach(Renderer* renderer);

    bool open(const MeFilm& film, bool loop) override;
    double seconds() override;
    bool over() override;
    void close() override;

    // Takes the next picture. After Renderer::wait_previous_frame, so that no picture in use is given back.
    void flush();
    // Inside the pass of the display, over everything that is there. The number of draws.
    int draw_frame(const Renderer& renderer) const;

    struct Memory {
        size_t main = 0, video = 0, main_most = 0, video_most = 0;
        int free_error = 0;
    };
    Memory bytes() const {
        std::lock_guard lock(guard_);
        return memory_;
    }

private:
    struct Block {
        int id = -1;
        size_t size = 0;
        bool video = false;
    };
    void* take(uint32_t alignment, uint32_t size, bool video);
    void give(void* data);
    void release_video(const Block& block);
    void count(size_t size, bool video, bool more);
    bool fail(const char* what, int code);
    static int sound(unsigned size, void* self);

    void (*log_)(const char*);
    Renderer* renderer_ = nullptr;
    int player_ = 0, port_ = -1, thread_ = -1;
    bool module_ = false, opened_ = false, picture_there_ = false;
    std::atomic<bool> leave_{false};
    double length_ = 0.;  // of one turn, 0 without a loop
    SceGxmTexture picture_{};
    void* vertices_ = nullptr;
    mutable std::mutex guard_;  // the player asks for memory on its own threads
    std::unordered_map<void*, Block> blocks_;
    Memory memory_;
};

}  // namespace amr::vita
