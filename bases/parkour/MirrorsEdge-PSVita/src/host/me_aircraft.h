#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <vector>

#include "core/texture.h"
#include "core/skelmesh.h"
#include "host/bc1_encode.h"
#include "host/bc3_alpha.h"

namespace amr {

// Both blur materials use the red channel, including its sRGB decoding,
// for *continuous* opacity. BC1's alpha bit is set over the entire disc.
// Retain the emissive BC1 blocks verbatim, or use black for the tail rotor.
inline void me_rotor_coverage(TextureData& color, const TextureData& mask, bool black) {
    if (color.format != TextureFormat::DXT1 || color.mips.size() != mask.mips.size())
        throw std::runtime_error("incompatible rotor color and mask chains");
    std::array<uint8_t, 256> curve{};
    for (size_t i = 0; i < curve.size(); ++i)
        curve[i] = mask.srgb ? uint8_t(std::lround(255. * std::pow(double(i) / 255., 2.2))) : uint8_t(i);
    for (size_t l = 0; l < color.mips.size(); ++l) {
        auto& m = color.mips[l];
        const auto& src = mask.mips[l];
        const int bw = (m.width + 3) / 4, bh = (m.height + 3) / 4;
        if (m.width != src.width || m.height != src.height || m.data.size() != size_t(bw * bh * 8))
            throw std::runtime_error("incompatible rotor mip");
        std::string why;
        std::vector<uint8_t> pixels;
        if (!decode_texture_mip(src, mask.format, &pixels, &why)) throw std::runtime_error(why);
        std::vector<uint8_t> bc3(size_t(bw * bh) * 16);
        for (int b = 0; b < bw * bh; ++b) {
            uint8_t alpha[16];
            for (int i = 0; i < 16; ++i) {
                const int x = std::min(m.width - 1, (b % bw) * 4 + i % 4);
                const int y = std::min(m.height - 1, (b / bw) * 4 + i / 4);
                alpha[i] = curve[pixels[(y * m.width + x) * 4]];
            }
            auto* dst = bc3.data() + b * 16;
            encode_bc3_alpha(alpha, dst);
            if (!black) std::memcpy(dst + 8, m.data.data() + b * 8, 8);
        }
        m.data.swap(bc3);
    }
    color.format = TextureFormat::DXT5;
}

// UV0 is unused by the reflecting material. Two halfs preserve its
// local tangent without changing VSK1 or expanding the draw stream.
inline std::array<float, 2> me_oct_encode(Vec3 v) {
    const float d = std::abs(v.x) + std::abs(v.y) + std::abs(v.z);
    if (!(d > 0)) throw std::runtime_error("missing window tangent");
    v.x /= d;
    v.y /= d;
    if (v.z >= 0) return {v.x, v.y};
    return {std::copysign(1.f - std::abs(v.y), v.x), std::copysign(1.f - std::abs(v.x), v.y)};
}

inline Vec3 me_oct_direction(float u, float v) {
    const float z = 1.f - std::abs(u) - std::abs(v);
    if (z < 0.f) {
        u += u >= 0 ? z : -z;
        v += v >= 0 ? z : -z;
    }
    const float scale = 1.f / std::sqrt(u*u + v*v + z*z);
    return {u*scale, v*scale, z*scale};
}

// Face order and texture orientation of the supplied PC cube samples.
struct MeCubeImage {
    struct Face {
        int side = 0;
        std::vector<std::array<float, 3>> pixels;
    };
    Face faces[6];

    std::array<float, 3> sample(Vec3 d) const {
        const float ax = std::abs(d.x), ay = std::abs(d.y), az = std::abs(d.z);
        int face;
        float u, v;
        if (ax >= ay && ax >= az) {
            face = d.x >= 0.f ? 0 : 1;
            u = (face ? d.z : -d.z) / ax;
            v = -d.y / ax;
        } else if (ay >= az) {
            face = d.y >= 0.f ? 2 : 3;
            u = d.x / ay;
            v = (face == 2 ? d.z : -d.z) / ay;
        } else {
            face = d.z >= 0.f ? 4 : 5;
            u = (face == 4 ? d.x : -d.x) / az;
            v = -d.y / az;
        }
        const auto& f = faces[face];
        const float x = (.5f * u + .5f) * f.side - .5f;
        const float y = (.5f * v + .5f) * f.side - .5f;
        const int ix = int(std::floor(x)), iy = int(std::floor(y));
        std::array<float, 3> color{};
        for (int j = 0; j < 2; ++j) {
            const int py = std::clamp(iy + j, 0, f.side - 1);
            for (int i = 0; i < 2; ++i) {
                const int px = std::clamp(ix + i, 0, f.side - 1);
                const float weight = (i ? x - ix : 1.f - (x - ix)) * (j ? y - iy : 1.f - (y - iy));
                for (int c = 0; c < 3; ++c) color[c] += weight * f.pixels[py * f.side + px][c];
            }
        }
        return color;
    }
};

// The glass of an aircraft: its material graph as a function of the Fresnel edge
// (1 - N.V) and of the two reflections.
struct MeAircraftGlass {
    const char* material;
    const char* texture;
    float (*shade)(float edge, float sky, float shine);
};
inline constexpr MeAircraftGlass kMeAircraftGlasses[] = {
    {"VH_Helicopter_01.M_Windows", "AircraftGlass",
     [](float edge, float sky, float shine) { return sky * (edge * std::sqrt(edge)) + .2f * shine; }},
    // Its opacity is 0.75, but the shader of both has the 0.6 of the first: scale the light of the glass.
    {"SWAT_Blackhawk.Materials.M_Blackhawk_Glass", "AircraftGlassSwat",
     [](float edge, float sky, float shine) {
         const float fresnel = edge * edge * edge;
         return (.01f + (.3f * sky - .01f) * fresnel + .5f * shine) * (.75f / .6f);
     }},
};
inline const MeAircraftGlass* me_aircraft_glass(const std::string& material) {
    for (const auto& glass : kMeAircraftGlasses)
        if (material == glass.material) return &glass;
    return nullptr;
}

// The PC reflection and its Fresnel term use the same normalized
// tangent-space direction. Bake their combination once, leaving only
// the view-dependent direction and one filtered sample on the GPU.
inline TextureData me_glass_map(const MeAircraftGlass& glass, const MeCubeImage& outdoors,
                                const MeCubeImage& highlights) {
    constexpr int n = 256;
    std::vector<float> rgb(n * n * 3);
    for (int y = 0; y < n; ++y) {
        for (int x = 0; x < n; ++x) {
            auto dir = me_oct_direction((2*x+1.f) / n - 1.f, (2*y+1.f) / n - 1.f);
            auto out = outdoors.sample(dir);
            auto shine = highlights.sample(dir);
            const float edge = std::max(1.f - std::max(dir.z, 0.f), .0001f);
            for (int c = 0; c < 3; ++c)
                rgb[3*(y*n+x)+c] = glass.shade(edge, out[c], shine[c]);
        }
    }
    return encode_linear_bc1(glass.texture, std::move(rgb), n, n);
}

}  // namespace amr
