#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>

namespace amr::vita {
// SM3 c2,c3,c5..c8. Two reads of sampler zero, then four independent masks.
// The vertex program puts UV1.yx in zw, the pixel program reads wz.
struct WaterSheet {
    std::array<int, 5> image{};
    std::array<float, 3> color{};
    std::array<std::array<float, 4>, 6> pan{}; // tile UV, speed UV
    std::array<float, 4> at(size_t i, float t) const {
        auto uv = pan[i];
        for (int k : {2, 3}) {
            const float p = uv[k] * t;
            uv[k] = p - std::floor(p);
        }
        return uv;
    }
    static float coverage(float facing, float a, float b, float c, float e, float opacity) {
        const float x = std::max(std::abs(1.f - std::max(facing, 0.f)), .0001f);
        return (1.f - 1.1f*x*x) * a * b * (2*c + b*(1 - 2*c)) * e * opacity;
    }

    std::string suffix() const {
        std::string s = "@water1";
        for (int id : image) s += "," + std::to_string(id);
        const auto append = [&](float x) {
            char tmp[32];
            std::snprintf(tmp, sizeof tmp, ",%.9g", x);
            s += tmp;
        };
        for (float x : color) append(x);
        for (const auto& layer : pan) for (float x : layer) append(x);
        return s;
    }
    bool read(const char* s) {
        int n;
        for (auto& id : image) {
            if (std::sscanf(s, ",%9d%n", &id, &n) != 1 || id < 0) return false;
            s += n;
        }
        const auto next = [&](float& x) {
            if (std::sscanf(s, ",%f%n", &x, &n) != 1 || !std::isfinite(x)) return false;
            s += n;
            return true;
        };
        for (float& x : color) if (!next(x)) return false;
        for (auto& layer : pan) for (float& x : layer) if (!next(x)) return false;
        return !*s;
    }
};
} // namespace amr::vita
