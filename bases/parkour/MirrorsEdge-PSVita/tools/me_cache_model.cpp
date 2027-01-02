#include "me_cache_model.h"
#include "core/perf.h"
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <stdexcept>
#include <vector>

#ifndef ME_CACHE_MODEL
namespace cache_model {
bool built() { return false; }
void begin() {}
void end() {}
void part(int) {}
Count part_total(int) { return {}; }
void save(const std::string&, int) {}
}
#else
#include <mach-o/dyld.h>

namespace {
// Cortex-A9: 32 KB, 4 ways, 32-byte lines. The shared second level has 2 MB.
// ME_CACHE_L2_KB tries the part that the other cores leave.
struct Level {
    uint32_t sets = 0, ways = 0;
    std::vector<uint64_t> tags;  // newest first in each set
    void shape(uint32_t bytes, uint32_t w) {
        ways = w;
        sets = bytes / 32 / w;
        tags.assign(size_t(sets) * w, ~0ull);
    }
    bool hit(uint64_t line) {
        uint64_t* set = tags.data() + (line % sets) * ways;
        uint32_t i = 0;
        while (i + 1 < ways && set[i] != line) ++i;
        const bool found = set[i] == line;
        for (; i; --i) set[i] = set[i - 1];
        set[0] = line;
        return found;
    }
};
// The open phase that started last, as in RootTick::own. The last slot is outside them all.
constexpr int kFirstPart = amr::perf::RootCount + 1, kSlots = kFirstPart + 6;
const char* const kNames[kSlots] = {"world", "script", "audio", "anim", "collision", "kismet", "particle", "ui",
                                    "fight", "streaming", "pawn", "move", "special", "sight", "focus", "aim",
                                    "state", "player", "manager", "pose", "outside",
                                    "bound", "full", "p.body", "guards", "props", "weapons"};
struct Site {
    uint64_t pc = 0;
    // [phase][accesses, L1 misses, L2 misses, lines that the phase had not touched in this tick]
    std::array<std::array<uint32_t, 4>, kSlots> count{};
};
struct Model {
    Level l1, l2;
    std::vector<Site> sites = std::vector<Site>(1u << 18);
    std::vector<uint32_t> seen[kSlots];  // the tick that touched a line last, by hash
    uint32_t tick = 0;
    uint64_t distinct[kSlots]{};
    uint64_t l1_miss[kSlots]{}, l2_miss[kSlots]{};
    int open[32], depth = 0;
};
Model* model = nullptr;
thread_local bool active = false;

void touch(uintptr_t address, unsigned size, uint64_t pc) {
    Model& m = *model;
    const int slot = m.depth ? m.open[m.depth - 1] : kFirstPart - 1;
    Site* site = &m.sites[(pc * 0x9e3779b97f4a7c15ull) >> 46];
    while (site->pc != pc) {
        if (!site->pc) { site->pc = pc; break; }
        if (++site == m.sites.data() + m.sites.size()) site = m.sites.data();
    }
    auto& count = site->count[size_t(slot)];
    auto& seen = m.seen[slot];
    for (uint64_t line = address >> 5; line <= (address + size - 1) >> 5; ++line) {
        ++count[0];
        auto& mark = seen[(line * 0x9e3779b97f4a7c15ull) >> 44];
        if (mark != m.tick) { mark = m.tick; ++m.distinct[slot]; ++count[3]; }
        if (m.l1.hit(line)) continue;
        ++count[1];
        ++m.l1_miss[slot];
        if (!m.l2.hit(line)) { ++count[2]; ++m.l2_miss[slot]; }
    }
}
}

#define SITE (uint64_t(uintptr_t(__builtin_return_address(0)) & 0x7fffffffffffull) - 4)
#define CALLBACKS(kind, bytes) \
    extern "C" void __sanitizer_cov_##kind##bytes(void* p) { \
        if (active) touch(uintptr_t(p), bytes, SITE); \
    }
CALLBACKS(load, 1) CALLBACKS(load, 2) CALLBACKS(load, 4) CALLBACKS(load, 8) CALLBACKS(load, 16)
CALLBACKS(store, 1) CALLBACKS(store, 2) CALLBACKS(store, 4) CALLBACKS(store, 8) CALLBACKS(store, 16)
extern "C" void __sanitizer_cov_8bit_counters_init(char*, char*) {}

namespace cache_model {
bool built() { return true; }
void begin() {
    if (!model) {
        model = new Model;
        for (auto& seen : model->seen) seen.resize(1u << 20);
        const char* kb = std::getenv("ME_CACHE_L2_KB");
        model->l1.shape(32 * 1024, 4);
        model->l2.shape((kb ? unsigned(std::atoi(kb)) : 2048u) * 1024, 8);
    }
    ++model->tick;
    model->depth = 0;
    amr::perf::root_border = [](int phase, bool enter) {
        if (enter) model->open[model->depth++] = phase;
        else --model->depth;
    };
    active = true;
}
void end() {
    active = false;
    amr::perf::root_border = nullptr;
}
void part(int index) {
    if (!model) return;
    model->open[0] = kFirstPart + index;
    model->depth = 1;
    active = true;
}
Count part_total(int index) {
    if (!model) return {};
    const size_t slot = size_t(kFirstPart + index);
    return {model->distinct[slot], model->l1_miss[slot], model->l2_miss[slot]};
}
void save(const std::string& path, int ticks) {
    if (!model) return;
    std::unique_ptr<FILE, decltype(&std::fclose)> out(std::fopen(path.c_str(), "w"), std::fclose);
    if (!out) throw std::runtime_error("cannot open " + path);
    std::fprintf(out.get(), "slide\t%lx\t%d\n", static_cast<unsigned long>(_dyld_get_image_vmaddr_slide(0)), ticks);
    for (const auto& s : model->sites)
        for (int i = 0; s.pc && i < kSlots; ++i)
            if (const auto& c = s.count[size_t(i)]; c[0])
                std::fprintf(out.get(), "%llx\t%s\t%u\t%u\t%u\t%u\n", static_cast<unsigned long long>(s.pc), kNames[i],
                             c[0], c[1], c[2], c[3]);
}
}
#endif
