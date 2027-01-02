// Debug sampling profiler (Linux): SKATEIT_PROFILE=<file> records the
// interrupted instruction pointer ~1000x/s (CPU time) and writes
// "<offset-in-executable>" lines on exit, for offline symbolization with nm.
#if defined(__linux__)
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ucontext.h>
#include <sys/time.h>
#include <algorithm>
#include <atomic>
#include <link.h>
#include "memory.h"
#include <string>
#include <unistd.h>

namespace {
constexpr size_t kMax = 1 << 20;
uintptr_t g_samples[kMax];
uint32_t g_tids[kMax];
uint32_t g_gthr[kMax];  // current guest OSThread (0x800000E4)
std::atomic<size_t> g_count{0};
uintptr_t g_base = 0;
const char* g_path = nullptr;

void on_prof(int, siginfo_t*, void* uc) {
    size_t i = g_count.fetch_add(1, std::memory_order_relaxed);
    if (i < kMax) {
        g_samples[i] = (uintptr_t)((ucontext_t*)uc)->uc_mcontext.gregs[REG_RIP];
        g_tids[i] = (uint32_t)gettid();
        g_gthr[i] = mem::base ? __builtin_bswap32(*(uint32_t*)mem::virt(0x800000E4)) : 0;
    }
}

int find_base(struct dl_phdr_info* info, size_t, void*) {
    if (!info->dlpi_name || !info->dlpi_name[0]) {  // the main executable
        g_base = info->dlpi_addr;
        return 1;
    }
    return 0;
}

void copy_maps(const std::string& to) {
    if (FILE* in = fopen("/proc/self/maps", "r")) {
        if (FILE* out = fopen(to.c_str(), "w")) {
            char buf[4096];
            size_t k;
            while ((k = fread(buf, 1, sizeof(buf), in)) > 0) fwrite(buf, 1, k, out);
            fclose(out);
        }
        fclose(in);
    }
}

void dump() {
    FILE* f = fopen(g_path, "w");
    if (!f) return;
    size_t n = std::min(g_count.load(), kMax);
    // "<tid> <absolute address>"; the executable's load base is on the first
    // line and the process maps are written next to the file (.maps) so
    // samples in shared libraries (GL driver, libc) can be attributed too.
    fprintf(f, "base %lx main %u\n", (unsigned long)g_base, (unsigned)getpid());
    for (size_t i = 0; i < n; i++) fprintf(f, "%u %lx %x\n", g_tids[i], (unsigned long)g_samples[i], g_gthr[i]);
    fclose(f);
    copy_maps(std::string(g_path) + ".maps");
    fprintf(stderr, "[I] profiler: %zu samples written to %s\n", n, g_path);
}

struct Init {
    Init() {
        g_path = getenv("SKATEIT_PROFILE");
        if (!g_path) return;
        dl_iterate_phdr(find_base, nullptr);
        struct sigaction sa;
        memset(&sa, 0, sizeof(sa));
        sa.sa_sigaction = on_prof;
        sa.sa_flags = SA_SIGINFO | SA_RESTART;
        sigaction(SIGPROF, &sa, nullptr);
        itimerval t{{0, 1000}, {0, 1000}};
        setitimer(ITIMER_PROF, &t, nullptr);
        atexit(dump);
    }
} g_init;
}  // namespace

// Libraries loaded with the GL context (driver) are unloaded again by exit:
// snapshot the maps once they are in.
namespace profiler {
void snapshot_maps() {
    if (g_path) copy_maps(std::string(g_path) + ".maps0");
}
}  // namespace profiler
#else
namespace profiler {
void snapshot_maps() {}
}
#endif
