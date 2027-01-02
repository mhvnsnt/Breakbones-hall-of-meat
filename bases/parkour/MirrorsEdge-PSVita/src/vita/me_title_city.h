// The map behind the main menu, drawn as a scene (docs/engine/format-backdrop-map.md). Only the title has one: everything it
// takes goes back with its renderer, before a chapter loads.
#pragma once

#include <algorithm>
#include <memory>
#include <new>
#include <string>

#include "core/engine_clock.h"
#include "core/me_post.h"
#include "vita/camera.h"
#include "vita/me_scene_material.h"
#include "vita/scene_file.h"
#include "vita/scene_prefetch.h"

namespace amr {
class MeTitle;
}

namespace amr::vita {

class Renderer;
class LoadingFrame;
class TitleCity {
public:
    // `scene`: the cooked map without its extension, its textures beside it. Reads it and the light of the packages of the title.
    bool read(const std::string& scene, Linker& linker, std::string& why, ScenePrefetch* prepared);
#ifdef AMR_TEST_SWITCHES
    const SceneData& scene() const { return scene_; }
    const SceneLods& lods() const { return lods_; }
#endif
    // Starts `renderer` with it, over the loading picture. False: the caller ends this renderer and takes one without a scene.
    bool open(Renderer& renderer, LoadingFrame& loading, void (*log)(const char*), std::string& why);
    // In place of Renderer::present_me_hud_frame. The camera and the moving objects are those of the title.
    void draw(Renderer& renderer, MeTitle& title);

private:
    std::string path_, folder_;
    SceneData scene_;
    SceneLods lods_;
    bool prefetched_ = false;
    double vsc_ms_ = 0, vsl_ms_ = 0;
    MePost post_;
    std::unique_ptr<SceneBindingPlan> movers_;
    std::unique_ptr<MeMaterialStates> looks_;  // the building of the chosen chapter is red
    Camera camera_;
    float low_[3] = {}, high_[3] = {};
    bool seen_ = false;
};

inline bool TitleCity::read(const std::string& scene, Linker& linker, std::string& why, ScenePrefetch* prepared) try {
    path_ = scene + ".vsc";
    const auto slash = scene.rfind('/');
    folder_ = scene.substr(0, slash);
    prefetched_ = prepared && prepared->take(path_, false, scene_, lods_);
    if (prefetched_) {
        vsc_ms_ = prepared->vsc_ms;
        vsl_ms_ = prepared->vsl_ms;
    } else {
        const auto begin = engine_clock_us();
        if (!load_scene_file(path_, &scene_, &why)) return false;
        vsc_ms_ = (engine_clock_us() - begin) / 1000.;
    }
    restore_me_opacity(scene_, linker);
    if (!read_me_post(linker, scene.substr(slash + 1), post_, why)) return false;
    movers_ = std::make_unique<SceneBindingPlan>(scene_.bindings);
    looks_ = std::make_unique<MeMaterialStates>(scene_);
    std::copy_n(scene_.bounds_min, 3, low_);
    std::copy_n(scene_.bounds_max, 3, high_);
    return true;
} catch (const std::bad_alloc&) {
    why = "no memory for the scene";
    return false;
}

}  // namespace amr::vita
