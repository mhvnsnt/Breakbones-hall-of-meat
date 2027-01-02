#include "test.h"
#include "core/thread_layout.h"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#ifndef AMR_SOURCE_DIR
#define AMR_SOURCE_DIR "."
#endif
using namespace amr;
namespace {
constexpr int core0 = 0x10000, core1 = 0x20000, core2 = 0x40000;
// 0x10000100 + n and 160 + n are the same priority.
int rank(int priority) { return priority >= 0x10000000 ? 160 + (priority & 0xff) : priority; }
int priority(ThreadRole role) { return rank(thread_place(role).priority); }
}

TEST(thread_layout_gives_core_0_to_the_game_alone) {
    reset_threads_for_test();
    CHECK_EQ(pin_threads(), 0);
    CHECK(threads_pinned());
    for (int i = 0; i < int(ThreadRole::Count); ++i) {
        const auto role = ThreadRole(i);
        CHECK(thread_table[i].role == role);
        CHECK_EQ(thread_place(role).cores,
                 role == ThreadRole::Game ? core0 : role == ThreadRole::Render ? core1 : core2);
    }
    CHECK(priority(ThreadRole::AudioOut) < priority(ThreadRole::Skin));
    // The lowered mixer (MeAudioBridge) is 168: below the skin, above the rest.
    for (auto role : {ThreadRole::VorbisDecode, ThreadRole::GpuTime, ThreadRole::GeometryRead,
                      ThreadRole::TextureRead, ThreadRole::LevelDisplay, ThreadRole::PackageRead,
                      ThreadRole::SoundRead, ThreadRole::LevelRead, ThreadRole::SourceHash, ThreadRole::Save,
                      ThreadRole::UiRead, ThreadRole::CardWrite, ThreadRole::ScreenFilm}) {
        CHECK(priority(role) > 168);
        CHECK(priority(role) <= 191);
    }
    reset_threads_for_test();
}

TEST(thread_layout_without_the_switch_is_the_old_one) {
    reset_threads_for_test();
    const auto is = [](ThreadRole role, int cores, int priority) {
        return thread_place(role).cores == cores && thread_place(role).priority == priority;
    };
    CHECK(is(ThreadRole::Game, 0, 0) && is(ThreadRole::Display, 0, 0) && is(ThreadRole::AudioMix, 0, 0x58));
    CHECK(is(ThreadRole::AudioOut, 0x70000, 0x40) && is(ThreadRole::VorbisDecode, 0x70000, 0x60));
    for (auto role : {ThreadRole::Render, ThreadRole::Skin, ThreadRole::GpuTime, ThreadRole::GeometryRead})
        CHECK(is(role, 0x70000, 0x10000100));
    for (auto role : {ThreadRole::TextureRead, ThreadRole::LevelDisplay, ThreadRole::PackageRead,
                      ThreadRole::SoundRead})
        CHECK(is(role, 0x70000, 0x10000110));
    for (auto role : {ThreadRole::LevelRead, ThreadRole::SourceHash, ThreadRole::Save, ThreadRole::UiRead,
                      ThreadRole::TlsCheck})
        CHECK(is(role, core2, 0x10000110));
}

// A thread made elsewhere could land on the core of the game.
TEST(thread_layout_is_the_only_place_that_creates_a_thread) {
    int files = 0;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(AMR_SOURCE_DIR "/src")) {
        const auto ext = entry.path().extension();
        if (ext != ".cpp" && ext != ".h" && ext != ".c") continue;
        ++files;
        const auto path = entry.path().lexically_relative(AMR_SOURCE_DIR "/src");
        if (path == "core/thread_layout.cpp") continue;
        std::ifstream in(entry.path(), std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), {});
        for (const std::string call : {"sceKernelCreateThread(", "sceKernelChangeThreadCpuAffinityMask(", "pthread_create("}) {
            const auto first = text.find(call);
            if (first == std::string::npos) continue;
            // updater.self runs in a separate process, before the game exists.
            // Only its single download worker is outside the engine's thread table.
            if (path == "vita/updater/dialog.c" && call == "sceKernelCreateThread(" &&
                text.find(call, first + 1) == std::string::npos) continue;
            std::printf("    %s calls %s\n", path.string().c_str(), call.c_str());
            CHECK(false);
        }
    }
    CHECK(files > 100);
}
