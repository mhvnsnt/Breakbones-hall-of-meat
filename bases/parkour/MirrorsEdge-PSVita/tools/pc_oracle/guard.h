// Host protection for a recording run. Every patch here is an import table
// entry of MirrorsEdge.exe; no game code or file is modified.
#pragma once
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <shlobj.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

namespace oracle {
extern FILE* g_log;
void logf(const char* fmt, ...);

inline bool poke(uint32_t slot, const void* value) {
    DWORD old;
    if (!VirtualProtect(reinterpret_cast<void*>(slot), 4, PAGE_READWRITE, &old)) return false;
    *reinterpret_cast<const void**>(slot) = value;
    VirtualProtect(reinterpret_cast<void*>(slot), 4, old, &old);
    return true;
}

// Redirects Documents to ORACLE_DOCS, keeps the game from taking focus,
// the mouse or any system setting, and cuts its sockets.
bool install_guard();
// False means the launcher must not let the game run.
bool install_window_guard();
// True for a rendered run: D3D9 has no device on a hidden desktop, so the
// window stays on the user's desktop but outside every monitor.
bool off_screen();
// Off-screen runs: moves any window this thread creates, from any DLL.
void watch_windows();
// Saves the next presented frame as a BMP.
void request_shot(const char* path);
bool shot_pending();
}  // namespace oracle
