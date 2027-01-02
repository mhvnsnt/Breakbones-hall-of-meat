// gpu_measure.flag: when the CPU saw the end of the vertex and of the fragment work of each scene of a frame. For
// measuring only, a play with it says nothing of the frame rate. tools/gpu_scenes.py reads the file.
#pragma once
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>
namespace amr { namespace vita {

// A scene keeps its number for ever: a new one goes to the end. They are drawn in this order, but for Empty,
// Last, Fog and Flash, which follow the light, and Small, Mirror and Smoke, which come before the world.
// A refracted world splits into Opaque, Distortion and World. LightUber240 replaces light passes.
struct GpuScene {
    enum Id : uint8_t { World, Haze, Glare, GlareAcross, GlareDown, CheapHaze, CheapGlow, CheapBlur, CheapJoin,
                        Lens, LensAcross, LensDown, CheapLens, CheapLensBlur, CheapLensJoin, TaserField, Last, Empty, Fog, Flash, Small, Mirror, Smoke, LightUber240, Opaque, Distortion, Count };
    static const char* name(int id);
};

// Times in microseconds since `begin`, in the order of `scene`.
struct GpuFrame {
    // The most scenes in a frame: small, mirror, smoke, world, haze, 3 glare, fog, flash, 4 lens, empty, last. More need a wider `waited`.
    static constexpr int kMost = 16;
    // Reflections replace shaders within a draw. The planar mirror may draw a second view.
    // Reserve world, last, up to four hit scenes, and either glow/blur/uber or up to
    // six separate light scenes (haze, three glow steps, fog, flash).
    static constexpr int world_budget(bool small, bool mirror, bool smoke, bool empty, bool uber) {
        return 2 + 4 + (uber ? 3 : 6) + int(small) + int(mirror) + int(smoke) + int(empty);
    }
    uint64_t begin;                   // process time
    uint32_t frame;                   // number of the FrameRecord
    uint32_t made;                    // bit i: scene i was drawn
    uint32_t submit[kMost], vertex[kMost], fragment[kMost];
    uint32_t waited;                  // bit k, and bit 16 + k: the vertex, the fragment end of the k-th scene was not there yet
                                      // when the watcher came for it. Without the bit the time is only an upper limit.
    uint8_t scene[kMost], scenes;

    bool full() const { return scenes >= kMost; }
    // True: the watcher has no more scenes to wait for, as this was the last one of the frame or the last with room.
    // A scene after that leaves only its bit in `made`.
    bool add(GpuScene::Id id, uint32_t at, bool last) {
        made |= 1u << id;
        if (full()) return true;
        submit[scenes] = at;
        scene[scenes++] = id;
        return last || full();
    }
};
static_assert(sizeof(GpuFrame) == 232, "tools/gpu_scenes.py reads this layout");

// Reserved at boot. One thread adds, another may write the file meanwhile.
class GpuFrames {
public:
    static constexpr size_t kFrames = 14400;  // 8 minutes at 30 FPS, 3.2 MiB
    void reserve(size_t frames) { records_.assign(frames, GpuFrame{}); }
    bool on() const { return !records_.empty(); }
    void add(const GpuFrame& f) {
        const auto n = count_.load(std::memory_order_relaxed);
        records_[size_t(n % records_.size())] = f;
        count_.store(n + 1, std::memory_order_release);
    }
    uint64_t count() const { return count_.load(std::memory_order_acquire); }
    uint64_t lost() const { return lost_; }
    // Appends the records that are not in the file yet.
    bool write(const std::string& path, const std::string& scene, const std::string& checkpoint);

private:
    std::vector<GpuFrame> records_;
    std::atomic<uint64_t> count_{0};
    uint64_t written_ = 0, lost_ = 0;
};

// The CPU holds 30 frames a second when nobody waits for the screen: the game takes its step from the clock.
struct GpuPace {
    static constexpr uint64_t kFrame = 33370;
    uint64_t last = 0;
    // How long to wait before a frame. A late one starts at once, and nothing is caught up.
    uint64_t wait(uint64_t now) {
        const uint64_t due = last + kFrame;
        const bool early = last && now < due;
        last = early ? due : now;
        return early ? due - now : 0;
    }
};
} }
