#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "core/texture.h"
#include "vita/lightmap_math.h"

namespace amr {

inline float linear_to_srgb(float x) {
    x = std::clamp(x, 0.f, 1.f);
    return x <= .0031308f ? 12.92f*x : 1.055f*std::pow(x, 1.f/2.4f) - .055f;
}

// Opaque BC1 block: endpoints on the principal axis of the block's colours,
// refined once by least squares, four-colour mode. On a nearly plain block the
// refined endpoints can be far off, so the better of the two passes is kept.
// A last try takes two neighbouring steps of each channel whose third is the
// mean: a plain block, grey above all, is then 1 or 2 codes from its colour
// where one step alone is up to 4 and gives grey a tint.
inline void encode_bc1_block(const uint8_t px[16][3], uint8_t out[8]) {
    float mean[3] = {0, 0, 0};
    for (int i = 0; i < 16; ++i)
        for (int k = 0; k < 3; ++k) mean[k] += px[i][k] / 16.0f;
    float cov[6] = {0, 0, 0, 0, 0, 0};
    for (int i = 0; i < 16; ++i) {
        const float d[3] = {px[i][0] - mean[0], px[i][1] - mean[1], px[i][2] - mean[2]};
        cov[0] += d[0] * d[0]; cov[1] += d[0] * d[1]; cov[2] += d[0] * d[2];
        cov[3] += d[1] * d[1]; cov[4] += d[1] * d[2]; cov[5] += d[2] * d[2];
    }
    float axis[3] = {0.577f, 0.577f, 0.577f};
    for (int iter = 0; iter < 8; ++iter) {
        const float a[3] = {cov[0] * axis[0] + cov[1] * axis[1] + cov[2] * axis[2],
                            cov[1] * axis[0] + cov[3] * axis[1] + cov[4] * axis[2],
                            cov[2] * axis[0] + cov[4] * axis[1] + cov[5] * axis[2]};
        const float len = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
        if (len < 1e-6f) break;
        for (int k = 0; k < 3; ++k) axis[k] = a[k] / len;
    }
    float lo = 1e30f, hi = -1e30f;
    for (int i = 0; i < 16; ++i) {
        const float t = (px[i][0] - mean[0]) * axis[0] + (px[i][1] - mean[1]) * axis[1] +
                        (px[i][2] - mean[2]) * axis[2];
        lo = std::min(lo, t);
        hi = std::max(hi, t);
    }
    float e0[3], e1[3];
    for (int k = 0; k < 3; ++k) {
        e0[k] = mean[k] + axis[k] * hi;
        e1[k] = mean[k] + axis[k] * lo;
    }
    auto quantize = [](const float c[3]) {
        auto q = [](float v, int bits) {
            const int top = (1 << bits) - 1;
            return std::clamp(int(std::lround(std::clamp(v, 0.f, 255.f) * float(top) / 255.f)), 0, top);
        };
        return uint16_t(q(c[0], 5) << 11 | q(c[1], 6) << 5 | q(c[2], 5));
    };
    auto expand = [](uint16_t c, int out[3]) {
        const int r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
        out[0] = (r << 3) | (r >> 2);
        out[1] = (g << 2) | (g >> 4);
        out[2] = (b << 3) | (b >> 2);
    };
    uint16_t c0 = 0, c1 = 0;
    uint32_t bits = 0;
    int least = 1 << 30;
    auto between = [&]() {
        uint16_t a = 0, b = 0;
        for (int k = 0; k < 3; ++k) {
            const int size = k == 1 ? 6 : 5, top = (1 << size) - 1, shift = k == 0 ? 11 : k == 1 ? 5 : 0;
            auto code = [&](int c) { return size == 6 ? (c << 2) | (c >> 4) : (c << 3) | (c >> 2); };
            const int near_ = std::clamp(int(mean[k] * float(top) / 255.f), 0, top);
            int x = near_, y = near_;
            float off = 1e30f;
            for (int i = std::max(0, near_ - 1); i <= std::min(top, near_ + 1); ++i)
                for (int j = std::max(0, i - 1); j <= std::min(top, i + 1); ++j)
                    if (const float d = std::fabs(float((2 * code(i) + code(j)) / 3) - mean[k]); d < off) off = d, x = i, y = j;
            a = uint16_t(a | x << shift);
            b = uint16_t(b | y << shift);
        }
        return std::pair{a, b};
    };
    bool refined = false;
    for (int pass = 0; pass < 3; ++pass) {
        if (pass == 1 && !refined) continue;
        uint16_t q0 = quantize(e0), q1 = quantize(e1);
        if (pass == 2) std::tie(q0, q1) = between();
        if (q0 < q1) std::swap(q0, q1);
        int p[4][3];
        expand(q0, p[0]);
        expand(q1, p[1]);
        for (int k = 0; k < 3; ++k) {
            p[2][k] = (2 * p[0][k] + p[1][k]) / 3;
            p[3][k] = (p[0][k] + 2 * p[1][k]) / 3;
        }
        uint32_t picks = 0;
        int index[16], error = 0;
        for (int i = 0; i < 16; ++i) {
            int best = 0, best_d = 1 << 30;
            for (int j = 0; j < (q0 == q1 ? 1 : 4); ++j) {
                int d = 0;
                for (int k = 0; k < 3; ++k) d += (px[i][k] - p[j][k]) * (px[i][k] - p[j][k]);
                if (d < best_d) {
                    best_d = d;
                    best = j;
                }
            }
            index[i] = best;
            picks |= uint32_t(best) << (2 * i);
            error += best_d;
        }
        if (pass == 2 ? error < least : error <= least) {
            least = error;
            c0 = q0;
            c1 = q1;
            bits = picks;
        }
        if (pass > 0 || q0 == q1) continue;
        // Least-squares endpoints for the chosen palette weights.
        const float weight[4] = {1.f, 0.f, 2.f / 3.f, 1.f / 3.f};
        float aa = 0, bb = 0, ab = 0, ax[3] = {0, 0, 0}, bx[3] = {0, 0, 0};
        for (int i = 0; i < 16; ++i) {
            const float a = weight[index[i]], b = 1.f - a;
            aa += a * a; bb += b * b; ab += a * b;
            for (int k = 0; k < 3; ++k) {
                ax[k] += a * px[i][k];
                bx[k] += b * px[i][k];
            }
        }
        const float det = aa * bb - ab * ab;
        if (std::fabs(det) < 1e-6f) continue;
        refined = true;
        for (int k = 0; k < 3; ++k) {
            e0[k] = (ax[k] * bb - bx[k] * ab) / det;
            e1[k] = (bx[k] * aa - ax[k] * ab) / det;
        }
    }
    out[0] = uint8_t(c0 & 0xFF);
    out[1] = uint8_t(c0 >> 8);
    out[2] = uint8_t(c1 & 0xFF);
    out[3] = uint8_t(c1 >> 8);
    for (int b = 0; b < 4; ++b) out[4 + b] = uint8_t(bits >> (8 * b));
}

// BC1 with selectable storage transfer with a
// full linear-light box-filtered chain down to a 4-texel side.
inline TextureData encode_linear_bc1(const std::string& name, std::vector<float> rgb, int w, int h,
                                    float (*stored)(float) = vita::xbox_linear_to_gamma) {
    if (w < 4 || h < 4 || (w & (w - 1)) || (h & (h - 1)) || rgb.size() != size_t(w) * h * 3)
        throw std::invalid_argument(name + ": invalid linear RGB image for BC1");
    TextureData tex;
    tex.name = tex.path = name;
    tex.class_name = "Texture2D";
    tex.format = TextureFormat::DXT1;
    tex.width = w;
    tex.height = h;
    tex.srgb = true;
    tex.hardware_srgb = stored == linear_to_srgb;
    tex.tfc_name = "None";
    while (true) {
        TextureMip mip;
        mip.width = w;
        mip.height = h;
        mip.data.reserve(size_t(w) * h / 2);
        for (int by = 0; by < h; by += 4)
            for (int bx = 0; bx < w; bx += 4) {
                uint8_t px[16][3];
                for (int y = 0; y < 4; ++y)
                    for (int x = 0; x < 4; ++x)
                        for (int k = 0; k < 3; ++k) {
                            const float c = rgb[(size_t(by + y) * size_t(w) + size_t(bx + x)) * 3 + size_t(k)];
                            px[y * 4 + x][k] = uint8_t(std::lround(stored(c) * 255.0f));
                        }
                uint8_t block[8];
                encode_bc1_block(px, block);
                mip.data.insert(mip.data.end(), block, block + 8);
            }
        mip.bulk_count = mip.bulk_size = int32_t(mip.data.size());
        tex.mips.push_back(std::move(mip));
        if (w <= 4 || h <= 4) break;
        const int nw = w / 2, nh = h / 2;
        std::vector<float> next(size_t(nw) * size_t(nh) * 3);
        for (int y = 0; y < nh; ++y)
            for (int x = 0; x < nw; ++x)
                for (int k = 0; k < 3; ++k) {
                    auto at = [&](int yy, int xx) { return rgb[(size_t(yy) * size_t(w) + size_t(xx)) * 3 + size_t(k)]; };
                    next[(size_t(y) * size_t(nw) + size_t(x)) * 3 + size_t(k)] =
                        0.25f * (at(2 * y, 2 * x) + at(2 * y, 2 * x + 1) + at(2 * y + 1, 2 * x) + at(2 * y + 1, 2 * x + 1));
                }
        rgb = std::move(next);
        w = nw;
        h = nh;
    }
    return tex;
}

}  // namespace amr
