#pragma once

#include "vita/scene_lod.h"
#include <chrono>
#include <exception>
#include <utility>

namespace amr::vita {

// One live transition, with immutable staged files. Only the worker touches
// the pair until its owner joins. Never publish a partial scene or let the
// live sidecar checks substitute for qualification's full verification.
class ScenePrefetch {
    // Scene storage uses reserved newlib heap. Allow the texture stream's
    // 8 MiB system reserve plus margin for the 256 KiB worker stack.
    static constexpr uint64_t live_user_min = 10ull * 1024 * 1024;
public:
    static bool fits_live(uint64_t heap_free, uint64_t user_free, uint64_t vsc, uint64_t vsl) {
        return user_free >= live_user_min && fits(heap_free, vsc, vsl);
    }

    // The Pt1 renderer can leave space for the scene alone. Recheck the
    // sidecar independently after the ordered Pt1 unload frees storage.
    static bool fits_stage(uint64_t heap_free, uint64_t user_free, uint64_t bytes, bool lod) {
        constexpr uint64_t mib = 1024 * 1024;
        return user_free >= live_user_min && bytes && bytes <= (lod ? 24 : 32) * mib &&
               heap_free >= bytes + 48 * mib;
    }

    static bool fits_startup(uint64_t heap_free, uint64_t user_free, uint64_t vsc, uint64_t vsl) {
        constexpr uint64_t mib = 1024 * 1024;
        // The larger Edge_p pair is only eligible before renderer allocation.
        return user_free >= 36 * mib && vsc && vsl && vsc <= 40 * mib && vsl <= 28 * mib &&
               heap_free >= vsc + vsl + 64 * mib;
    }

    static bool fits(uint64_t heap_free, uint64_t vsc, uint64_t vsl) {
        constexpr uint64_t mib = 1024 * 1024;
        // Allow for expanded tables, I/O buffers, audio rebinding and fragmentation.
        return vsc && vsl && vsc <= 32 * mib && vsl <= 24 * mib &&
               heap_free >= vsc + vsl + 48 * mib;
    }

    // Next to a live renderer, pass SceneFallback::None: a read that the heap
    // cannot hold then fails, and the zone swap loads the scene itself.
    bool prepare(const std::string& path, std::string& error,
                 SceneFallback fallback = SceneFallback::Block) {
        return prepare_scene(path, error, fallback) && finish_lods(error, fallback);
    }

    bool prepare_scene(const std::string& path, std::string& error,
                       SceneFallback fallback = SceneFallback::Block) {
        *this = {};
        const auto start = Clock::now();
        const bool ok = load_scene_file(path, &scene_, &error, fallback);
        vsc_ms = Millis(Clock::now() - start).count();
        if (!ok) return false;
        pending_ = path;
        return true;
    }

    bool finish_lods(std::string& error, SceneFallback fallback = SceneFallback::Block) {
        const auto start = Clock::now();
        if (pending_.empty()) return false;
        const bool ok = load_scene_lods(pending_ + ".vsl", pending_, scene_, &lods_, &error, false, fallback);
        vsl_ms = Millis(Clock::now() - start).count();
        if (!ok) {
            pending_.clear();
            scene_ = {};
            lods_ = {};
            return false;
        }
        path_.swap(pending_);
        return true;
    }

    // Owner access only, after joining the worker.
    const std::vector<SceneBinding>* bindings(const std::string& path) const {
        return !path_.empty() && path_ == path ? &scene_.bindings : nullptr;
    }

    bool take(const std::string& path, bool full_verify, SceneData& scene, SceneLods& lods) {
        if (full_verify || path_.empty() || path != path_) return false;
        path_.clear();
        scene = std::move(scene_);
        lods = std::move(lods_);
        return true;
    }

    double vsc_ms = 0, vsl_ms = 0;

private:
    using Clock = std::chrono::steady_clock;
    using Millis = std::chrono::duration<double, std::milli>;
    std::string path_, pending_;
    SceneData scene_;
    SceneLods lods_;
};

// Runs the scene of a committed zone swap. A failure before `ready` is a load
// failure, by return code or by exception: the caller goes back to the menu.
// Later exceptions come from the game itself and still propagate.
enum class SceneRun { Finished, LoadFailed, Failed };
template<class Run> SceneRun run_swapped_scene(const bool& ready, std::string& why, Run&& run) {
    try {
        if (run() == 0) return SceneRun::Finished;
        if (ready) return SceneRun::Failed;
        why = "setup failed, see the lines above";
    } catch (const std::exception& e) {
        if (ready) throw;
        why = e.what();
    }
    return SceneRun::LoadFailed;
}

}  // namespace amr::vita
