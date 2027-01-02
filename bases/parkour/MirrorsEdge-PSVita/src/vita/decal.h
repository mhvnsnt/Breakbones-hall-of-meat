// How a decal is drawn over the surface that it was cut from.
#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

#include "vita/scene_file.h"

namespace amr::vita {

// On by default. A file on the card switches them off for a measure.
inline bool decals = true;

// DecalComponent.DepthBias of the PC, in its depth of 0 to 1, with its near plane.
constexpr float kDecalBias = 6e-5f, kDecalNear = 10.f;

// The PC adds the bias after the perspective. Here the depth goes from -1 to 1, and w is the distance:
// the third column takes a share of the fourth.
inline void pull_decal(const float wvp[16], float znear, float out[16]) {
    const float share = -2 * kDecalBias * znear / kDecalNear;
    for (int i = 0; i < 16; ++i) out[i] = wvp[i] + (i % 4 == 2 ? share * wvp[i + 1] : 0.f);
}
// The distance that the depth test sees.
inline float decal_distance(float distance, float times = 1) {
    return 1 / (1 / distance + times * kDecalBias / kDecalNear);
}

// The picture of a decal that multiplies the frame is the square root of its factor. The exposure is in the frame already.
// The PC multiplies the light. The curve of the frame is close to a root above a quarter, and straight below: so a
// light wall takes the root, a dark one the factor itself. The two functions are shaders/tex_decal_f and tex_decal_bright_f,
// on a frame of 0 to 1. A root of one changes nothing. Without the programs the blend unit does only the first line.
inline float darken_frame(float frame, float root) {
    const float light = frame * root;
    return light * std::min(1.f, std::max(root, 4 * light));
}
inline float brighten_frame(float frame, float root) {
    const float light = frame * root, dark = light * root;
    return std::min(1.f, std::max(light, std::min(dark, dark / 3 + 1 / 6.f)));
}
inline bool multiplies_frame(const SceneMaterial& m, const SceneDraw& d) {
    return (d.flags & kSceneDecal) && (m.flags & kMaterialModulate) && m.texture_index >= 0;
}

// Blended draws go back to front. A decal on a solid surface comes before all of them. One on glass takes
// the place of the glass, the draw before it.
inline size_t glass_under(const std::vector<SceneDraw>& draws, size_t decal) {
    while (decal && (draws[decal].flags & kSceneDecal)) --decal;
    return decal;
}

}  // namespace amr::vita
