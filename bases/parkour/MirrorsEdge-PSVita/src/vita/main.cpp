#include "core/native_thread.h"
#include "core/engine_clock.h"
#include "core/thread_layout.h"
#include "core/vita_paths.h"
#include "core/native_probe.h"
#include "core/async_package_loader.h"
#include "core/async_level_loader.h"
#include "core/activation_bundle.h"
#include "core/body_blob.h"
// PS Vita: run the shared engine scenario (src/core/scenario.h) and write the
// measurements to ux0:data/amr/amr.log. The scenario loads the packages from
// ux0:data/amr/packages (streamed loader), links them, instantiates their
// objects, applies Coalesced_INT.bin, adopts the two level packages, starts the
// game, creates the local player and runs the ticks from ux0:data/amr/run.cfg
// (900 ticks with forward:30-150 by default). The platform side, in this file,
// supplies the clock, mallinfo, the file services and the log sink, and adds
// per-phase time/heap, tick percentiles and the pawn's final pose. No rendering.
//
// Memory reservations. Newlib allocates one fixed memblock for malloc at
// startup; the size comes from this symbol (default 128 MiB in VitaSDK).
// ATTRIBUTE2=12 grants the extended main pool. Existing device logs leave
// 100 MiB outside a 256 MiB heap. The build sets the reservation through
// AMR_VITA_HEAP_MIB, before run.cfg can be read.
// This is a reservation, not the resident-heap target. See docs/DI_MEMORY.md.
// Main stack remains 1 MiB for recursive linking and instantiation.
constexpr unsigned int kNewlibHeapReservationBytes = AMR_VITA_HEAP_MIB * 1024u * 1024u;
extern "C" {
unsigned int _newlib_heap_size_user = kNewlibHeapReservationBytes;
unsigned int sceUserMainThreadStackSize = 1u * 1024u * 1024u;
}

#include <atomic>
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <iterator>
#include <memory>
#include <new>
#include <string>
#include <vector>

#include <malloc.h>
#include <psp2/ctrl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/power.h>
#include <psp2/perf.h>

#include "core/audio_runtime.h"
#include "core/package.h"
#include "core/perf.h"
#include "core/scenario.h"
#include "vita/audio_out.h"
#include "vita/game_app.h"
#include "vita/scene_app.h"
#include "vita/tick_pmu.h"

// The profile counts every heap allocation by replacing the global operators:
// newlib's malloc is the allocator the run uses, so these catch std::string,
// vector growth, map nodes and the explicit new/delete in the core.
// With the pipeline, the existing non-atomic allocation profile counts only
// the game owner. Render/skin allocations cannot race its tick snapshots.
// The startup-only option is set before workers are created. Each worker
// samples newlib's allocator and publishes maxima without taking a log lock.
SceUID profile_game_thread = -1;
unsigned heap_probe_requested = 0;
std::atomic<unsigned> heap_probe_mode{0};
std::atomic<unsigned> heap_probe_small_allocs{0};
std::atomic<unsigned> heap_probe_peak{0};
std::atomic<unsigned> heap_probe_arena{0};
std::atomic<unsigned> heap_probe_failures{0};

void record_max(std::atomic<unsigned>& peak, unsigned value) {
    auto previous = peak.load(std::memory_order_relaxed);
    while (previous < value &&
           !peak.compare_exchange_weak(previous, value, std::memory_order_relaxed)) {}
}

void sample_heap_peak(std::size_t size, bool failed) {
    const unsigned mode = heap_probe_mode.load(std::memory_order_relaxed);
    if (!mode) return;
    if (failed) heap_probe_failures.fetch_add(1, std::memory_order_relaxed);
    if (mode == 2 && !failed && size < 4096 &&
        heap_probe_small_allocs.fetch_add(1, std::memory_order_relaxed) % 64 != 0) return;
    const auto mi = mallinfo();
    record_max(heap_probe_peak, unsigned(mi.uordblks));
    record_max(heap_probe_arena, unsigned(mi.arena));
}
bool pipeline_alloc_guard = false;
void* operator new(std::size_t n) {
    if (sceKernelGetThreadId() == profile_game_thread && amr::perf::on) {
        ++amr::perf::alloc_calls;
        amr::perf::alloc_bytes += n;
    }
    void* p = std::malloc(n ? n : 1);
    sample_heap_peak(n, !p);
    if (!p) throw std::bad_alloc();
    return p;
}
void* operator new[](std::size_t n) { return ::operator new(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }


namespace {

struct SceTickPmu {
    static int reset() { return scePerfArmPmonReset(SCE_PERF_ARM_PMON_THREAD_ID_SELF); }
    static int select(int n, uint8_t e) { return scePerfArmPmonSelectEvent(SCE_PERF_ARM_PMON_THREAD_ID_SELF, n, e); }
    static int start() { return scePerfArmPmonStart(SCE_PERF_ARM_PMON_THREAD_ID_SELF); }
    static int stop() { return scePerfArmPmonStop(SCE_PERF_ARM_PMON_THREAD_ID_SELF); }
    static int read(int n, uint32_t* p) { return scePerfArmPmonGetCounterValue(SCE_PERF_ARM_PMON_THREAD_ID_SELF, n, p); }
};
amr::vita::TickPmu<SceTickPmu> tick_pmu;

constexpr const char* kLogPath = AMR_VITA_DATA_ROOT "/amr.log";
constexpr const char* kListPath = AMR_VITA_DATA_ROOT "/packages.txt";
constexpr const char* kRunConfigPath = AMR_VITA_DATA_ROOT "/run.cfg";
// When this file exists the program exits after logging instead of waiting for
// START. Used by tools/vita3k_run.py: Vita3K only writes a log file to the
// host once the guest closes it.
constexpr const char* kAutoExitPath = AMR_VITA_DATA_ROOT "/autoexit";
constexpr const char* kPackageDir = AMR_VITA_DATA_ROOT "/packages";
constexpr const char* kCoalescedPath = AMR_VITA_DATA_ROOT "/Coalesced_INT.bin";

// Used when packages.txt is missing. Same set as the host amr_world runs.
const char* const kDefaultPackages[] = {
    "Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse", "AliceGame",
    "Chapter1_L1_P", "Chapter1_L1_Doctor_Ins",
};
const char* const kDefaultLevels[] = {"Chapter1_L1_P", "Chapter1_L1_Doctor_Ins"};

std::FILE* g_log = nullptr;
SceKernelLwMutexWork pipeline_log_mutex{};
bool pipeline_log_lock_ready = false;

void log_line(const char* fmt, ...) {
    if (!g_log) return;
    char stack[2048];
    char* buf = stack;
    std::string wide;
    va_list ap, again;
    va_start(ap, fmt);
    va_copy(again, ap);
    int n = std::vsnprintf(stack, sizeof stack, fmt, ap);
    va_end(ap);
    // Long lines (the run config's input echo) are formatted again at full size.
    if (n >= 0 && size_t(n) >= sizeof stack) {
        wide.resize(size_t(n) + 1);
        std::vsnprintf(&wide[0], wide.size(), fmt, again);
        buf = &wide[0];
    }
    va_end(again);
    if (n < 0) return;
    const size_t len = size_t(n);
    if (pipeline_log_lock_ready) sceKernelLockLwMutex(&pipeline_log_mutex, 1, nullptr);
    std::fwrite(buf, 1, len, g_log);
    std::fputc('\n', g_log);
    std::fflush(g_log);

    // Mirror to stdout: Vita3K copies TTY output into its own log as it happens.

    std::fwrite(buf, 1, len, stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
    if (pipeline_log_lock_ready) sceKernelUnlockLwMutex(&pipeline_log_mutex, 1);
}

// GCC's emulated TLS silently becomes process-global without libpthread.
// Check the actual native-thread path before creating any production workers.
thread_local uint32_t loader_tls_token = 0;
struct LoaderTlsProbe { bool isolated = false, destroyed = false; };
struct LoaderTlsWitness {
    bool* destroyed = nullptr;
    ~LoaderTlsWitness() { if (destroyed) *destroyed = true; }
};
thread_local LoaderTlsWitness loader_tls_witness;
int loader_tls_entry(SceSize, void* arg) {
    amr::NativeThreadScope cleanup;
    auto* probe = *static_cast<LoaderTlsProbe**>(arg);
    loader_tls_witness.destroyed = &probe->destroyed;
    probe->isolated = loader_tls_token == 0;
    loader_tls_token = 0x504b474c;
    return 0;
}
bool check_loader_tls() {
    loader_tls_token = 0x4f574e52;
    struct Ops {
        int create() { return amr::create_thread(amr::ThreadRole::TlsCheck, loader_tls_entry, 64*1024); }
        int start(int thread, LoaderTlsProbe** pointer) {
            return sceKernelStartThread(thread, sizeof *pointer, pointer);
        }
        int wait(int thread) { return sceKernelWaitThreadEnd(thread, nullptr, nullptr); }
        int remove(int thread) { return sceKernelDeleteThread(thread); }
        void result(const char* op, int rc) {
            log_line("loader TLS probe %s rc %d %s", op, rc, rc < 0 ? "FAIL" : "PASS");
        }
        bool isolated(const LoaderTlsProbe& p) {
            return p.isolated && p.destroyed && loader_tls_token == 0x4f574e52;
        }
    } ops;
    const bool ok = amr::run_native_probe(std::make_unique<LoaderTlsProbe>(), ops);
    log_line("loader TLS isolation %s", ok ? "PASS" : "FAIL");
    return ok;
}

// sceKernelGetFreeMemorySize reports the kernel memblock counters, which is
// what the heap reservation is carved from. Returns are kept in the log so a
// failed call is visible instead of looking like zero free memory.
void log_kernel_memory(const char* when) {
    SceKernelFreeMemorySizeInfo mem{};
    mem.size = sizeof mem;
    int rc = sceKernelGetFreeMemorySize(&mem);
    log_line("memory %s user_free %d cdram_free %d phycont_free %d rc %d", when,
             mem.size_user, mem.size_cdram, mem.size_phycont, rc);
}

// Newlib heap counters. `uordblks` is the space handed out by malloc, `arena`
// what the memblock currently spans, `fordblks` what is still free in it.
void log_heap(const char* when) {
    const struct mallinfo mi = mallinfo();
    log_line("heap %s arena %llu used %llu free %llu", when,
             static_cast<unsigned long long>(mi.arena),
             static_cast<unsigned long long>(mi.uordblks),
             static_cast<unsigned long long>(mi.fordblks));
}

// Microsecond wall clock of the process (sceKernelGetProcessTimeWide).
unsigned long long now_us() {
    return amr::engine_clock_us();
}

std::string trim(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n')) ++b;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' || s[e - 1] == '\n')) --e;
    return s.substr(b, e - b);
}

// run.cfg's `mode` and `autopilot` keys are consumed here and removed from the
// text handed to parse_run_config: scene mode does not start the world, and the
// headless keys stay exactly the ones the shared parser knows.
std::string take_run_mode(std::string* text, std::string* autopilot, bool* profile, bool* pmu,
                          bool* pad_record, float* render_scale, float* read_window,
                          amr::vita::GameAppOptions* bisect, amr::vita::SceneAppOptions* scene) {
    std::string mode;
    std::string kept;
    size_t at = 0;
    while (at <= text->size()) {
        const size_t nl = text->find('\n', at);
        const std::string line =
            text->substr(at, nl == std::string::npos ? std::string::npos : nl - at);
        at = nl == std::string::npos ? text->size() + 1 : nl + 1;
        const std::string t = trim(line);
        size_t sep = t.find('=');
        if (sep == std::string::npos) sep = t.find_first_of(" \t");
        const std::string key = trim(t.substr(0, sep));
        if (key == "scene_view" || key == "scene_view_frames" || key == "scene_warmup" ||
            key == "scene_draw_percent" || key == "scene_global_batch" || key == "scene_path") {
            const std::string v = sep == std::string::npos ? "" : trim(t.substr(sep + 1));
            scene->qualification = true;
            if (key == "scene_view") {
                amr::vita::ScenePose pose;
                if (!amr::vita::parse_scene_pose(v, pose) || scene->views.size() >= 32)
                    throw std::runtime_error("invalid scene_view");
                scene->views.push_back(pose);
            } else if (key == "scene_path") {
                if (v.empty()) throw std::runtime_error("empty scene_path");
                scene->scene_path = v;
                bisect->scene_path = v;
            } else {
                char* end=nullptr; long n=std::strtol(v.c_str(),&end,10);
                if(end==v.c_str() || *end || n<0 || n>10000) throw std::runtime_error("invalid scene view count");
                if(key=="scene_global_batch") {if(n>1) throw std::runtime_error("invalid scene_global_batch");scene->global_batch=n==1;}
                if(key=="scene_view_frames") scene->view_frames=int(n);
                if(key=="scene_warmup") scene->warmup_frames=int(n);
                if(key=="scene_draw_percent") {if(n<1||n>100) throw std::runtime_error("invalid scene_draw_percent");scene->draw_percent=int(n);}
            }
            continue;
        }
        if (key == "heap_high_water") {
            const std::string v = sep == std::string::npos ? "" : trim(t.substr(sep + 1));
            if (v != "0" && v != "1" && v != "2")
                throw std::runtime_error("invalid heap_high_water");
            heap_probe_requested = unsigned(v[0] - '0');
            continue;
        }
        if (key == "mode") {
            mode = sep == std::string::npos ? std::string() : trim(t.substr(sep + 1));
            continue;
        }
        if (key == "autopilot") {
            *autopilot = sep == std::string::npos ? "1" : trim(t.substr(sep + 1));
            continue;
        }
        if (key == "pad_record") {
            const std::string v = sep == std::string::npos ? "1" : trim(t.substr(sep + 1));
            *pad_record = !(v == "0" || v == "no" || v == "off");
            continue;
        }
        if (key == "kismet_trace") {
            const std::string v = sep == std::string::npos ? "" : trim(t.substr(sep + 1));
            if (v != "0" && v != "1") throw std::runtime_error("invalid kismet_trace");
            bisect->scenario.kismet_trace = v == "1";
            continue;
        }
        if (key == "profile") {
            const std::string v = sep == std::string::npos ? "1" : trim(t.substr(sep + 1));
            *profile = !(v == "0" || v == "no" || v == "off");
            continue;
        }
        if (key == "render_audit") {
            const std::string v = sep == std::string::npos ? "" : trim(t.substr(sep + 1));
            if (v == "normal" || v == "diffuse" || v == "light" || v == "white") bisect->render_audit = v;
            else log_line("run config invalid render_audit %s; retaining default", v.c_str());
            continue;
        }
        if (key == "post_impl") {
            const std::string v = sep == std::string::npos ? "" : trim(t.substr(sep + 1));
            if (v == "math" || v == "lut") bisect->post_impl = v;
            else log_line("run config invalid post_impl %s; retaining default", v.c_str());
            continue;
        }
        if (key == "display_gamma") {
            const std::string v = sep == std::string::npos ? "" : trim(t.substr(sep + 1));
            char* end = nullptr;
            const float gamma = std::strtof(v.c_str(), &end);
            if (end != v.c_str() && *end == '\0' && gamma >= 1.f && gamma <= 4.f) bisect->display_gamma = gamma;
            else log_line("run config invalid display_gamma %s; retaining default", v.c_str());
            continue;
        }
        if (key == "lightmap_format") {
            const std::string v = sep == std::string::npos ? "" : trim(t.substr(sep + 1));
            if(v=="rgb9e5" || v=="rgb9e5_mip") bisect->lightmap_format=v;
            else log_line("run config invalid lightmap_format %s; retaining current value",v.c_str());
            continue;
        }
        if (key == "grade_mode") {
            const std::string v = sep == std::string::npos ? "" : trim(t.substr(sep + 1));
            if (v == "fragment" || v == "fragment_lean" || v == "post" || v == "off")
                bisect->grade_mode = v;
            else log_line("run config invalid grade_mode %s; retaining default", v.c_str());
            continue;
        }
        if (key == "present_sync" || key == "present_log") {
            const std::string v = sep == std::string::npos ? "" : trim(t.substr(sep + 1));
            if (!bisect->presentation.set(key, v))
                log_line("run config invalid %s %s; retaining current value", key.c_str(), v.c_str());
            continue;
        }
        if (key == "scene_gpu_log") {
            const std::string v = sep == std::string::npos ? "" : trim(t.substr(sep + 1));
            if (v == "deferred" || v == "immediate") scene->gpu_deferred = v == "deferred";
            else log_line("run config invalid scene_gpu_log %s; retaining current value", v.c_str());
            continue;
        }
        if (key == "lod" || key == "lod_bias" || key == "lod_merge" || key == "lod_index16" ||
            key == "lod_merge_extent" || key == "lod_index_cdram") {
            const std::string v = sep == std::string::npos ? "" : trim(t.substr(sep + 1));
            if (!bisect->lod.set(key,v)) log_line("run config invalid %s %s; retaining current value",key.c_str(),v.c_str());
            continue;
        }
        if (key == "hsr_opaque") {
            const std::string v = sep == std::string::npos ? "" : trim(t.substr(sep + 1));
            if (v == "0" || v == "1") bisect->hsr_opaque = v == "1";
            else log_line("run config invalid hsr_opaque %s; retaining current value", v.c_str());
            continue;
        }
        if (key == "timing_window") {
            const std::string v = sep == std::string::npos ? "" : trim(t.substr(sep + 1));
            int first = 0, last = 0;
            if (std::sscanf(v.c_str(), "%d-%d", &first, &last) == 2 && first >= 1 && last >= first) {
                bisect->timing_window_first = first;
                bisect->timing_window_last = last;
            } else {
                log_line("run config invalid timing_window %s; retaining default", v.c_str());
            }
            continue;
        }
        if (key == "pipeline") {
            const std::string v = sep == std::string::npos ? "" : trim(t.substr(sep + 1));
            if (v == "0" || v == "1") bisect->pipeline = v == "1";
            else log_line("run config invalid pipeline %s; retaining default", v.c_str());
            continue;
        }
        // Live pad only (autopilot ignores them): the tick step, the debug text
        // overlay and the required native UI gate.
        if (key == "live_dt") {
            const std::string v = sep == std::string::npos ? "" : trim(t.substr(sep + 1));
            if (v == "fixed" || v == "variable") bisect->live_dt_fixed = v == "fixed";
            else log_line("run config invalid live_dt %s; retaining default (fixed)", v.c_str());
            continue;
        }
        if (key == "hud_debug" || key == "require_ui") {
            const std::string v = sep == std::string::npos ? "" : trim(t.substr(sep + 1));
            bool* flag = key == "hud_debug" ? &bisect->hud_debug : &bisect->require_ui;
            if (v == "0" || v == "1") *flag = v == "1";
            else log_line("run config invalid %s %s; retaining default", key.c_str(), v.c_str());
            continue;
        }
        if (key == "skin_stress") {
            const std::string v = sep == std::string::npos ? "" : trim(t.substr(sep + 1));
            char* end = nullptr; long n = std::strtol(v.c_str(), &end, 10);
            if (!v.empty() && *end == 0 && n >= 0 && n <= 32) bisect->skin_stress = int(n);
            else log_line("run config invalid skin_stress %s; retaining current value", v.c_str());
            continue;
        }
        if (key == "skin_impl") {
            const std::string v = sep == std::string::npos ? "" : trim(t.substr(sep + 1));
            if (v == "scalar" || v == "neon") bisect->skin_neon = v == "neon";
            else log_line("run config invalid skin_impl %s; retaining current value", v.c_str());
            continue;
        }
        if (key == "skin_lanes") {
            const std::string v = sep == std::string::npos ? "" : trim(t.substr(sep + 1));
            if (v == "1" || v == "2" || v == "3") bisect->skin_lanes = v[0] - '0';
            else log_line("run config invalid skin_lanes %s; retaining default", v.c_str());
            continue;
        }
        if (key == "vsync" || key == "display_buffers") {
            const std::string v = sep == std::string::npos ? "" : trim(t.substr(sep + 1));
            if (key == "vsync" && (v == "0" || v == "1")) bisect->vsync = v == "1";
            else if (key == "display_buffers" && (v == "2" || v == "3"))
                bisect->display_buffers = v == "2" ? 2 : 3;
            else log_line("run config invalid %s %s; retaining default", key.c_str(), v.c_str());
            continue;
        }
        bool* toggle = key == "scene_cull_flip" ? &bisect->scene_cull_flip : key == "scene_cull" ? &bisect->scene_cull : key == "char_light" ? &bisect->char_light :
            key == "grade" ? &bisect->grade : key == "npc_draw" ? &bisect->npc_draw :
            key == "alice_draw" ? &bisect->alice_draw :
            key == "contact_shadow" ? &bisect->contact_shadow :
            key == "pad_replay" ? &bisect->pad_replay :
            key == "scene_mips" ? &bisect->scene_mips :
            key == "skin_normals" ? &bisect->skin_normals :
            key == "wait_before_skin" ? &bisect->wait_before_skin : nullptr;
        if (toggle) {
            const std::string v = sep == std::string::npos ? "1" : trim(t.substr(sep + 1));
            *toggle = !(v == "0" || v == "no" || v == "off");
            continue;
        }
        if (key == "render_scale") {
            const std::string v = sep == std::string::npos ? std::string() : trim(t.substr(sep + 1));
            float scale = 0.0f;
            try {
                scale = std::atof(v.c_str());
            } catch (...) {
                scale = 0.0f;
            }
            if (!(scale >= 0.5f && scale <= 1.0f)) {
                log_line("run config render_scale %s is out of [0.5, 1.0]; using 1.0",
                         v.c_str());
                scale = 1.0f;
            }
            *render_scale = scale;
            continue;
        }
        if (key == "pmu") {
            const std::string v = sep == std::string::npos ? "1" : trim(t.substr(sep + 1));
            *pmu = !(v == "0" || v == "no" || v == "off");
            continue;
        }
        if (key == "read_window") {
            const std::string v = sep == std::string::npos ? std::string() : trim(t.substr(sep + 1));
            float kib = 0.0f;
            try {
                kib = std::atof(v.c_str());
            } catch (...) {
                kib = 0.0f;
            }
            if (!(kib >= 1.0f && kib <= 256.0f)) {
                log_line("run config read_window %s is out of [1, 256] KiB; using the default",
                         v.c_str());
                kib = 0.0f;
            }
            *read_window = kib;
            continue;
        }
        kept += line;
        kept += '\n';
    }
    *text = kept;
    return mode;
}

bool file_present(const char* path) {
    SceIoStat st{};
    return sceIoGetstat(path, &st) >= 0;
}

void scene_log(const char* line) { log_line("%s", line); }

// The opt-in profile (run.cfg `profile 1`): one line per category, then the
// natives that took the most time. Nested sections are inclusive, the counts
// are exact. The clock reads line prices the instrumentation itself.
void log_perf_report() {
    tick_pmu.report(log_line);
    if (!amr::perf::on) return;
    log_line("perf categories: category ms calls");
    for (int c = 0; c < amr::perf::kCategoryCount; ++c) {
        const amr::perf::Row& r = amr::perf::rows[c];
        if (!r.calls) continue;
        log_line("perf %-18s %9.2f ms %10llu calls", amr::perf::name(amr::perf::Category(c)),
                 double(r.us) / 1000.0, static_cast<unsigned long long>(r.calls));
    }
    log_line("perf allocations %llu calls %llu bytes; clock reads %llu",
             static_cast<unsigned long long>(amr::perf::alloc_calls),
             static_cast<unsigned long long>(amr::perf::alloc_bytes),
             static_cast<unsigned long long>(amr::perf::now_calls));
    log_line("perf world allocations %llu calls %llu bytes (world ticks only, mix excluded)",
             static_cast<unsigned long long>(amr::perf::tick_alloc_calls),
             static_cast<unsigned long long>(amr::perf::tick_alloc_bytes));
    std::vector<const amr::perf::NativeRow*> sorted;
    for (const amr::perf::NativeRow& r : amr::perf::natives) sorted.push_back(&r);
    std::sort(sorted.begin(), sorted.end(), [](const amr::perf::NativeRow* a,
                                               const amr::perf::NativeRow* b) {
        return a->us > b->us;
    });
    const size_t top = std::min<size_t>(sorted.size(), 20);
    for (size_t i = 0; i < top; ++i) {
        const amr::perf::NativeRow& r = *sorted[i];
        log_line("perf native %8.2f ms %9llu calls %s", double(r.us) / 1000.0,
                 static_cast<unsigned long long>(r.calls), r.path.c_str());
    }
}
void audio_log(const char* line) { log_line("%s", line); }

void log_audio_summary(const amr::AudioRuntime& audio) {
    audio.log_summary(audio_log);
    const amr::AudioRuntimeStats& s = audio.stats();
    log_line("audio mix thread: active %d, queue peak %llu ticks, failed %d, runClocks %llu",
             int(s.output_threaded), static_cast<unsigned long long>(s.output_queue_high_water),
             int(s.output_failed), static_cast<unsigned long long>(s.output_run_clocks));
}

void log_audio_out_summary() {
    const amr::vita::AudioOutStats& o = amr::vita::audio_out_stats();
    log_line("audio out: opened %d port %d grain %d, pushed %llu frames, played %llu, overruns "
             "%llu, underruns %llu, errors %d",
             o.opened ? 1 : 0, o.port, o.grain,
             static_cast<unsigned long long>(o.frames_pushed),
             static_cast<unsigned long long>(o.frames_played),
             static_cast<unsigned long long>(o.overruns),
             static_cast<unsigned long long>(o.underruns), o.output_errors);
}

std::vector<std::string> default_packages() {
    std::vector<std::string> list;
    for (const char* n : kDefaultPackages) list.push_back(n);
    return list;
}

std::vector<std::string> read_package_list() {
    std::FILE* f = std::fopen(kListPath, "r");
    if (!f) {
        log_line("packages.txt missing, using the default list");
        return default_packages();
    }
    std::vector<std::string> list;
    char line[256];
    while (std::fgets(line, sizeof line, f)) {
        std::string name = trim(line);
        if (name.empty() || name[0] == '#') continue;
        if (name.size() > 4 && name.compare(name.size() - 4, 4, ".upk") == 0)
            name.resize(name.size() - 4);
        if (name.find('/') != std::string::npos || name.find('\\') != std::string::npos) {
            log_line("ignoring package list entry with a path: %s", name.c_str());
            continue;
        }
        list.push_back(name);
    }
    std::fclose(f);
    if (list.empty()) {
        log_line("packages.txt has no entries, using the default list");
        return default_packages();
    }
    return list;
}

bool read_text_file(const std::string& path, std::string* out) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    out->clear();
    char buf[512];
    size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) out->append(buf, n);
    std::fclose(f);
    return true;
}

long long file_size(const std::string& path) {
    SceIoStat st{};
    if (sceIoGetstat(path.c_str(), &st) < 0) return -1;
    return static_cast<long long>(st.st_size);
}

void wait_for_start() {
    SceIoStat st{};
    if (sceIoGetstat(kAutoExitPath, &st) >= 0) {
        log_line("autoexit file present, exiting without START");
        return;
    }
    log_line("waiting for START");
    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
    SceCtrlData pad{};
    bool reported_error = false;
    for (;;) {
        int n = sceCtrlPeekBufferPositive(0, &pad, 1);
        if (n > 0 && (pad.buttons & SCE_CTRL_START)) break;
        if (n < 0 && !reported_error) {
            log_line("sceCtrlPeekBufferPositive failed rc %d, still waiting", n);
            reported_error = true;
        }
        sceKernelDelayThread(100 * 1000);
    }
    log_line("START pressed");
}

class VitaPlatform : public amr::ScenarioHost {
public:
    VitaPlatform(bool phase_kernel_memory, bool preload_w1)
        : phase_kernel_memory_(phase_kernel_memory), preload_w1_(preload_w1) {}

    double now_ms() override { return static_cast<double>(now_us()) / 1000.0; }

    amr::HeapSample heap() override {
        const struct mallinfo mi = mallinfo();
        amr::HeapSample h;
        h.valid = true;
        h.arena = static_cast<unsigned long long>(mi.arena);
        h.used = static_cast<unsigned long long>(mi.uordblks);
        h.free = static_cast<unsigned long long>(mi.fordblks);
        return h;
    }

    std::unique_ptr<amr::Package> load_package(const std::string& path, bool stream,
                                               std::string* error) override {
        std::string name = path;
        size_t slash = name.find_last_of('/');
        if (slash != std::string::npos) name = name.substr(slash + 1);
        if (name.size() > 4 && name.compare(name.size() - 4, 4, ".upk") == 0)
            name.resize(name.size() - 4);
        const long long size = file_size(path);
        const unsigned long long t0 = now_us();
        std::unique_ptr<amr::Package> pkg;
        std::string err;
        try {
            pkg = amr::Package::load_file(
                path, stream ? amr::Package::Mode::kStream : amr::Package::default_mode(), &err);
        } catch (const std::bad_alloc&) {
            log_line("package %-24s load failed: out of memory", name.c_str());
            return nullptr;
        } catch (const std::exception& e) {
            err = e.what();
        }
        const unsigned long long load_us = now_us() - t0;
        if (!pkg) {
            log_line("package %-24s load failed file_size %lld load_us %llu error %s",
                     name.c_str(), size, load_us, err.c_str());
            if (error) *error = err;
            return nullptr;
        }
        const amr::PackageSummary& s = pkg->summary();
        log_line("package %-24s file_size %lld load_us %llu v%d/%d engine %d cooker %d "
                 "names %llu imports %llu exports %llu heap_used %llu",
                 name.c_str(), size, load_us, s.version, s.licensee, s.engine_version,
                 s.cooker_version, static_cast<unsigned long long>(pkg->name_map().size()),
                 static_cast<unsigned long long>(pkg->imports().size()),
                 static_cast<unsigned long long>(pkg->exports().size()),
                 static_cast<unsigned long long>(mallinfo().uordblks));
        return pkg;
    }

    bool file_exists(const std::string& path) override {
        SceIoStat st{};
        return sceIoGetstat(path.c_str(), &st) >= 0;
    }

    bool read_text(const std::string& path, std::string* out) override {
        return read_text_file(path, out);
    }

    void log(const std::string& line) override { log_line("%s", line.c_str()); }

    void phase_done(const char* name, double ms, const amr::HeapSample& h) override {
        if (phase_kernel_memory_) log_kernel_memory(name);
        log_line("phase %-13s %9.1f ms, heap arena %llu used %llu free %llu", name, ms,
                 h.valid ? h.arena : 0ull, h.valid ? h.used : 0ull, h.valid ? h.free : 0ull);
        // The initial package tables already saturate the card. Only overlap
        // IMA reads with linking and instance construction, once per launch.
        if (preload_w1_ && std::strcmp(name, "load") == 0) {
            preload_w1_ = false;
            startup_reads_ = amr::start_audio_prefetch();
        }
    }

    void finish_preload() {
        if (!startup_reads_) return;
        log_line("%s", startup_reads_->summary().c_str());
        startup_reads_.reset();
    }

    void error(const std::string& text) override { log_line("error: %s", text.c_str()); }

private:
    bool phase_kernel_memory_;
    bool preload_w1_;
    std::shared_ptr<amr::AudioPrefetch> startup_reads_;
};

}  // namespace

int main() {
    sceIoMkdir("ux0:data", 0777);
    sceIoMkdir(AMR_VITA_DATA_ROOT, 0777);
    g_log = std::fopen(kLogPath, "w");
    if (!g_log) return 1;

    log_line("amr vita world");
    if (!check_loader_tls()) { std::fclose(g_log); g_log = nullptr; return 1; }
    log_line("build %s %s", __DATE__, __TIME__);
    log_line("heap newlib_request_bytes %u main_stack_bytes %u", _newlib_heap_size_user,
             sceUserMainThreadStackSize);
    if (_newlib_heap_size_user != kNewlibHeapReservationBytes) {
        log_line("error: newlib heap reservation expected %u bytes", kNewlibHeapReservationBytes);
        std::fclose(g_log);
        return 1;
    }
    log_line("log %s", kLogPath);
    log_kernel_memory("before");
    log_heap("before");
    {
        // The app starts at the system's app-mode clocks. The values a game
        // may use are ARM 444 / bus 222 / GPU 222 MHz; request them explicitly
        // and log what the kernel reports before and after, so a timing run
        // can be read against the clock it actually ran at.
        const int arm0 = scePowerGetArmClockFrequency();
        const int bus0 = scePowerGetBusClockFrequency();
        const int gpu0 = scePowerGetGpuClockFrequency();
        const int xbar0 = scePowerGetGpuXbarClockFrequency();
        log_line("clock before arm %d bus %d gpu %d gpu_xbar %d MHz", arm0, bus0, gpu0, xbar0);
        const int ra = scePowerSetArmClockFrequency(444);
        const int rb = scePowerSetBusClockFrequency(222);
        const int rg = scePowerSetGpuClockFrequency(222);
        const int rx = scePowerSetGpuXbarClockFrequency(222);
        log_line("clock set rc arm %d bus %d gpu %d gpu_xbar %d", ra, rb, rg, rx);
        log_line("clock after arm %d bus %d gpu %d gpu_xbar %d MHz",
                 scePowerGetArmClockFrequency(), scePowerGetBusClockFrequency(),
                 scePowerGetGpuClockFrequency(), scePowerGetGpuXbarClockFrequency());
    }

    std::vector<std::string> names;
    try {
        names = read_package_list();
    } catch (const std::exception& e) {
        log_line("package list: out of memory or I/O error: %s", e.what());
        names = default_packages();
    }
    log_line("package list %llu entries", static_cast<unsigned long long>(names.size()));

    std::vector<std::string> levels(std::begin(kDefaultLevels), std::end(kDefaultLevels));
    for (const std::string& level : levels) {
        if (std::find(names.begin(), names.end(), level) == names.end())
            log_line("warning: level package %s is not in the package list", level.c_str());
    }

    // The run file: ticks, input schedule, optional pose interval and dt.
    amr::RunConfig run;
    std::string cfg_text;
    std::string run_mode;
    std::string run_autopilot;
    bool run_pad_record = false;
    bool run_profile = false;
    bool run_pmu = false;
    // Default 0.85 with the post grade (att12: 22.8 ms with the full grade vs 28.4 at
    // 1.0 with the per-fragment grade; the owner chose it on 2026-11-15).
    amr::vita::SceneAppOptions run_scene;
    float run_render_scale = 0.85f;
    float run_read_window_kib = 0.0f;
    amr::vita::GameAppOptions run_bisect;
    const bool have_run_config = read_text_file(kRunConfigPath, &cfg_text);
    if (have_run_config) {
        run_mode = take_run_mode(&cfg_text, &run_autopilot, &run_profile, &run_pmu, &run_pad_record,
                                 &run_render_scale, &run_read_window_kib, &run_bisect, &run_scene);
        std::string why;
        if (amr::parse_run_config(cfg_text, &run, &why))
            log_line("run config %s: ticks %d, dt %.6f, every %d, input %s, route %s, start %s",
                     kRunConfigPath, run.ticks, double(run.dt), run.every, run.input.c_str(),
                     run.route.c_str(), run.start.c_str());
        else
            log_line("run config %s: %s; using ticks %d, dt %.6f, input %s", kRunConfigPath,
                     why.c_str(), run.ticks, double(run.dt), run.input.c_str());
        if (!run_mode.empty()) log_line("run mode %s", run_mode.c_str());
    } else {
        log_line("run config %s missing; using ticks %d, dt %.6f, input %s", kRunConfigPath,
                 run.ticks, double(run.dt), run.input.c_str());
    }
    if (run.loader_cycles) {
        const std::string root = AMR_VITA_DATA_ROOT;
        std::string pack_id;
        read_text_file((root + "/pack-id").c_str(), &pack_id);
        while (!pack_id.empty() && (pack_id.back() == '\n' || pack_id.back() == '\r')) pack_id.pop_back();
        amr::package_body_pack_id(pack_id);
        amr::bundle_config({run.load_bundle, root + "/bundles", pack_id});
        bool ok = true;
        // Prime reusable library/allocator metadata once, then retain all 50
        // before/after rows: both newlib free bytes and kernel free blocks.
        for (int i = 0; i <= run.loader_cycles; ++i) {
            char label[64]; std::snprintf(label, sizeof label, "loader-cycle-%d-before", i);
            log_heap(label); log_kernel_memory(label);
            try {
                amr::AsyncPackageLoader package(root + "/packages", pack_id);
                auto p = package.take("Chapter1_W1_VoT_02");
                amr::AsyncLevelLoader level(root + "/collision/levels", root + "/packages",
                                           kCoalescedPath, pack_id,
                                           run.level_collision == 2 ? 3 : 1);
                auto c = level.take("Chapter1_W1_VoT_02");
                const bool package_ok = p.package && p.error.empty();
                const bool collision_ok = c.geometry && c.error.empty();
                log_line("loader workers %d package %s collision %s", i,
                         package_ok ? "PASS" : "FAIL", collision_ok ? "PASS" : "FAIL");
                ok = package_ok && collision_ok;
                log_line("loader cycle %d payload %s package_error %s collision_error %s", i,
                         ok ? "PASS" : "FAIL", p.error.c_str(), c.error.c_str());
            } catch (const std::exception& e) {
                ok = false; log_line("loader cycle %d FAIL %s", i, e.what());
            }
            for (const auto& note : amr::bundle_diagnostics()) log_line("%s", note.c_str());
            std::snprintf(label, sizeof label, "loader-cycle-%d-after", i);
            log_heap(label); log_kernel_memory(label);
            if (!ok) break;
        }
        log_line("loader lifecycle %s cycles %d plus priming 1", ok ? "PASS" : "FAIL", run.loader_cycles);
        std::fclose(g_log); g_log = nullptr; return ok ? 0 : 1;
    }
    if (!run.levels.empty()) {
        levels = run.levels;
        // Match the host --level semantics: only the explicit startup levels
        // are instantiated initially. Streaming reads other staged packages.
        names = default_packages();
        names.erase(std::remove_if(names.begin(), names.end(), [](const std::string& n) {
            return n.compare(0, 8, "Chapter1") == 0;
        }), names.end());
        names.insert(names.end(), levels.begin(), levels.end());
        for (const auto& level : levels) log_line("startup level %s", level.c_str());
    }
    // Package readahead geometry: 16 KiB by default, overridable per launch so
    // one console run can price a read against the bytes it saves.
    if (run_read_window_kib > 0.0f)
        amr::package_read_window(size_t(run_read_window_kib * 1024.0f));
    log_line("package read window %llu B, block %llu B%s",
             static_cast<unsigned long long>(amr::package_read_window_bytes()),
             static_cast<unsigned long long>(amr::package_read_block_bytes()),
             run_read_window_kib > 0.0f ? " (run.cfg read_window)" : " (default)");

    if (run_mode == "audio-test") {
        log_line("audio test: 1 kHz -12 dBFS stereo for 5.013 s; no world, assets or skin workers");
        const bool opened = amr::vita::audio_out_open(48000, audio_log, true);
        if (opened) sceKernelDelayThread(5200000);
        amr::vita::audio_out_close(nullptr);
        const bool ok = opened && amr::vita::audio_out_stats().output_errors == 0;
        std::fclose(g_log);
        g_log = nullptr;
        sceKernelExitProcess(ok ? 0 : 1);
    }

    std::vector<amr::InputRange> inputs;
    {
        std::string why;
        bool ok = false;
        try {
            ok = amr::parse_input_schedule(run.input, &inputs, &why);
        } catch (const std::exception& e) {
            why = e.what();
        }
        if (!ok) {
            log_line("run config input: %s; the run uses no input", why.c_str());
            inputs.clear();
        }
    }

    pipeline_alloc_guard = run_bisect.pipeline && run_mode == "game";
    profile_game_thread = sceKernelGetThreadId();
    if (pipeline_alloc_guard) {
        if (sceKernelCreateLwMutex(&pipeline_log_mutex, "amr_pipe_log", 0, 0, nullptr) < 0) {
            log_line("pipeline: log mutex unavailable");
            std::fclose(g_log); g_log = nullptr; return 1;
        }
        pipeline_log_lock_ready = true;
    }
    amr::perf::on = run_profile;
    amr::perf::exclusive_on = run.exclusive_profile;
    amr::perf::reset();
    if (run_profile) log_line("profile on");
    if (run.root_profile || run.exclusive_profile || run_profile) {
        // Use the timer behind the root and exclusive scopes. The fastest
        // batch limits the effect of interrupts and thread preemption.
        constexpr unsigned reads = 4096;
        constexpr unsigned batches = 5;
        uint64_t best = UINT64_MAX;
        for (unsigned batch = 0; batch < batches; ++batch) {
            const uint64_t start = amr::perf::bench_now();
            for (unsigned i = 1; i < reads; ++i) amr::perf::bench_now();
            best = std::min(best, amr::perf::bench_now() - start);
        }
        log_line("clock calibration sceKernelGetProcessTimeWide %u reads/batch %u batches best %.6f us/read",
                 reads, batches, best / (1000.0 * reads));
    }

    if (run_pmu) {
        log_line("pmu requested (world ticks only; ScePerf availability unqualified)");
        amr::perf::tick_probe = [](bool begin) {
            if (begin) tick_pmu.begin(log_line);
            else tick_pmu.end(log_line);
        };
    }

    const bool game_mode = run_mode == "game";
    VitaPlatform platform(game_mode, game_mode && !levels.empty() && levels.front() == "Chapter1_W1_P");

    // Audio: the converted waves live beside the packages. The output port is
    // optional (Vita3K or a console without a free port logs and continues).
    amr::AudioRuntimeOptions audio_opt;
    audio_opt.asset_dir = AMR_VITA_DATA_ROOT "/vita-audio";
    audio_opt.trace = run.audio_diagnostics;
    audio_opt.timing = run.audio_diagnostics;
    if (!run.audio_diagnostics) log_line("audio diagnostics off");
    audio_opt.threaded = run.audio_thread;
    audio_opt.capture = false;
    amr::audio_set_options(audio_opt);
    if ((run_mode != "scene" || !run_scene.qualification) && amr::vita::audio_out_open(48000, audio_log, false, run.audio_thread))
        amr::audio_set_output_sink(amr::vita::audio_out_push);

    if (run_mode == "game") {
        // Game mode (docs/VITA_RENDER.md): the same scenario startup and ticks,
        // driven by the pad, drawn with the level/character passes. autopilot
        // replays the run file's input schedule at the fixed dt so the final
        // pawn location can be compared with the headless run.
        const bool autopilot = !run_autopilot.empty() && run_autopilot != "0" &&
                               run_autopilot != "off" && run_autopilot != "no";
        amr::vita::GameAppOptions game_opt = run_bisect;
        game_opt.autopilot = autopilot;
        game_opt.pad_record = run_pad_record;
        game_opt.pace_autopilot = run_autopilot == "paced";
        game_opt.autoexit = file_present(kAutoExitPath);
        game_opt.render_scale = run_render_scale;
        if (run_render_scale != 1.0f)
            log_line("game: render_scale %.2f from %s (GPU A/B only; overlay stays full size)",
                     double(run_render_scale), kRunConfigPath);
        game_opt.scenario.package_dir = kPackageDir;
        if (!autopilot && !game_opt.pad_replay)
            game_opt.scenario.save_dir = AMR_VITA_DATA_ROOT "/saves";
        game_opt.scenario.packages = names;
        game_opt.scenario.levels = levels;
        game_opt.scenario.coalesced = kCoalescedPath;
        game_opt.scenario.start = run.start;
        if (autopilot) {
            game_opt.scenario.inputs = inputs;
            game_opt.scenario.route = run.route;
        } else if (!run.route.empty()) {
            log_line("game: route %s needs autopilot 1; ignored on the live pad",
                     run.route.c_str());
        }
        game_opt.scenario.ticks = run.ticks;
        game_opt.scenario.dt = run.dt;
        game_opt.scenario.every = run.every;
        game_opt.scenario.bit_dump = run.bit_dump;
        game_opt.scenario.pawn_bit_hash = run.pawn_bit_hash;
        game_opt.scenario.root_profile = run.root_profile;
        game_opt.scenario.startup_profile = run.startup_profile;
        game_opt.scenario.collision_cache_verify = run.collision_verify;
        game_opt.scenario.vm_fastpath = run.vm_fastpath;
        game_opt.scenario.touch_broadphase = run.touch_broadphase;
        game_opt.scenario.level_collision = run.level_collision;
        game_opt.scenario.collision_hash_pipeline = run.collision_hash_pipeline;
        game_opt.scenario.particle_cook = run.particle_cook;
        game_opt.scenario.particle_cook_in_bundles = run.particle_cook_in_bundles;
        game_opt.scenario.particle_life = run.particle_life;
        game_opt.scenario.particle_vis = run.particle_vis;
        game_opt.scenario.particle_blade_probe = run.particle_blade_probe;
        game_opt.scenario.particle_probe = run.particle_probe;
        game_opt.scenario.particle_vis_probe = run.particle_vis_probe;
        game_opt.scenario.collision_cooked_flags = run.collision_cooked_flags;
        game_opt.scenario.async_load = run.async_load;
        game_opt.scenario.begin_route = run.begin_route;
        game_opt.scenario.load_bundle = run.load_bundle;
        game_opt.scenario.stream_probe = run.stream_probe;
        game_opt.scenario.stream_request = run.stream_request;
        game_opt.scenario.max_errors = 40;
        game_opt.scenario.audio_finished = log_audio_summary;
        game_opt.scenario.stream_packages = true;
        game_opt.scenario.release_packages = true;
        game_opt.scenario.continue_on_package_error = true;
        game_opt.scenario.memory_report = run.memory_report ||
            (run.startup_profile && platform.file_exists(AMR_VITA_DATA_ROOT "/memory"));
        log_line("game mode: autopilot %s, ticks %d, dt %.6f, input %s, route %s, start %s",
                 game_opt.pace_autopilot ? "paced" : autopilot ? "yes" : "no", run.ticks, double(run.dt), run.input.c_str(),
                 run.route.c_str(), run.start.c_str());
        amr::vita::GameAppStats game_stats;
        int game_rc = 1;
        heap_probe_mode = heap_probe_requested;
        try {
            game_rc = amr::vita::run_game_app(platform, game_opt, scene_log, &game_stats);
        } catch (const std::bad_alloc&) {
            log_line("game: out of memory");
        } catch (const std::exception& e) {
            log_line("game: exception %s", e.what());
        }
        heap_probe_mode = 0;
        if (heap_probe_requested)
            log_line("heap high_water_cpp_alloc_bytes %u arena %u probe_mode %u cpp_alloc_failures %u",
                     heap_probe_peak.load(), heap_probe_arena.load(), heap_probe_requested,
                     heap_probe_failures.load());
        platform.finish_preload();
        log_heap("after_game");
        log_kernel_memory("after_game");
        log_line("game result %s (exit %d), frames %d, %.1f fps, pose frames animtree %d van %d",
                 game_rc == 0 ? "ok" : "failed", game_rc, game_stats.frames, game_stats.fps,
                 game_stats.pose_animtree_frames, game_stats.pose_van_frames);
        if (game_stats.have_pawn)
            log_line("game pawn final location (%.2f, %.2f, %.2f) rotation (%d, %d, %d)",
                     game_stats.pawn_location.x, game_stats.pawn_location.y,
                     game_stats.pawn_location.z, game_stats.pawn_rotation.pitch,
                     game_stats.pawn_rotation.yaw, game_stats.pawn_rotation.roll);
        log_perf_report();
        amr::audio_shutdown_output();
        amr::vita::audio_out_close(nullptr);
        log_audio_out_summary();
        if (game_opt.autoexit)
            log_line("autoexit file present, exiting without START");
        std::fclose(g_log);
        g_log = nullptr;
        if (pipeline_log_lock_ready) {
            sceKernelDeleteLwMutex(&pipeline_log_mutex); pipeline_log_lock_ready = false;
        }
        sceKernelExitProcess(game_rc == 0 ? 0 : 1);
    }

    if (run_mode == "scene") {
        amr::vita::SceneAppOptions scene_opt = run_scene;
        if (scene_opt.qualification) {
            scene_opt.render_scale = run_render_scale;
            scene_opt.grade_mode = run_bisect.grade_mode;
            scene_opt.display_gamma = run_bisect.display_gamma;
            scene_opt.post_impl = run_bisect.post_impl;
            scene_opt.spatial_cull = run_bisect.scene_cull;
        }
        scene_opt.vsync = run_bisect.vsync;
        scene_opt.display_buffers = run_bisect.display_buffers;
        scene_opt.presentation = run_bisect.presentation;
        scene_opt.hsr_opaque = run_bisect.hsr_opaque;
        scene_opt.lightmap_format = run_bisect.lightmap_format;
        scene_opt.lod = run_bisect.lod;
        scene_opt.autoexit = file_present(kAutoExitPath);
        log_line("scene mode: scene %s, textures %s, shaders %s, autoexit %s",
                 scene_opt.scene_path.c_str(), scene_opt.texture_dir.c_str(),
                 scene_opt.shader_dir.c_str(), scene_opt.autoexit ? "yes" : "no");
        amr::vita::SceneAppStats scene_stats;
        int scene_rc = 1;
        try {
            scene_rc = amr::vita::run_scene_app(scene_opt, scene_log, &scene_stats);
        } catch (const std::bad_alloc&) {
            log_line("scene: out of memory");
        } catch (const std::exception& e) {
            log_line("scene: exception %s", e.what());
        }
        log_heap("after_scene");
        log_line("scene result %s (exit %d), frames %d, %.1f fps", scene_rc == 0 ? "ok" : "failed",
                 scene_rc, scene_stats.frames, scene_stats.fps);
        std::fclose(g_log);
        g_log = nullptr;
        sceKernelExitProcess(scene_rc == 0 ? 0 : 1);
    }
    if (!run_mode.empty() && run_mode != "headless")
        log_line("run mode %s is not known; running the headless world", run_mode.c_str());

    amr::ScenarioOptions opt;
    opt.package_dir = kPackageDir;
    opt.packages = names;
    opt.levels = levels;
    opt.coalesced = kCoalescedPath;
    opt.inputs = inputs;
    opt.route = run.route;
    opt.start = run.start;
    opt.ticks = run.ticks;
    opt.dt = run.dt;
    opt.every = run.every;
    opt.kismet_trace = run_bisect.scenario.kismet_trace;
    opt.bit_dump = run.bit_dump;
    opt.pawn_bit_hash = run.pawn_bit_hash;
    opt.root_profile = run.root_profile;
    opt.startup_profile = run.startup_profile;
    opt.collision_cache_verify = run.collision_verify;
    opt.vm_fastpath = run.vm_fastpath;
    opt.touch_broadphase = run.touch_broadphase;
    opt.level_collision = run.level_collision;
    opt.collision_hash_pipeline = run.collision_hash_pipeline;
    opt.particle_cook = run.particle_cook;
    opt.particle_cook_in_bundles = run.particle_cook_in_bundles;
    opt.particle_life = run.particle_life;
    opt.collision_cooked_flags = run.collision_cooked_flags;
    opt.async_load = run.async_load;
    opt.begin_route = run.begin_route;
    opt.load_bundle = run.load_bundle;
    opt.stream_probe = run.stream_probe;
    opt.stream_request = run.stream_request;
    opt.max_errors = 40;
    opt.audio_finished = log_audio_summary;
    opt.stream_packages = true;
    opt.release_packages = true;
    opt.continue_on_package_error = true;
    // The category report is opt-in on the console and in the media folder:
    // creating ux0:data/amr/memory adds the resident-byte lines to the log.
    opt.memory_report = run.memory_report || platform.file_exists(AMR_VITA_DATA_ROOT "/memory");

    heap_probe_mode = heap_probe_requested;
    heap_probe_peak = 0;
    amr::ScenarioStats st;
    int rc = 0;
    try {
        rc = amr::run_scenario(platform, opt, &st);
    } catch (const std::bad_alloc&) {
        log_line("scenario: out of memory");
        rc = 1;
    } catch (const std::exception& e) {
        log_line("scenario: exception %s", e.what());
        rc = 1;
    }

    log_heap("after_run");
    if (heap_probe_mode) log_line("heap high_water_cpp_alloc_bytes %u", heap_probe_peak.load());
    heap_probe_mode = 0;
    for (const std::string& line : st.memory_after_startup) log_line("%s", line.c_str());
    for (const std::string& line : st.memory_end) log_line("%s", line.c_str());
    log_line("scenario result %s (exit %d)%s%s", rc == 0 ? "ok" : "failed", rc,
             st.error.empty() ? "" : ": ", st.error.c_str());
    log_line("counts: packages %d loaded %d failed; objects %d; exports %d imports %d "
             "unresolved %d synthesized %d",
             st.packages_loaded, st.packages_failed, st.linked_objects, st.exports, st.imports,
             st.imports_unresolved, st.imports_synthesized);
    log_line("fields %d parsed %d failed; bytecode %d structs %d exact %d failed", st.fields_parsed,
             st.fields_failed, st.scripts, st.scripts_ok, st.scripts_failed);
    log_line("instances %d (%d cdos, %d archetypes, %d struct defaults); tags %d parsed %d failed",
             st.instance_objects, st.instance_cdos, st.instance_archetypes,
             st.instance_struct_defaults, st.tags_parsed, st.tags_failed);
    log_line("config %d files %d sections %d keys; applied %d inherited %d", st.config_files,
             st.config_sections, st.config_keys, st.config_applied, st.config_inherited);
    log_line("package disk: %llu B in %llu reads (readahead included)",
             static_cast<unsigned long long>(amr::package_disk_bytes()),
             static_cast<unsigned long long>(amr::package_disk_reads()));
    log_line("package reads: files %llu B, read %llu B (summary+tables %llu B, bodies %llu B)",
             st.package_file_bytes, st.package_bytes_read, st.package_table_bytes,
             st.package_bytes_read - st.package_table_bytes);
    log_line("streaming %d levels (%d initial) %d loaded %d failed; %d requests %d events "
             "%d actors added %d objects",
             st.stream_levels, st.stream_initial, st.stream_loaded, st.stream_failed,
             st.stream_requests, st.stream_events, st.stream_actors_added, st.stream_objects);
    log_line("streaming reads: %llu B read of %llu B, export bodies %llu B; tags %d parsed "
             "%d failed",
             static_cast<unsigned long long>(st.stream_bytes_read),
             static_cast<unsigned long long>(st.stream_file_bytes),
             static_cast<unsigned long long>(st.stream_export_bytes), st.stream_tags_parsed,
             st.stream_tags_failed);
    log_line("export bodies resident %llu B of %llu B; exports opened %llu of %llu",
             st.bodies_resident, st.export_bytes_total, st.exports_opened, st.exports_total);
    log_line("body blob: %llu/%llu packages, %llu B stored of %llu B, %llu bodies %llu B served; "
             "%llu B resident",
             st.body_blob_used, st.body_blob_packages, st.body_blob_stored, st.body_blob_raw,
             st.body_blob_bodies, st.body_blob_body_bytes, st.body_blob_resident);
    {
        std::vector<double> sorted = st.tick_ms;
        std::sort(sorted.begin(), sorted.end());
        if (!sorted.empty()) {
            const double median = sorted[sorted.size() / 2];
            size_t p99i = size_t(std::ceil(0.99 * double(sorted.size())));
            if (p99i == 0) p99i = 1;
            if (p99i > sorted.size()) p99i = sorted.size();
            log_line("tick ms min %.3f median %.3f p99 %.3f max %.3f", sorted.front(), median,
                     sorted[p99i - 1], sorted.back());
        }
    }
    log_line("tick steps total %llu, per tick %llu", st.steps_ticks,
             static_cast<unsigned long long>(
                 st.ticks_done ? st.steps_ticks / uint64_t(st.ticks_done) : 0));
    if (st.have_pawn)
        log_line("pawn final location (%.2f, %.2f, %.2f) rotation (%d, %d, %d) speed %.2f, "
                 "ground speed %.2f",
                 st.pawn_location.x, st.pawn_location.y, st.pawn_location.z, st.pawn_rotation.pitch,
                 st.pawn_rotation.yaw, st.pawn_rotation.roll, double(st.pawn_speed),
                 double(st.pawn_ground_speed));
    log_line("vm calls %llu native calls %llu max depth %d", st.vm_calls, st.native_calls,
             st.max_depth);
    log_perf_report();
    if (rc != 0) log_line("script error groups 0");

    log_kernel_memory("after");
    log_heap("after");
    amr::audio_shutdown_output();
    amr::vita::audio_out_close(nullptr);
    log_audio_out_summary();
    wait_for_start();
    std::fclose(g_log);
    g_log = nullptr;
    sceKernelExitProcess(rc == 0 ? 0 : 1);
    return rc == 0 ? 0 : 1;
}
