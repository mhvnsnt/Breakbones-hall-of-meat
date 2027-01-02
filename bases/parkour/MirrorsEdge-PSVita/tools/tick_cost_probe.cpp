// Host-only deterministic C++ allocation counts and optional allocation stacks.
// No cache/PMU claim: counts are direct; timings are host wall time. Link with
// amr_core; --stacks perturbs time and must not be used for timing comparisons.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <dlfcn.h>
#include <execinfo.h>
#include <cxxabi.h>
#include "core/audio_runtime.h"
#include "core/package.h"
#include "core/perf.h"
#include "core/scenario.h"

namespace {
bool counting = false, stacks = false, in_hook = false;
uint64_t calls = 0, bytes = 0, dropped = 0;
struct Site { void* pc[8]{}; int depth = 0; uint64_t calls = 0, bytes = 0; };
Site sites[4096];
void note(size_t n) {
    if (!counting || in_hook) return;
    ++calls; bytes += n;
    if (amr::perf::on) { ++amr::perf::alloc_calls; amr::perf::alloc_bytes += n; }
    if (!stacks) return;
    in_hook = true;
    void* pc[10]{};
    const int depth = backtrace(pc, 10);
    size_t hash = 0;
    for (int i = 2; i < depth; ++i) hash = hash * 31 + uintptr_t(pc[i]);
    for (size_t i = 0; i < 4096; ++i) {
        Site& s = sites[(hash + i) & 4095];
        if (!s.calls || (s.depth == depth - 2 && !std::memcmp(s.pc, pc + 2, size_t(depth - 2) * sizeof(void*)))) {
            s.depth = depth - 2;
            std::memcpy(s.pc, pc + 2, size_t(s.depth) * sizeof(void*));
            ++s.calls; s.bytes += n; in_hook = false; return;
        }
    }
    ++dropped;
    in_hook = false;
}
class Host : public amr::ScenarioHost {
public:
    double now_ms() override {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    std::unique_ptr<amr::Package> load_package(const std::string& p, bool stream, std::string* e) override {
        return stream ? amr::Package::load_file(p, amr::Package::Mode::kStream, e) : amr::Package::load_file(p, e);
    }
    bool file_exists(const std::string& p) override {
        FILE* f = std::fopen(p.c_str(), "rb");
        if (!f) return false;
        std::fclose(f); return true;
    }
    void log(const std::string&) override {}
    void error(const std::string& e) override { std::fprintf(stderr, "%s\n", e.c_str()); }
};
}
void* operator new(size_t n) {
    note(n);
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[](size_t n) { return ::operator new(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }
void operator delete[](void* p, size_t) noexcept { std::free(p); }

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: tick_cost_probe PACKAGES [--ticks N] [--level P]... [--start MODE] [--route R] [--coalesced FILE] [--stacks] [--profile]\n");
        return 2;
    }
    amr::ScenarioOptions opt;
    opt.package_dir = argv[1];
    bool profile = false;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--stacks") stacks = true;
        else if (a == "--profile") profile = true;
        else if (i + 1 < argc && a == "--ticks") opt.ticks = std::atoi(argv[++i]);
        else if (i + 1 < argc && a == "--level") opt.levels.push_back(argv[++i]);
        else if (i + 1 < argc && a == "--start") opt.start = argv[++i];
        else if (i + 1 < argc && a == "--route") opt.route = argv[++i];
        else if (i + 1 < argc && a == "--coalesced") opt.coalesced = argv[++i];
        else { std::fprintf(stderr, "unknown/incomplete option: %s\n", a.c_str()); return 2; }
    }
    amr::audio_set_options(amr::AudioRuntimeOptions{}); // Same no-audio work as AV's W1 probe.
    opt.frames.begin = [&](const amr::ScenarioFrame& f, float*) {
        if (!f.frame) amr::perf::reset();
        amr::perf::on = profile;
        counting = true; return true;
    };
    opt.frames.end = [](const amr::ScenarioFrame&, double) {
        counting = false; amr::perf::on = false; return true;
    };
    Host host;
    amr::ScenarioStats st;
    const int rc = amr::run_scenario(host, opt, &st);
    counting = false; amr::perf::on = false;
    auto t = st.tick_ms;
    std::sort(t.begin(), t.end());
    auto q = [&](double x) { return t.empty() ? 0. : t[size_t(x * double(t.size() - 1) + .5)]; };
    std::printf("ticks %d steps %llu alloc %llu bytes %llu dropped %llu median %.6f p95 %.6f p99 %.6f max %.6f ms\n",
        st.ticks_done, (unsigned long long)st.steps_ticks,
        (unsigned long long)calls, (unsigned long long)bytes, (unsigned long long)dropped,
        q(.5), q(.95), q(.99), q(1.));
    for (int i = 0; profile && i < amr::perf::kCategoryCount; ++i) {
        auto& r = amr::perf::rows[i];
        std::printf("category %s calls %llu us %llu\n", amr::perf::name(amr::perf::Category(i)),
                    (unsigned long long)r.calls, (unsigned long long)r.us);
    }
    if (profile) std::printf("world tick allocations %llu bytes %llu\n",
        (unsigned long long)amr::perf::tick_alloc_calls, (unsigned long long)amr::perf::tick_alloc_bytes);
    std::sort(std::begin(sites), std::end(sites), [](const Site& a, const Site& b) { return a.calls > b.calls; });
    for (int i = 0; stacks && i < 25 && sites[i].calls; ++i) {
        const Site& s = sites[i];
        std::printf("allocation site calls %llu bytes %llu\n", (unsigned long long)s.calls, (unsigned long long)s.bytes);
        for (int j = 0; j < s.depth; ++j) {
            Dl_info d{};
            dladdr(s.pc[j], &d);
            int result = 0;
            char* demangled = d.dli_sname ? abi::__cxa_demangle(d.dli_sname, nullptr, nullptr, &result) : nullptr;
            std::printf("  %s + %llu\n", demangled ? demangled : (d.dli_sname ? d.dli_sname : "?"),
                (unsigned long long)(uintptr_t(s.pc[j]) - uintptr_t(d.dli_saddr)));
            std::free(demangled);
        }
    }
    return rc;
}
