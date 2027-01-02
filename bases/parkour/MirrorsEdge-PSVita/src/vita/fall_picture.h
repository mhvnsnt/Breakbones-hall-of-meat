// The picture of a long fall, M_FX_FullScreenFX_FalltoyourDeath_01, as numbers: a copy of the picture is pulled to the upper
// left by two slow clouds, and shows as strongly as she is fast. No GXM here.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include "vita/taser_picture.h"

namespace amr { namespace vita {
struct FallTerms {
    static constexpr float tile[4] = {.15f, .1f, .24f, .18f}, speed[4] = {.06f, .1f, -.2f, .02f};  // two layers, u and v
    float pan[4]{}, pull = 0;

    FallTerms() = default;
    // `fast`: FXFScreen_UncontrolledFalling. `time`: of the world.
    FallTerms(float fast, double time, const TaserPicture& picture) {
        for (int i = 0; i < 4; ++i) {
            const double moved = speed[i] * time;
            pan[i] = float(moved - std::floor(moved));
        }
        // The Sine of a material goes round once in its period.
        const auto wave = [&](double period) { return std::sin(6.283185307179586 * (time / period - std::floor(time / period))); };
        const double slow = wave(1) * wave(.78) * wave(1.2), quick = wave(.35) * wave(.25) * wave(.45);
        fast = std::clamp(fast, 0.f, 1.f);
        const double ramp = picture.beat(float(std::fmod(fast * time, 1.)));
        pull = float(std::min(1., ramp + std::clamp(slow, .1, .25)) * fast * (.5 + std::clamp(quick, 0., .1)));
    }
    // Where the copy is read. The clouds are so wide that a cell of the grid is less than one of their texels.
    void place(const TaserPicture& picture, float u, float v, float out[2]) const {
        const auto cloud = [&](int layer) {
            return picture.cloud(u * tile[layer * 2] + pan[layer * 2], v * tile[layer * 2 + 1] + pan[layer * 2 + 1]);
        };
        out[0] = u * (1 - pull * cloud(0)), out[1] = v * (1 - pull * cloud(1));
    }
};

// The scope of the sniper's rifle, M_FX_FullScreenFX_SniperScope_01: the finished picture times one number for each place, black
// around the glass and with the lines of the texture. The UI cook makes it, and ui/scope.fx holds it.
struct ScopePicture {
    static constexpr uint32_t magic = 0x3143534d;  // "MSC1", then width and height
    static constexpr int most = 1024;
    int width = 0, height = 0;
    std::vector<uint8_t> part;  // linear

    bool ready() const { return !part.empty(); }
    // What the material makes of the place alone: three times the round border.
    static float glass(float u, float v) {
        const float x = (u - .5f) * 2 * 1.78f, y = (v - .5f) * 2;
        const float k = std::clamp(1 - std::pow(x * x + y * y, 5.f), 0.f, 1.f);
        return k * k * k;
    }
    bool read(const std::vector<uint8_t>& file) {
        uint32_t head[3]{};
        if (file.size() < sizeof head) return false;
        std::memcpy(head, file.data(), sizeof head);
        if (head[0] != magic || !head[1] || !head[2] || head[1] > most || head[2] > most || head[1] % 8 ||
            file.size() != sizeof head + size_t(head[1]) * head[2]) return false;
        width = int(head[1]), height = int(head[2]);
        part.assign(file.begin() + sizeof head, file.end());
        return true;
    }
    std::vector<uint8_t> write() const {
        const uint32_t head[3] = {magic, uint32_t(width), uint32_t(height)};
        std::vector<uint8_t> file(sizeof head);
        std::memcpy(file.data(), head, sizeof head);
        file.insert(file.end(), part.begin(), part.end());
        return file;
    }
};

struct FallGrid {
    static constexpr int columns = 48, rows = 27;  // 32x16 is up to 7 pixels off
    static constexpr int points = (columns + 1) * (rows + 1), corners = columns * rows * 6;
    struct Vertex { float x, y, u, v; };

    static void indices(uint16_t* out) {
        for (int y = 0; y < rows; ++y) for (int x = 0; x < columns; ++x) {
            const int a = y * (columns + 1) + x, b = a + columns + 1;
            for (int i : {a, b, b + 1, a, b + 1, a + 1}) *out++ = uint16_t(i);
        }
    }
    static void fill(const FallTerms& terms, const TaserPicture& picture, Vertex* out) {
        for (int y = 0; y <= rows; ++y) for (int x = 0; x <= columns; ++x, ++out) {
            const float u = float(x) / columns, v = float(y) / rows;
            float at[2];
            terms.place(picture, u, v, at);
            *out = {u * 2 - 1, 1 - v * 2, at[0], at[1]};
        }
    }
};
}}  // namespace amr::vita
