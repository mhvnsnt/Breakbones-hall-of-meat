// AnimationSaving, the picture of the sign while the game saves: a white arrow slides down inside a white ring, both
// over their own blue shadow. Its expressions: the place times 1.05, less .04 for the shadow; the arrow goes down by one
// picture a second of real time and a disc cuts it; what one pixel gets is min(1, arrow * disc + ring).
// The edge of the disc lies under the ring for its whole length, so a rectangle that ends under the ring gives the same
// picture, and no pixel needs two textures. Where the shadows of the arrow and of the ring lie on each other the white
// covers them. READ in the package: the three pictures have 128 texels a side, the ring is
// solid from 35.8 to 55.6 texels around the middle and empty below 34, the disc ends at 42.5, the arrow has its texels
// in the rows 51 to 96 and the columns 34 to 93.
#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

namespace amr::ui {

struct SignPiece {
    float x0, y0, x1, y1;  // parts of the place of the picture
    float u0, v0, u1, v1;
    bool arrow, shadow;    // which of the two pictures, which of the two colours
};

inline void save_sign(float seconds, std::vector<SignPiece>& out) {
    constexpr float kTexel = 1.f / 128.f, kReach = 36.f, kTop = 50.f, kBottom = 98.f, kSide = 31.f;
    const float slid = float(std::fmod(double(seconds), 1.)) * 128.f;
    const auto put = [&](float left, float top, float right, float bottom, float up, bool arrow, bool shadow) {
        const float off = shadow ? .04f : 0.f;
        out.push_back({(left * kTexel + off) / 1.05f, (top * kTexel + off) / 1.05f, (right * kTexel + off) / 1.05f,
                       (bottom * kTexel + off) / 1.05f, left * kTexel, (top - up) * kTexel, right * kTexel,
                       (bottom - up) * kTexel, arrow, shadow});
    };
    for (const bool shadow : {true, false}) {
        put(0.f, 0.f, 128.f, 128.f, 0.f, false, shadow);
        for (const float up : {slid, slid - 128.f}) {  // the picture repeats: one arrow leaves while the next one comes
            const float top = std::max(64.f - kReach, kTop + up), bottom = std::min(64.f + kReach, kBottom + up);
            if (top < bottom) put(64.f - kSide, top, 64.f + kSide, bottom, up, true, shadow);
        }
    }
}

}  // namespace amr::ui
