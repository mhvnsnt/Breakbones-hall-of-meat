#pragma once

#include <cmath>
#include <cstdint>

namespace amr::me {

// D3DSAMP_SRGBTEXTURE on the PC applies to RGB taps only. This transfer
// belongs to source textures, before filtering or evaluating the material.
// Cooked BC images and the scene target have a separate PWL storage curve.
inline float pc_srgb_sample(uint8_t code) {
    const float u = code / 255.f;
    return u <= .04045f ? u / 12.92f : std::pow((u + .055f) / 1.055f, 2.4f);
}

}  // namespace amr::me
