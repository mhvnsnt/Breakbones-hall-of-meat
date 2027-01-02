#pragma once

#include "me_post.h"

namespace amr {

// MirrorsEdge.exe RVA 0x00ED0780 (VA 0x012D0780), ret 0x14 at 0x012D092C.
// The CPU twin takes a downsampled RGB texel and feedback in units of 1/64.
// The two square roots and the final multiply chain run on the x87 stack.
inline float me_exposure_texel(const MePostSettings& s, std::array<float, 3> rgb, float previous, float dt) {
    const float up = std::min(s.speed_up, 2.5f) * dt;
    const float down = std::min(s.speed_down, 3.f) * dt;
    if (std::isnan(rgb[0])) rgb.fill(.25f);
    const float light = (rgb[1] * .59f + rgb[2] * .11f) + rgb[0] * .3f;
    const float goal = s.bound(float(std::sqrt(.25 / std::clamp(light, 1.e-7f, 5000.f))));
    const float last = s.bound(std::sqrt(previous * 64.f));
    const float delta = goal - last;
    const float square = delta * delta;
    const float step = std::min(square * up, std::max(-square * down, delta * std::abs(delta)));
    // Both roots were bounded above. There is no third clamp after the step.
    const double next = double(last) + step;
    return float(next * next * s.manual / 64.);
}

}  // namespace amr
