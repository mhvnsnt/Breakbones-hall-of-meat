#include "vita/me_loading_film.h"

#include <psp2/display.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>

#include "core/native_thread.h"
#include "core/screen_film.h"
#include "core/thread_layout.h"

namespace amr::vita {

bool MeLoadingFilm::start(const std::string& file, uint32_t* pixels, int width, int height, ScreenInk ink) {
    stop();
    file_ = file;
    ink_ = std::move(ink);
    why_.clear();
    pixels_ = pixels;
    width_ = width;
    height_ = height;
    shown_ = 0;
    thread_ = create_thread(ThreadRole::LoadingFilm, entry, 32 * 1024);
    if (thread_ < 0) return false;
    auto* self = this;
    if (sceKernelStartThread(thread_, sizeof self, &self) >= 0) return true;
    sceKernelDeleteThread(thread_);
    thread_ = -1;
    return false;
}

void MeLoadingFilm::stop() {
    if (thread_ < 0) return;
    stop_.store(true);
    sceKernelWaitThreadEnd(thread_, nullptr, nullptr);
    sceKernelDeleteThread(thread_);
    thread_ = -1;
    stop_.store(false);
}

int MeLoadingFilm::entry(unsigned, void* arg) {
    NativeThreadScope cleanup;
    (*static_cast<MeLoadingFilm**>(arg))->work();
    return 0;
}

void MeLoadingFilm::work() {
    ScreenFilm film;
    if (!film.open(file_, why_)) return;
    const auto& header = film.header();
    if (header.width != width_ || header.height != height_ || !(header.flags & kScreenFilmRows)) {
        why_ = file_ + ": not of this screen";
        return;
    }
    ScreenFilmClock clock;
    uint64_t last = sceKernelGetProcessTimeWide();
    int due = 1;
    while (!stop_.load(std::memory_order_relaxed)) {
        for (; due > 0 && !stop_.load(std::memory_order_relaxed); --due) {
            if (film.last() && !(header.flags & kScreenFilmLoops)) return;
            if (!film.next(why_)) return;
            film.draw(pixels_, size_t(width_), ink_ ? &ink_ : nullptr);
            ++shown_;
        }
        sceDisplayWaitVblankStart();
        const uint64_t now = sceKernelGetProcessTimeWide();
        due = clock.step(float(now - last) * 1e-6f, header.rate, true);
        last = now;
    }
}

}  // namespace amr::vita
