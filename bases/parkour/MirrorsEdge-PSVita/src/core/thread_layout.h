// Where the threads of the engine run on the Vita: core, priority, name.
// Every thread is created here, so the table lists them all.
#pragma once
#include <functional>

namespace amr {

enum class ThreadRole : int {
    Game, Render, Skin, AudioOut, AudioMix, VorbisDecode, GpuTime, Display,
    GeometryRead, TextureRead, LevelDisplay, PackageRead, SoundRead,
    LevelRead, SourceHash, Save, UiRead, TlsCheck, CardWrite, FilmSound, AssetDecode, ScreenFilm, LoadingFilm, Count
};

struct ThreadPlace {
    int cores;     // affinity mask, SCE_KERNEL_CPU_MASK_USER_*. 0: the caller decides
    int priority;  // lower runs first. 0: not ours to set
};

struct ThreadRow {
    ThreadRole role;
    const char* name;
    ThreadPlace open;    // the scheduler picks a core
    ThreadPlace pinned;  // game alone on core 0, render on 1, helpers on 2
};

extern const ThreadRow thread_table[int(ThreadRole::Count)];

// Pins the calling thread, which must be the game thread, and makes every
// later thread use the pinned layout. Call it before the first thread starts.
// Returns 0, or the refusal of the kernel. A refusal keeps the open layout.
int pin_threads();
bool threads_pinned();

ThreadPlace thread_place(ThreadRole role);

// The thread that runs this is `role`: for a thread the system creates.
// Moves it if the layout is pinned.
void adopt_thread(ThreadRole role);

// What the kernel says about the calling thread. Wall time without run time was spent waiting, or
// another thread had the core. Zeros on a host.
struct ThreadMark {
    unsigned long long run_us = 0;
    unsigned preempted = 0, moved = 0;
    int core = -1, priority = 0;
    static ThreadMark now();
};

// The name of a thread of the table that exists now, null for any other number.
const char* thread_name(int id);

// One line per thread that exists, with what the kernel says about it.
void report_threads(const std::function<void(const char*)>& line);

#ifdef __vita__
// sceKernelCreateThread with the place of the role.
int create_thread(ThreadRole role, int (*entry)(unsigned int, void*), unsigned int stack);
#else
void reset_threads_for_test();
#endif

}  // namespace amr
