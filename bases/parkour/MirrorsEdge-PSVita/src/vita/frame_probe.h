// One fixed record per presented frame, kept in memory reserved at boot.
// Nothing is formatted or written while the game plays: the records go to a
// file when the pause menu opens and when a scene ends.
// tools/frame_probe.py reads the file.
#pragma once
#include "core/frame_timers.h"
#include <cstdint>
#include <string>
#include <vector>
namespace amr { namespace vita {

struct FrameRecord {
    uint64_t start;      // process time, microseconds; the durations below too
    uint32_t interval;   // until the next frame starts, 0 for the last of a scene
    uint32_t tick, join, snapshot;                       // game thread
    uint32_t world, anim, script, collision, kismet, audio;  // inside tick
    uint32_t skin, prepare, wait, draw;                  // render thread
    uint32_t gpu_vertex, gpu_fragment;                   // submission to completion
    float x, y, z;                                       // pawn
    uint32_t triangles;
    uint16_t draws, flags;
    uint32_t frame;      // in this scene, from 1
    uint32_t bindings, player, guards, props, weapons, hud, logging;
    uint32_t skinned_vertices;  // excludes uploads of cached poses
    perf::FrameTimers timers;
    // Game thread, in units of 2 us: each phase without the ones inside it, in
    // the order of perf::RootPhase. They add up to the whole of the zones.
    static constexpr int kPhases = 24;
    uint16_t own[kPhases];
    // Particles, on the render thread: time to move them and to build the sprites, sprites, hundredths of a screen covered.
    uint32_t particles;
    uint16_t sprites, covered;
};
static_assert(perf::RootCount <= FrameRecord::kPhases, "widen the record and its version");
static_assert(sizeof(FrameRecord) == 224, "tools/frame_probe.py reads this layout");

class FrameProbe {
public:
    // The high byte of flags holds the number of NPC bodies drawn.
    enum Flags : uint16_t { Paused = 1, Replay = 2, BoundMiss = 4, NoParticles = 8,
                            NewColours = 16, NewLightTable = 32, GpuWait = 64 };
    static constexpr unsigned kBodyShift = 8;
    static constexpr size_t kFrames = 25480;  // 14 minutes at 30 FPS, 5.25 MiB

    void reserve(size_t frames) { records_.assign(frames, FrameRecord{}); }
    bool on() const { return !records_.empty(); }
    // Null when the probe is off. The oldest record goes first when full.
    FrameRecord* begin() { return on() ? &(slot(count_++) = FrameRecord{}) : nullptr; }
    FrameRecord* at(uint64_t index) {
        return on() && index < count_ && count_ - index <= records_.size() ? &slot(index) : nullptr;
    }
    uint64_t count() const { return count_; }
    // Append the records before `end` that are not in the file yet.
    bool write(const std::string& path, const std::string& scene, const std::string& checkpoint, uint64_t end);

private:
    FrameRecord& slot(uint64_t index) { return records_[size_t(index % records_.size())]; }
    std::vector<FrameRecord> records_;
    uint64_t count_ = 0, written_ = 0;
};
} }
