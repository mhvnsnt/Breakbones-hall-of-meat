#include "vita/me_screen_films.h"

#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "core/native_thread.h"
#include "core/thread_layout.h"

namespace amr::vita {

void MeScreenFilms::begin() {
    for (auto& film : films_) film->used = false;
    shown_.clear();
}

int MeScreenFilms::use(const std::string& file) {
    for (size_t i = 0; i < shown_.size(); ++i)
        if (shown_[i]->file == file) return int(i);
    auto it = std::find_if(films_.begin(), films_.end(), [&](const auto& f) { return f->file == file; });
    if (it == films_.end()) {
        films_.push_back(std::make_unique<Film>());
        films_.back()->file = file;
        it = films_.end() - 1;
    }
    (*it)->used = true;
    shown_.push_back(it->get());
    return int(shown_.size()) - 1;
}

void MeScreenFilms::end(const LogFn& log) {
    log_ = log;
    fresh_ = true;
    if (shown_.empty() || thread_ >= 0) return;
    if (wake_ < 0) wake_ = sceKernelCreateSema("me_screens", 0, 0, 1024, nullptr);
    thread_ = wake_ < 0 ? -1 : create_thread(ThreadRole::ScreenFilm, entry, 32 * 1024);
    if (thread_ < 0) return;
    auto* self = this;
    if (sceKernelStartThread(thread_, sizeof self, &self) >= 0) return;
    sceKernelDeleteThread(thread_);
    thread_ = -1;
}

void MeScreenFilms::state(const MeMaterialParams& params, bool runs) {
    runs_ = runs;
    if (!fresh_ && revision_ == params.revision()) return;
    revision_ = params.revision();
    fresh_ = false;
    for (auto* film : shown_) {
        if (!film->open) { fresh_ = true; continue; }  // its name is not read yet
        film->set = params.get(film->key,
                               film->reader.header().flags & kScreenFilmStarts ? kFilmPlays : kFilmStopped);
    }
}

bool MeScreenFilms::room(Film& film) {
    const size_t bytes = film.reader.header().bytes();
    film.block = sceKernelAllocMemBlock("me_screen_film", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
                                        unsigned((bytes * 2 + 4095) & ~size_t(4095)), nullptr);
    if (film.block < 0 || sceKernelGetMemBlockBase(film.block, &film.base) < 0) return false;
    film.mapped = sceGxmMapMemory(film.base, (bytes * 2 + 4095) & ~size_t(4095), SCE_GXM_MEMORY_ATTRIB_READ) >= 0;
    return film.mapped;
}

void MeScreenFilms::drop(Film& film) {
    if (film.mapped) sceGxmUnmapMemory(film.base);
    if (film.block >= 0) sceKernelFreeMemBlock(film.block);
    film.block = -1;
    film.base = nullptr;
    film.mapped = false;
}

void MeScreenFilms::ask(Film& film, int pictures, bool rewind) {
    film.pictures = pictures;
    film.rewind = rewind;
    if (pictures > 0) film.target = static_cast<uint8_t*>(film.base) + (film.front == 0 ? film.reader.header().bytes() : 0);
    for (auto& place : queue_) {
        if (place.load(std::memory_order_relaxed)) continue;
        film.work.store(Asked, std::memory_order_relaxed);
        place.store(&film, std::memory_order_release);
        sceKernelSignalSema(wake_, 1);
        return;
    }
}

void MeScreenFilms::turn(uint64_t now_us, const Show& show) {
    const float dt = last_us_ ? float(now_us - last_us_) * 1e-6f : 0.f;
    last_us_ = now_us;
    for (size_t i = films_.size(); i-- > 0;) {
        auto& film = *films_[i];
        if (film.used || film.work.load(std::memory_order_acquire) == Asked) continue;
        drop(film);
        films_.erase(films_.begin() + long(i));
    }
    if (thread_ < 0) return;
    for (size_t i = 0; i < shown_.size(); ++i) {
        auto& film = *shown_[i];
        const bool seen = film.seen;
        film.seen = false;
        const int work = film.work.load(std::memory_order_acquire);
        if (seen) film.waited += dt;
        if (film.dead || work == Asked) continue;
        if (work == Failed || (work == Done && film.pictures == 0 && !room(film))) {
            if (log_) log_(("screen film " + film.file + " stays still: " + (film.why.empty() ? "memory" : film.why)).c_str());
            film.dead = true;
            continue;
        }
        if (work == Done) {
            const auto& header = film.reader.header();
            if (film.pictures == 0) {
                film.open = true;
                film.key = MeMaterialParams::key(film.reader.movie(), "film");
                char line[200];
                std::snprintf(line, sizeof line, "screen film %s: %ux%u, %u pictures, %.1f/s, %u B of memory", film.file.c_str(),
                              unsigned(header.width), unsigned(header.height), unsigned(header.pictures), header.rate,
                              unsigned(film.reader.memory() + header.bytes() * 2));
                if (log_) log_(line);
            } else {
                film.front = film.front == 0 ? 1 : 0;
                show(int(i), static_cast<uint8_t*>(film.base) + size_t(film.front) * header.bytes(), header.width, header.height);
            }
            film.work.store(Idle, std::memory_order_relaxed);
        }
        if (!film.open) {
            if (seen) ask(film, 0, false);
            continue;
        }
        if (!seen) continue;  // out of sight it stands still
        const auto& header = film.reader.header();
        if (film.front < 0) {
            ask(film, 1, true);
            film.waited = 0;
            continue;
        }
        if (film.set == kFilmStopped) {
            if (!film.first) ask(film, 1, true);
            film.first = true;
            continue;
        }
        const bool ended = film.reader.last() && !(header.flags & kScreenFilmLoops);
        const int due = film.clock.step(film.waited, header.rate, runs_ && film.set == kFilmPlays && !ended);
        film.waited = 0;
        if (due > 0) {
            film.first = false;
            ask(film, due, false);
        }
    }
}

const void* MeScreenFilms::picture(int number, unsigned* width, unsigned* height) const {
    const auto& film = *shown_[size_t(number)];
    if (film.front < 0) return nullptr;
    const auto& header = film.reader.header();
    *width = header.width;
    *height = header.height;
    return static_cast<const uint8_t*>(film.base) + size_t(film.front) * header.bytes();
}

int MeScreenFilms::entry(unsigned, void* arg) {
    NativeThreadScope cleanup;
    (*static_cast<MeScreenFilms**>(arg))->work();
    return 0;
}

void MeScreenFilms::work() {
    while (sceKernelWaitSema(wake_, 1, nullptr) >= 0 && !stop_.load()) {
        Film* film = nullptr;
        for (auto& place : queue_)
            if ((film = place.exchange(nullptr, std::memory_order_acquire))) break;
        if (!film) continue;
        bool good = true;
        if (film->pictures == 0) {
            good = film->reader.open(folder + '/' + film->file + ".film", film->why);
        } else {
            if (film->rewind) film->reader.rewind();
            for (int i = 0; good && i < film->pictures; ++i) {
                // A film that does not loop stops on its last picture.
                if (i && film->reader.last() && !(film->reader.header().flags & kScreenFilmLoops)) break;
                good = film->reader.next(film->why);
            }
            if (good) std::memcpy(film->target, film->reader.picture().data(), film->reader.header().bytes());
        }
        film->work.store(good ? Done : Failed, std::memory_order_release);
    }
}

void MeScreenFilms::shutdown() {
    if (thread_ >= 0) {
        stop_.store(true);
        sceKernelSignalSema(wake_, 1);
        sceKernelWaitThreadEnd(thread_, nullptr, nullptr);
        sceKernelDeleteThread(thread_);
        thread_ = -1;
        stop_.store(false);
    }
    if (wake_ >= 0) sceKernelDeleteSema(wake_);
    wake_ = -1;
    for (auto& place : queue_) place.store(nullptr);
    for (auto& film : films_) drop(*film);
    shown_.clear();
    films_.clear();
}

}  // namespace amr::vita
