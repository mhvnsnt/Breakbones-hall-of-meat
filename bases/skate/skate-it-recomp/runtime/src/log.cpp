#include "log.h"

#include <chrono>
#include <cstdlib>
#include <thread>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

#include <cstdarg>
#include <mutex>

namespace logging {
int level = 2;
static std::mutex g_mutex;

void write(int lvl, const char* fmt, ...) {
    static const char* kTags[] = {"E", "W", "I", "D", "T"};
    std::lock_guard<std::mutex> lock(g_mutex);
    fprintf(stderr, "[%s] ", kTags[lvl < 0 ? 0 : (lvl > 4 ? 4 : lvl)]);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}
}  // namespace logging

void fatal(const char* fmt, ...) {
    fprintf(stderr, "[FATAL] ");
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    fflush(stderr);
    abort();
}

static void end_process() {
#ifdef _WIN32
    TerminateProcess(GetCurrentProcess(), 0);
#else
    _exit(0);
#endif
}

void begin_exit() {
    std::thread([] {
        std::this_thread::sleep_for(std::chrono::seconds(5));
        end_process();
    }).detach();
}

void finish_exit() {
    fflush(nullptr);
#ifdef _WIN32
    end_process();  // unloading the graphics driver can hang
#endif
    std::exit(0);
}
