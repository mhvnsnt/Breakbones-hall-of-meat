#include "core/thread_layout.h"

#include <atomic>
#include <cstdio>

#ifdef __vita__
#include <psp2/kernel/cpu.h>
#include <psp2/kernel/threadmgr.h>
#endif

namespace amr {
namespace {
constexpr int kCore0 = 0x10000, kCore1 = 0x20000, kCore2 = 0x40000, kAny = kCore0 | kCore1 | kCore2;
#ifdef __vita__
static_assert(kCore0 == SCE_KERNEL_CPU_MASK_USER_0 && kCore1 == SCE_KERNEL_CPU_MASK_USER_1 &&
              kCore2 == SCE_KERNEL_CPU_MASK_USER_2 && kAny == SCE_KERNEL_CPU_MASK_USER_ALL);
#endif
// 0x10000100 is the default user priority (160). The range is 64 to 191.
constexpr int kNormal = 0x10000100, kLoad = 0x10000110;

std::atomic<bool> pinned{false};
#ifdef __vita__
std::atomic<int> ids[int(ThreadRole::Count)];
#endif
}  // namespace

// Pinned order on core 2: the sound port (a copy every 21 ms), the skin, the
// mixer, the Alice decoder, the GPU clock, then everything that reads files.
// The mixer keeps 0x58 around the lock it shares with the game and goes below
// the skin while it mixes (MeAudioBridge::lower_mix).
const ThreadRow thread_table[int(ThreadRole::Count)] = {
    {ThreadRole::Game, "main", {0, 0}, {kCore0, 0}},
    {ThreadRole::Render, "amr_render", {kAny, kNormal}, {kCore1, kNormal}},
    {ThreadRole::Skin, "amr_skin", {kAny, kNormal}, {kCore2, kNormal}},
    {ThreadRole::AudioOut, "amr_audio_out", {kAny, 0x40}, {kCore2, 0x40}},
    {ThreadRole::AudioMix, "amr_audio_mix", {0, 0x58}, {kCore2, 0x58}},  // open: not on the launching core
    {ThreadRole::VorbisDecode, "amr_vorbis_dec", {kAny, 0x60}, {kCore2, 0x1000010A}},
    {ThreadRole::GpuTime, "amr_gpu_time", {kAny, kNormal}, {kCore2, 0x1000010C}},
    {ThreadRole::Display, "gxm display", {0, 0}, {kCore2, 0}},
    {ThreadRole::GeometryRead, "amr_geometry", {kAny, kNormal}, {kCore2, kLoad}},
    {ThreadRole::TextureRead, "me_prefetch", {kAny, kLoad}, {kCore2, kLoad}},
    {ThreadRole::LevelDisplay, "level_display", {kAny, kLoad}, {kCore2, kLoad}},
    {ThreadRole::PackageRead, "amr_package", {kAny, kLoad}, {kCore2, kLoad}},
    {ThreadRole::SoundRead, "amr_ima_read", {kAny, kLoad}, {kCore2, kLoad}},
    {ThreadRole::LevelRead, "amr_loader", {kCore2, kLoad}, {kCore2, kLoad}},
    {ThreadRole::SourceHash, "amr_source_sha", {kCore2, kLoad}, {kCore2, kLoad}},
    {ThreadRole::Save, "amr_save", {kCore2, kLoad}, {kCore2, kLoad}},
    {ThreadRole::UiRead, "amr_ui_io", {kCore2, kLoad}, {kCore2, kLoad}},
    {ThreadRole::TlsCheck, "amr_tls_check", {kCore2, kLoad}, {kCore2, kLoad}},
    {ThreadRole::CardWrite, "amr_card", {kAny, kLoad}, {kCore2, kLoad}},
    {ThreadRole::FilmSound, "me_film_sound", {kAny, 0x40}, {kCore2, 0x40}},  // beside amr_audio_out, only during a film
    {ThreadRole::AssetDecode, "amr_decode", {kAny, kLoad}, {kCore2, kLoad}},
    {ThreadRole::ScreenFilm, "me_screen_film", {kAny, kLoad}, {kCore2, kLoad}},
    {ThreadRole::LoadingFilm, "me_load_film", {kCore2, kLoad}, {kCore2, kLoad}},  // only while a level loads
};

bool threads_pinned() { return pinned.load(std::memory_order_relaxed); }

ThreadPlace thread_place(ThreadRole role) {
    const auto& row = thread_table[int(role)];
    return threads_pinned() ? row.pinned : row.open;
}

int pin_threads() {
#ifdef __vita__
    const int self = sceKernelGetThreadId();
    const int before = sceKernelGetThreadCpuAffinityMask(self);
    const int rc = sceKernelChangeThreadCpuAffinityMask(self, kCore0);
    if (rc < 0) return rc;
    const int now = sceKernelGetThreadCpuAffinityMask(self);
    if (now != kCore0) {  // accepted but not done
        if (before > 0) sceKernelChangeThreadCpuAffinityMask(self, before);
        return now < 0 ? now : -1;
    }
#endif
    pinned.store(true, std::memory_order_relaxed);
#ifdef __vita__
    // The log started this thread with its first line.
    const int card = ids[int(ThreadRole::CardWrite)].load(std::memory_order_acquire);
    if (card > 0) sceKernelChangeThreadCpuAffinityMask(card, thread_place(ThreadRole::CardWrite).cores);
#endif
    adopt_thread(ThreadRole::Game);
    return 0;
}

void adopt_thread(ThreadRole role) {
#ifdef __vita__
    const int self = sceKernelGetThreadId();
    const auto place = thread_place(role);
    if (place.cores) sceKernelChangeThreadCpuAffinityMask(self, place.cores);
    ids[int(role)].store(self, std::memory_order_release);
#else
    (void)role;
#endif
}

#ifdef __vita__
int create_thread(ThreadRole role, int (*entry)(unsigned int, void*), unsigned int stack) {
    auto place = thread_place(role);
    if (!place.cores) {
        place.cores = kAny;
        const int core = sceKernelGetCpuId();
        if (core >= 0 && core <= 2) place.cores &= ~(kCore0 << core);
    }
    const int id = sceKernelCreateThread(thread_table[int(role)].name, entry, place.priority, stack, 0,
                                         place.cores, nullptr);
    if (id >= 0) ids[int(role)].store(id, std::memory_order_release);
    return id;
}
#else
void reset_threads_for_test() { pinned.store(false, std::memory_order_relaxed); }
#endif

ThreadMark ThreadMark::now() {
#ifdef __vita__
    SceKernelThreadInfo info{};
    info.size = sizeof info;
    if (sceKernelGetThreadInfo(sceKernelGetThreadId(), &info) >= 0)
        return {info.runClocks, unsigned(info.threadPreemptCount), unsigned(info.changeCpuCount),
                sceKernelGetCpuId(), int(info.currentPriority)};
#endif
    return {};
}

const char* thread_name(int id) {
#ifdef __vita__
    if (id > 0)
        for (const auto& row : thread_table)
            if (ids[int(row.role)].load(std::memory_order_acquire) == id) return row.name;
#else
    (void)id;
#endif
    return nullptr;
}

void report_threads(const std::function<void(const char*)>& line) {
#ifdef __vita__
    for (const auto& row : thread_table) {
        const int id = ids[int(row.role)].load(std::memory_order_acquire);
        SceKernelThreadInfo info{};
        info.size = sizeof info;
        // Loaders end and are deleted: no line for them.
        if (id <= 0 || sceKernelGetThreadInfo(id, &info) < 0) continue;
        char text[192];
        std::snprintf(text, sizeof text,
                      "thread %-14s cores=%x priority=%d last_core=%d moves=%d preempted=%u run_ms=%llu",
                      row.name, unsigned(info.currentCpuAffinityMask) >> 16, int(info.currentPriority),
                      int(info.lastExecutedCpuId), int(info.changeCpuCount), unsigned(info.threadPreemptCount),
                      (unsigned long long)info.runClocks / 1000);
        line(text);
    }
#else
    (void)line;
#endif
}

}  // namespace amr
