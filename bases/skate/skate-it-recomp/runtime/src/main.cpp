#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <algorithm>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/resource.h>
#endif
#include "audio.h"
#include "config.h"
#include "input_script.h"
#include "boot.h"
#ifdef SKATEIT_GAME_MODULE
#include "game_setup.h"
#endif
#include "cpu.h"
#include "gx/gx.h"
#include "gx/render.h"
#include "hw/hw.h"
#include "hw/ipc.h"
#include "log.h"
#include "memory.h"
#include "os_hle.h"

extern volatile uint32_t g_irq_pending;
extern volatile int g_dump_request;

#ifndef _WIN32
#include <csignal>
static void on_usr1(int) { g_dump_request = 1; g_irq_pending = 1; }
#endif

namespace host_input {
extern bool g_test_input;
}
namespace overlay {
void toggle();
}

static void usage() {
    fprintf(stderr,
            "usage: skateit [options] [game-dir]\n"
            "  game-dir         extracted data partition (contains sys/ and files/)\n"
            "                   default: ./game/RVSP69\n"
            "  --nand <dir>     NAND/save directory (default: ./nand)\n"
            "  --fullscreen\n"
            "  --scale <n>      internal resolution multiplier (default 2)\n"
            "  --aspect <4:3|16:9>  display aspect (default 16:9)\n"
            "  --log <0-4>      log level (default 2)\n"
#ifdef SKATEIT_GAME_MODULE
            "  --data <dir>     folder for the built game, saves, settings and logs\n"
            "  --prepare        only build the game from your disc, with --game\n"
            "  --game <path>    disc image or extracted disc to build from\n"
#endif
    );
}

// Games compete with everything else running on the PC (browsers, recorders,
// other games): a slightly higher priority avoids stutters. Not allowed for
// every user on Linux; then nothing changes.
static void raise_priority() {
#ifdef _WIN32
    SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);
#else
    for (int n : {-8, -5, -2}) {
        if (setpriority(PRIO_PROCESS, 0, n) == 0) {  // (threads started later inherit it)
            LOG_INFO("process priority raised (nice %d)", n);
            return;
        }
    }
#endif
}

int main(int argc, char** argv) {
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) { usage(); return 0; }
    }
#ifdef SKATEIT_GAME_MODULE
    if (int code = game_setup::start(argc, argv); code >= 0) return code;
#endif
    std::string disc_root = "game/RVSP69";
    std::string nand_root = "nand";
    config::load("skateit.ini");
    bool fullscreen = config::s.fullscreen;
    // RecompLauncher's controller mode is used on a TV or a Steam Deck.
    if (const char* mode = getenv("RECOMPLAUNCHER_MODE"); mode && !strcmp(mode, "bigpicture")) fullscreen = true;
    bool open_menu = false;
    std::string script_path, shot_dir;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--nand" && i + 1 < argc) nand_root = argv[++i];
        else if (a == "--fullscreen") fullscreen = true;
        else if (a == "--scale" && i + 1 < argc) config::s.render_scale = std::max(1, std::min(8, atoi(argv[++i])));
        else if (a == "--test-input") host_input::g_test_input = true;
        else if (a == "--open-menu") open_menu = true;
        else if (a == "--dump-audio" && i + 1 < argc) audio::g_dump_path = argv[++i];
        else if (a == "--script" && i + 1 < argc) script_path = argv[++i];
        else if (a == "--shot-dir" && i + 1 < argc) shot_dir = argv[++i];
        else if (a == "--dump-frames" && i + 1 < argc) render::g_dump_dir = argv[++i];
        else if (a == "--dump-every" && i + 1 < argc) render::g_dump_every = std::max(1, atoi(argv[++i]));
        else if (a == "--aspect" && i + 1 < argc) config::s.aspect = std::string(argv[++i]) == "4:3" ? config::ASPECT_4_3 : config::ASPECT_16_9;
        else if (a == "--log" && i + 1 < argc) logging::level = atoi(argv[++i]);
        else if (!a.empty() && a[0] != '-') disc_root = a;
        else { usage(); return 1; }
    }
    if (!std::filesystem::exists(disc_root + "/sys/main.dol")) {
        LOG_ERR("no extracted game found at '%s' (expected sys/main.dol). See README.", disc_root.c_str());
        return 1;
    }

    if (!mem::init()) return 1;
    boot::Info info;
    if (!boot::load(disc_root, info)) return 1;
    if (!disc::open(disc_root)) return 1;

    ipc::config.disc_root = disc_root;
    ipc::config.nand_root = std::filesystem::absolute(nand_root).string();
    ipc::config.title_id = info.title_id;
    ipc::config.ios_version = info.ios;

    if (!script_path.empty() && !input_script::load(script_path, shot_dir)) return 1;
    raise_priority();
    cpu::init();
    hw::init();
    gx::init();
    audio::init();
    if (!render::create_window(config::s.window_width, config::s.window_height, fullscreen)) return 1;
    if (open_menu) overlay::toggle();

    // Host timer: wakes the guest's interrupt poll points ~1000x per second.
    std::thread ticker([] {
        for (;;) {
            std::this_thread::sleep_for(std::chrono::microseconds(500));
            g_irq_pending = 1;
        }
    });
    ticker.detach();

#ifndef _WIN32
    signal(SIGUSR1, on_usr1);
#endif
    os_hle::run_guest(info.entry);
    return 0;
}
