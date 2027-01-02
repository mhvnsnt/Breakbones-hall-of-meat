// The three pictures of the PC behind the screen of a taser, as numbers: taser.fx of the UI cook. No GXM here.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include "core/me_fade.h"

namespace amr { namespace vita {
struct TaserPicture {
    static constexpr int side = 128, columns = 32, rows = 16, steps = 128;  // columns and rows: the corners of HitGrid
    static constexpr float round_scale = 2;  // the light at the bottom of the screen is never above a half
    std::vector<uint8_t> noise;  // side x side, linear
    std::array<uint8_t, (columns + 1) * (rows + 1)> round{};
    std::array<uint8_t, steps> ramp{};

    static constexpr size_t bytes = 4 + size_t(side) * side + (columns + 1) * (rows + 1) + steps;
    bool ready() const { return !noise.empty(); }
    bool read(const std::vector<uint8_t>& file) {
        if (file.size() != bytes || std::memcmp(file.data(), "MTS1", 4)) return false;
        const auto* at = file.data() + 4;
        noise.assign(at, at + size_t(side) * side), at += noise.size();
        std::copy_n(at, round.size(), round.begin()), at += round.size();
        std::copy_n(at, ramp.size(), ramp.begin());
        return true;
    }
    std::vector<uint8_t> write() const {
        std::vector<uint8_t> file{'M', 'T', 'S', '1'};
        file.insert(file.end(), noise.begin(), noise.end());
        file.insert(file.end(), round.begin(), round.end());
        file.insert(file.end(), ramp.begin(), ramp.end());
        return file;
    }
    // As the GPU reads it: between four texels, and over the edge to the other side.
    float cloud(float u, float v) const {
        const float x = (u - std::floor(u)) * side - .5f, y = (v - std::floor(v)) * side - .5f;
        const int i = int(std::floor(x)), j = int(std::floor(y));
        const auto at = [&](int a, int b) { return float(noise[size_t((b + side) % side) * side + size_t((a + side) % side)]); };
        const float top = at(i, j) + (at(i + 1, j) - at(i, j)) * (x - i), low = at(i, j + 1) + (at(i + 1, j + 1) - at(i, j + 1)) * (x - i);
        return (top + (low - top) * (y - j)) / 255;
    }
    float beat(float time) const {
        const float at = (time - std::floor(time)) * steps - .5f;
        const int low = int(std::floor(at));
        const float a = ramp[(low + steps) % steps], b = ramp[(low + 1) % steps];
        return (a + (b - a) * (at - low)) / 255;
    }
};

// M_FX_FullScreenFX_TaserHit_01 on the colours of the screen. Two layers of clouds move over the picture and shift it, the
// strength of both jumps with a ramp. A blue light stands at the bottom, and all of the picture gets a little blue.
struct TaserTerms {
    static constexpr float tile[4] = {1.75f, .75f, 2, 1}, speed[4] = {2, 1, -.75f, -1.2f};  // the two layers, u and v
    float pan[4]{};
    float mix[4]{};  // the shift, the light by the clouds, the light alone, the tint: the blue has ten times the green

    TaserTerms() = default;
    TaserTerms(const MeHitPicture& hit, const TaserPicture& picture) {
        for (int i = 0; i < 4; ++i) {
            const float moved = speed[i] * hit.taser_time;
            pan[i] = moved - std::floor(moved);
        }
        const float much = std::min(1.f, 5 * hit.taser), beat = picture.beat(hit.taser_time);
        mix[0] = .2f * beat * much;
        mix[1] = 2.5f / TaserPicture::round_scale * beat * much;
        mix[2] = 1.25f / TaserPicture::round_scale * much;
        mix[3] = .02f * much;
    }
    float cloud(const TaserPicture& picture, int layer, float u, float v) const {
        return picture.cloud(u * tile[layer * 2] + pan[layer * 2], v * tile[layer * 2 + 1] + pan[layer * 2 + 1]);
    }
};
}}  // namespace amr::vita
