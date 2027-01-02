// Render-only reference math; see docs/LIGHTING.md for provenance and limits.
#pragma once
#include <algorithm>
#include <cmath>
namespace amr { namespace vita {
inline float xbox_gamma_to_linear(float x) {
    x = std::clamp(x, 0.0f, 1.0f);
    const float scale = x >= 192.0f/255 ? 8 : x >= 96.0f/255 ? 4 : x >= 64.0f/255 ? 2 : 1;
    const float offset = scale == 8 ? -1024 : scale == 4 ? -256 : scale == 2 ? -64 : 0;
    const float v = x * (255 * scale) + offset;
    return (v + std::floor(v * (scale/1024))) / 1023;
}
inline float xbox_linear_to_gamma(float x) {
    x = std::clamp(x, 0.0f, 1.0f);
    const float scale = x >= 512.0f/1023 ? 8 : x >= 128.0f/1023 ? 4 : x >= 64.0f/1023 ? 2 : 1;
    const float offset = scale == 8 ? 128 : scale == 4 ? 64 : scale == 2 ? 32 : 0;
    return (std::floor(x * (1023/scale)) + offset) / 255;
}
// Continuous four-piece display approximation for the cost path. The 192
// breakpoint is centred on the original 2/1023 discontinuity.
inline float xbox_gamma_to_linear_fast(float x) {
    x=std::clamp(x,0.0f,1.0f);
    return std::max(std::max(x*(255.0f/1023),x*(510.0f/1023)-64.0f/1023),
                    std::max(x*(387.0f*255/(96*1023))-259.0f/1023,
                             x*(508.0f*255/(63*1023))+(1.0f-508.0f*255/(63*1023))));
}
inline float xbox_linear_to_gamma_fast(float x) {
    return std::clamp(std::min(std::min(x*(1023.0f/255),x*(511.5f/255)+32.0f/255),
                               std::min(x*(255.75f/255)+64.0f/255,x*(127.875f/255)+128.0f/255)),0.0f,1.0f);
}
inline float flat_directional_light(const float direction[3], const float scale[3]) {
    // Each RNM basis vector has z=1/sqrt(3); squared flat-normal weights = 1/3.
    return (direction[0]*scale[0] + direction[1]*scale[1] + direction[2]*scale[2]) / 3;
}
}} // namespace amr::vita
