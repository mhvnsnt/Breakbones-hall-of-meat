// Trial program only: where the time goes in the tick that makes a man, one
// row for each. The rows wait in memory and the program logs them when it
// writes its frame records. In the normal program all of this is empty.
#pragma once

#include "collision_revision.h"
#if ME_TRIAL
#include <array>
#include <cstddef>
#include <cstdio>
#include <cstdint>

#include "host_checks.h"
#include "names.h"
#include "perf.h"
#endif

namespace amr::perf {

enum class SpawnTime {
    Copy,   // of an animation tree template
    Build,  // of the animation tree, with its copy
};

#if ME_TRIAL

struct SpawnRow {
    uint32_t tick = 0;
    Name pawn{};
    bool recycled = false;
    // Nanoseconds. Scripts are those of the spawn, of Possess and of
    // SetChaseAI, without the natives that have a phase of their own.
    uint64_t whole = 0, copy = 0, build = 0, script = 0;
};
struct SpawnRows {
    std::array<SpawnRow, 128> rows{};
    size_t used = 0, lost = 0;
    SpawnRow* open = nullptr;
    bool building = false;
};
inline SpawnRows spawn_rows;  // of the thread that ticks the world

// The clock of the phases: a host tool can count instructions with it.
inline uint64_t spawn_clock() {
#if ME_HOST_CHECKS
    if (root_clock) return root_clock();
#endif
    return bench_now();
}

class SpawnPart {
public:
    explicit SpawnPart(SpawnTime part) : row_(spawn_rows.open), part_(part) {
        if (part == SpawnTime::Build && row_) {
            if (spawn_rows.building) row_ = nullptr;
            spawn_rows.building = true;
        }
        if (row_) start_ = spawn_clock();
    }
    ~SpawnPart() {
        if (!row_) return;
        const uint64_t cost = spawn_clock() - start_;
        if (part_ == SpawnTime::Copy) {
            row_->copy += cost;
            return;
        }
        spawn_rows.building = false;
        row_->build += cost;
        // A native that builds the tree has no phase: its caller has the time.
        if (root_tick && (root_tick->active & 1u << RootScript)) row_->script -= cost;
    }
    SpawnPart(const SpawnPart&) = delete;
    SpawnPart& operator=(const SpawnPart&) = delete;

private:
    SpawnRow* row_;
    SpawnTime part_;
    uint64_t start_ = 0;
};

class SpawnWhole {
public:
    explicit SpawnWhole(int tick) : outer_(spawn_rows.open), start_(spawn_clock()) {
        row_.tick = uint32_t(tick);
        row_.script = uint64_t(0) - scripts();
        spawn_rows.open = &row_;
    }
    ~SpawnWhole() {
        spawn_rows.open = outer_;
        if (!made_) return;
        row_.whole = spawn_clock() - start_;
        row_.script += scripts();
        if (spawn_rows.used < spawn_rows.rows.size()) spawn_rows.rows[spawn_rows.used++] = row_;
        else ++spawn_rows.lost;
    }
    void made(Name pawn, bool recycled) { made_ = true, row_.pawn = pawn, row_.recycled = recycled; }
    SpawnWhole(const SpawnWhole&) = delete;
    SpawnWhole& operator=(const SpawnWhole&) = delete;

private:
    static uint64_t scripts() { return root_tick ? root_tick->own[RootScript] : 0; }
    SpawnRow row_;
    SpawnRow* outer_;
    uint64_t start_;
    bool made_ = false;
};

// Gives each row to `line` as text, and forgets it.
template<class Line>
void spawn_lines(const Line& line) {
    char text[200];
    const auto ms = [](uint64_t ns) { return double(ns) / 1e6; };
    for (size_t i = 0; i < spawn_rows.used; ++i) {
        const auto& r = spawn_rows.rows[i];
        std::snprintf(text, sizeof text,
                      "spawn_cost tick=%u pawn=%.60s recycled=%d whole_ms=%.3f tree_copy_ms=%.3f tree_setup_ms=%.3f "
                      "scripts_ms=%.3f",
                      unsigned(r.tick), names().str(r.pawn).c_str(), int(r.recycled), ms(r.whole), ms(r.copy),
                      ms(r.build - r.copy), ms(r.script));
        line(text);
    }
    if (spawn_rows.lost) {
        std::snprintf(text, sizeof text, "spawn_cost lost=%u", unsigned(spawn_rows.lost));
        line(text);
    }
    spawn_rows.used = spawn_rows.lost = 0;
}

#else

struct SpawnPart {
    explicit SpawnPart(SpawnTime) {}
};
struct SpawnWhole {
    explicit SpawnWhole(int) {}
    template<class Pawn>
    void made(Pawn, bool) {}
};
template<class Line>
void spawn_lines(const Line&) {}

#endif

}  // namespace amr::perf
