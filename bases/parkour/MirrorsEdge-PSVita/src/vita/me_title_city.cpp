#include "vita/me_title_city.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <new>
#include <utility>

#include "core/me_title.h"
#include "core/me_world.h"
#include "core/player.h"
#include "core/world.h"
#include "vita/render.h"

namespace amr::vita {

bool TitleCity::open(Renderer& renderer, LoadingFrame& loading, LogFn log, std::string& why) try {
    SceneLodOptions lod;
    lod.enabled = lod.index16 = lod.index_cdram = lod.vertex_cdram = true;
    renderer.set_me_post(post_);
    renderer.set_presentation(true, 3, 1u);
    bool ok = renderer.init(960, 544, log, &loading);
    if (ok && prefetched_) renderer.adopt_live_lod(lod, std::move(lods_));
    else if (ok) {
        const auto begin = engine_clock_us();
        ok = renderer.configure_lod(lod, path_, scene_, false);
        vsl_ms_ = (engine_clock_us() - begin) / 1000.;
    }
    const auto start = engine_clock_us();
    if (ok) ok = renderer.upload_scene(std::move(scene_), folder_, log);
    const auto elapsed = engine_clock_us() - start;
    if (log) {
        const auto textures = std::min<uint64_t>(elapsed, renderer.stats().textures_us);
        char line[160];
        std::snprintf(line, sizeof line, "title city vsc_ms=%.3f vsl_ms=%.3f textures_ms=%.3f upload_ms=%.3f",
                      vsc_ms_, vsl_ms_, textures / 1000., (elapsed - textures) / 1000.);
        log(line);
    }
    scene_ = {};
    if (!ok) why = renderer.error();
    return ok;
} catch (const std::bad_alloc&) {
    scene_ = {};
    why = "no memory for the upload";
    return false;
}

void TitleCity::draw(Renderer& renderer, MeTitle& title) {
    PlayerCameraPOV view;
    if (title.camera(view)) {
        camera_set_view(camera_, view.location, view.rotation, view.fov, 960.f / 544.f);
        // The far corner of the map: nothing of it is cut away.
        const float at[3] = {camera_.x, camera_.y, camera_.z};
        float far2 = 0.f;
        for (int i = 0; i < 3; ++i) {
            const float side = std::max(std::fabs(low_[i] - at[i]), std::fabs(high_[i] - at[i]));
            far2 += side * side;
        }
        camera_.zfar = std::max(std::sqrt(far2), camera_.znear * 2.f);
        seen_ = true;
    }
    if (!seen_) return renderer.present_me_hud_frame();
    if (const auto* state = title.world().vm().me_state)
        looks_->capture(state->material_params, title.world().get_float(title.world().world_info(), "TimeSeconds"),
                        [&](size_t material, size_t look) { renderer.set_material_look(material, look); });
    renderer.select_me_post(camera_);
    renderer.apply_scene_snapshot(movers_->sync(title.world(), nullptr));
    renderer.draw_frame(camera_, nullptr);
}

}  // namespace amr::vita
