// The picture of the PC game at a camera: the haze toward the sun, then the tone mapping, desaturation and curve of the volume
// that holds it.
#pragma once

#include <cmath>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/me_campaign.h"
#include "core/me_post.h"
#include "core/me_runtime.h"
#include "core/me_sp01.h"
#include "core/world.h"
#include "vita/pc_post_math.h"

namespace amr::me {

// Grade of the PC game at each camera, read from the volumes of the zone, and the fog of its levels.
struct Grade : MePostSettings {
    MeHeightFog fog;
    Grade(const MePostSettings& s, const MeHeightFog& f = {}) : MePostSettings(s), fog(f) {}
};
template<class View> std::vector<Grade> grades(const std::string& data, const std::string& plain, const std::string& chapter,
                                               const std::vector<View>& views, size_t first, size_t last) {
    const auto fail = [](const std::string& why) { throw std::runtime_error(why); };
    // The tutorial is no chapter of the story: the settings of its persistent map, without the volumes.
    if (chapter == "tutorial") {
        MeRuntime rt;
        if (!rt.boot(data, "INT", [](const std::string&) {}, MeRuntime::Use::OfflineCook)) fail("tutorial: no boot");
        MePost post;
        std::string why;
        if (!read_me_post(rt.linker, "Tutorial_p", post, why)) fail(why);
        return std::vector<Grade>(last - first, Grade(post));
    }
    const auto* spec = campaign::chapter_for_id(chapter);
    if (!spec) fail("unknown chapter " + chapter);
    const auto& levels = spec->zones.at(std::stoul(views[first].zone.substr(1)));
    MeRuntime rt;
    // Per-zone installs keep plain under E<n>. An offline chapter cook
    // shares one plain directory across all zones.
    const auto local = std::filesystem::path(plain) / views[first].zone / "plain";
    const auto packages = std::filesystem::is_directory(local) ? local : std::filesystem::path(plain) / "plain";
    sp01::boot(rt, data, packages.string(), levels, "INT");
    MePost post;
    std::string why;
    if (!read_me_post(rt.linker, spec->persistent, post, why)) fail(why);
    World world(rt.linker, *rt.vm);
    if (!world.adopt_levels(levels, &why)) fail(why);
    world.capture_volume_model_bounds(world.actors());
    MePostVolumeEvaluator at;
    at.reset(post);
    std::vector<Grade> out;
    for (size_t i = first; i < last; ++i) {
        for (int n = 0; n < 2; ++n) at.update_camera(views[i].eye[0], views[i].eye[1], views[i].eye[2], 1000);
        out.emplace_back(at.settings(), at.fog());
    }
    return out;
}

// `linear`: the light of the scene. `exposure`: that of the capture.
inline void graded(const MePostSettings& s, const float linear[3], float exposure, float gamma, float out[3]) {
    float x[3];
    for (int k = 0; k < 3; ++k) x[k] = std::max(0.f, linear[k]) * exposure;
    vita::me_grade(s, x, out, gamma);
}

// The haze toward the sun in a picture of w by h, on the light of the scene before the exposure.
struct HazeRays {
    const MeHaze& haze;
    int w, h;
    float tx, ty, cy, sy, cp, sp, sun[3];
    template<class View> HazeRays(const MeHaze& of, const View& v, int width, int height) : haze(of), w(width), h(height),
        tx(std::tan(v.fov * 3.14159265f / 360)), ty(tx * height / width), cy(std::cos(v.yaw)), sy(std::sin(v.yaw)),
        cp(std::cos(v.pitch)), sp(std::sin(v.pitch)) { haze.toward_sun(v.eye, sun); }
    // `depth`: of the solid surface behind the pixel, along the view. Null for the sky.
    void add(int px, int py, const float* depth, float rgb[3]) const {
        const float x = ((px + .5f) / w * 2 - 1) * tx, y = (1 - (py + .5f) / h * 2) * ty;
        const float ray[3] = {cy * cp - x * sy - y * cy * sp, sy * cp + x * cy - y * sy * sp, sp + y * cp};
        const float length = std::sqrt(1 + x * x + y * y);
        const float facing = (ray[0] * sun[0] + ray[1] * sun[1] + ray[2] * sun[2]) / length;
        float more[3];
        haze.light(facing, depth ? *depth * length : 65535.f, more);
        for (int k = 0; k < 3; ++k) rgb[k] += more[k];
    }
};

}  // namespace amr::me
