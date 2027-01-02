// Shades a cooked scene from a camera of the PC game, in linear light, and
// compares it with the capture of that camera, one surface at a time. It
// reproduces the material and light data, not the GXM shaders: a green check
// says that the cooked data is right, not that the console draws it well.
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include "core/me_beam.h"
#include "core/me_waves.h"
#include "core/mesh.h"
#include "core/texture.h"
#include "me_view_grade.h"
#include "vita/decal.h"
#include "vita/scene_file.h"

namespace amr::me::image_check {

// The exposure and the exponent come from the tone mapping pass of the PC
// game while it drew the capture, so exposure adaptation plays no part here.
struct Camera {
    std::string zone, name;
    float eye[3]{}, yaw = 0, pitch = 0;  // radians
    float fov = 90;                      // horizontal, degrees
    float exposure = 1, gamma = 2.2f;
};

struct Texels {
    int w = 0, h = 0;
    std::vector<float> rgba;  // linear
    bool srgb = false;        // as stored
    void sample(float u, float v, float out[4]) const {
        if (!w || !h) { std::fill_n(out, 4, 1.f); return; }
        const int x = std::min(w - 1, int((u - std::floor(u)) * w));
        const int y = std::min(h - 1, int((v - std::floor(v)) * h));
        std::memcpy(out, &rgba[size_t(y * w + x) * 4], 4 * sizeof(float));
    }
};

inline float encode_srgb(float x) { return x <= .0031308f ? x * 12.92f : 1.055f * std::pow(x, 1 / 2.4f) - .055f; }

inline bool decode_texels(const TextureData& tex, Texels* out, std::string* why) {
    if (tex.mips.empty()) { *why = "no mip"; return false; }
    const auto& mip = tex.mips[0];
    out->w = mip.width;
    out->h = mip.height;
    out->srgb = tex.srgb;
    out->rgba.resize(size_t(out->w) * out->h * 4);
    if (tex.format == TextureFormat::RGB9E5) {
        if (mip.data.size() < size_t(out->w) * out->h * 4) { *why = "short mip"; return false; }
        for (size_t i = 0; i < size_t(out->w) * out->h; ++i) {
            uint32_t v;
            std::memcpy(&v, mip.data.data() + i * 4, 4);
            decode_rgb9e5(v, &out->rgba[i * 4]);
            out->rgba[i * 4 + 3] = 1;
        }
        return true;
    }
    std::vector<uint8_t> raw;
    if (!decode_texture_mip(mip, tex.format, &raw, why)) return false;
    float linear[256];
    for (int i = 0; i < 256; ++i) {
        const float x = i / 255.f;
        linear[i] = !tex.srgb ? x : x <= .04045f ? x / 12.92f : std::pow((x + .055f) / 1.055f, 2.4f);
    }
    for (size_t i = 0; i < out->rgba.size() && i < raw.size(); ++i)
        out->rgba[i] = i % 4 == 3 ? raw[i] / 255.f : linear[raw[i]];
    return true;
}

struct Layer {
    float depth, rgb[3], alpha;
    int draw;
    char blend;  // o opaque, a alpha, + additive, * modulate, m darken and b brighten by a decal
};

struct Frame {
    int w = 0, h = 0;
    std::vector<float> rgb;                  // linear, before exposure
    std::vector<std::vector<Layer>> layers;  // near to far, down to the first opaque one
    bool complete(int i) const { return !layers[i].empty() && layers[i].back().blend == 'o'; }
};

using TextureSource = std::function<const Texels&(int)>;

inline Frame shade(const vita::SceneData& scene, const TextureSource& texture, const Camera& cam,
                   int width, int height) {
    Frame out;
    out.w = width;
    out.h = height;
    out.rgb.resize(size_t(width) * height * 3);
    out.layers.resize(size_t(width) * height);
    const float tx = std::tan(cam.fov * 3.14159265f / 360), ty = tx * height / width;
    const float cy = std::cos(cam.yaw), sy = std::sin(cam.yaw), cp = std::cos(cam.pitch), sp = std::sin(cam.pitch);
    const float fwd[3] = {cy * cp, sy * cp, sp}, right[3] = {-sy, cy, 0}, up[3] = {-cy * sp, -sy * sp, cp};
    for (const auto& m : scene.materials) if (m.texture_index >= 0) texture(m.texture_index);
    for (const auto& l : scene.lightmaps) if (l.texture_index >= 0) texture(l.texture_index);

    // Each worker owns whole rows, so no pixel is shared.
    std::atomic<int> next{0};
    constexpr int band = 6;
    auto rows = [&] {
        for (int first; (first = next.fetch_add(band)) < height;) {
            const int last = std::min(height, first + band) - 1;
            for (size_t di = 0; di < scene.draws.size(); ++di) {
                const auto& d = scene.draws[di];
                if ((d.flags & vita::kSceneInitiallyHidden) || d.material_index < 0) continue;
                const auto& m = scene.materials[d.material_index];
                const auto* vertices = &scene.vertices[d.first_vertex];
                for (uint32_t t = 0; t + 2 < d.index_count; t += 3) {
                    const vita::SceneVertex* p[3];
                    float c[3][3];
                    int behind = 0;
                    for (int k = 0; k < 3; ++k) {
                        p[k] = vertices + scene.indices[d.first_index + t + k];
                        const float q[3] = {p[k]->x - cam.eye[0], p[k]->y - cam.eye[1], p[k]->z - cam.eye[2]};
                        c[k][0] = (q[0] * right[0] + q[1] * right[1] + q[2] * right[2]) / tx;
                        c[k][1] = (q[0] * up[0] + q[1] * up[1] + q[2] * up[2]) / ty;
                        c[k][2] = q[0] * fwd[0] + q[1] * fwd[1] + q[2] * fwd[2];
                        behind += c[k][2] < 1;
                    }
                    if (behind == 3) continue;
                    int x0 = 0, x1 = width - 1, y0 = first, y1 = last;
                    if (!behind) {
                        float lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f};
                        for (auto& v : c) {
                            const float s[2] = {(v[0] / v[2] + 1) * width / 2, (1 - v[1] / v[2]) * height / 2};
                            for (int k = 0; k < 2; ++k) { lo[k] = std::min(lo[k], s[k]); hi[k] = std::max(hi[k], s[k]); }
                        }
                        if (hi[0] < 0 || lo[0] > width || hi[1] < y0 || lo[1] > y1 + 1) continue;
                        x0 = std::max(x0, int(lo[0])); x1 = std::min(x1, int(hi[0]));
                        y0 = std::max(y0, int(lo[1])); y1 = std::min(y1, int(hi[1]));
                    }
                    float e1[3], e2[3];
                    for (int k = 0; k < 3; ++k) { e1[k] = c[1][k] - c[0][k]; e2[k] = c[2][k] - c[0][k]; }
                    const float o[3] = {-c[0][0], -c[0][1], -c[0][2]};
                    const float g[3] = {o[1] * e1[2] - o[2] * e1[1], o[2] * e1[0] - o[0] * e1[2], o[0] * e1[1] - o[1] * e1[0]};
                    for (int y = y0; y <= y1; ++y) for (int x = x0; x <= x1; ++x) {
                        const float r[3] = {(x + .5f) / width * 2 - 1, 1 - (y + .5f) / height * 2, 1};
                        const float h[3] = {r[1] * e2[2] - r[2] * e2[1], r[2] * e2[0] - r[0] * e2[2], r[0] * e2[1] - r[1] * e2[0]};
                        const float det = e1[0] * h[0] + e1[1] * h[1] + e1[2] * h[2];
                        // The converter normalises winding: a front face is negative.
                        if (std::abs(det) < 1e-12f || (!(m.flags & vita::kMaterialTwoSided) && det > 0)) continue;
                        const float b1 = (o[0] * h[0] + o[1] * h[1] + o[2] * h[2]) / det;
                        const float b2 = (r[0] * g[0] + r[1] * g[1] + r[2] * g[2]) / det;
                        const float depth = (e2[0] * g[0] + e2[1] * g[1] + e2[2] * g[2]) / det;
                        if (b1 < 0 || b2 < 0 || b1 + b2 > 1 || depth < 10) continue;
                        const float w[3] = {1 - b1 - b2, b1, b2};
                        auto mix = [&](uint16_t vita::SceneVertex::*a) {
                            float s = 0;
                            for (int k = 0; k < 3; ++k) s += w[k] * half_to_float(p[k]->*a);
                            return s;
                        };
                        // A decal lies in the plane of its wall, and the depth test sees it a little nearer.
                        Layer layer{d.flags & vita::kSceneDecal ? vita::decal_distance(depth) : depth, {}, 1, int(di), 'o'};
                        if (m.has_depth_gain()) {
                            layer.blend = '*';
                            for (float& v : layer.rgb) v = 1 + m.loi_color[0] * std::max(depth - m.loi_color[1], 0.f);
                        } else if (m.is_beam()) {
                            layer.blend = '+';
                            const auto kind = beam::unpack(m.flags);
                            const auto& image = texture(m.texture_index);
                            const float light = beam::at_pixel(kind,
                                [&](int j, int k) { return k == 0 ? p[j]->x : k == 1 ? p[j]->y : p[j]->z; },
                                [&](int j) { return reinterpret_cast<const uint8_t*>(p[j]) + 12; }, w, cam.eye, depth,
                                [&](int n, float u, float v) {
                                    float s[4];
                                    image.sample(u, v, s);
                                    return s[beam::channel(kind.kind,n)];
                                });
                            for (int k = 0; k < 3; ++k) layer.rgb[k] = m.loi_color[k] * light;
                        } else {
                            float base[4] = {1, 1, 1, 1}, light[3] = {1, 1, 1};
                            const bool textured = m.texture_index >= 0;
                            const float u = mix(&vita::SceneVertex::u), v = mix(&vita::SceneVertex::v);
                            const auto sheet = m.has_added_light() ? waves::read(m.name) : std::nullopt;
                            if (textured && sheet) {
                                for (const auto& s : {sheet->first, sheet->second}) {
                                    float one[4];
                                    texture(m.texture_index).sample(u * s[0], v * s[1], one);  // as they lie at time 0
                                    for (int k = 0; k < 3; ++k) base[k] *= one[k];
                                }
                            } else if (textured) texture(m.texture_index).sample(u, v, base);
                            if ((m.flags & vita::kMaterialMasked) && base[3] < .5f) continue;
                            if (m.flags & vita::kMaterialVertexLight) {
                                for (int k = 0; k < 3; ++k) {
                                    float s = 0;
                                    for (int j = 0; j < 3; ++j) {
                                        uint16_t code;
                                        std::memcpy(&code, reinterpret_cast<const char*>(p[j]) + 16 + 2 * k, 2);
                                        s += w[j] * half_to_float(code);
                                    }
                                    light[k] = std::pow(std::max(s, 0.f), 2.2f);
                                }
                            } else if (d.lightmap_index >= 0) {
                                const auto& l = scene.lightmaps[d.lightmap_index];
                                float s[4];
                                texture(l.texture_index).sample(mix(&vita::SceneVertex::u2) * l.uv_scale[0] + l.uv_bias[0],
                                                                mix(&vita::SceneVertex::v2) * l.uv_scale[1] + l.uv_bias[1], s);
                                std::copy_n(s, 3, light);
                            }
                            // The vertex-lit shader multiplies encoded colours, by the gain too.
                            const float gain = m.flags & vita::kMaterialVertexLight ? std::pow(m.diffuse_gain(), 2.2f) : m.diffuse_gain();
                            for (int k = 0; k < 3; ++k)
                                layer.rgb[k] = m.has_added_light() ? base[k] * m.loi_color[k] :
                                               base[k] * m.base_color(k, textured) * gain * light[k];
                            if (m.flags & vita::kMaterialAdditive) layer.blend = '+';
                            else if (vita::multiplies_frame(m, d)) {
                                // The picture holds the root of the factor, and for a decal that brightens a part of it in the alpha.
                                const bool brightens = d.flags & vita::kSceneDecalBrightens;
                                layer.blend = brightens ? 'b' : 'm';
                                for (int k = 0; k < 3; ++k)
                                    layer.rgb[k] = (texture(m.texture_index).srgb ? encode_srgb(base[k]) : base[k]) + (brightens ? base[3] : 0.f);
                            } else if (m.flags & vita::kMaterialModulate) layer.blend = '*';
                            else if (m.flags & vita::kMaterialTranslucent) {
                                layer.blend = 'a';
                                layer.alpha = m.sampled_opacity(base[3]);
                            }
                        }
                        out.layers[size_t(y) * width + x].push_back(layer);
                    }
                }
            }
            for (int i = first * width; i < (last + 1) * width; ++i) {
                auto& l = out.layers[i];
                std::sort(l.begin(), l.end(), [](const Layer& a, const Layer& b) { return a.depth < b.depth; });
                for (size_t n = 0; n < l.size(); ++n) if (l[n].blend == 'o') { l.resize(n + 1); break; }
                float* rgb = &out.rgb[size_t(i) * 3];
                for (size_t n = l.size(); n-- > 0;) for (int k = 0; k < 3; ++k) {
                    const float s = l[n].rgb[k];
                    if (l[n].blend == 'm' || l[n].blend == 'b') {  // on the exposed colour of the 8-bit frame, as the console does it
                        const float frame = beam::encode(rgb[k] * cam.exposure);
                        rgb[k] = beam::decode(l[n].blend == 'm' ? vita::darken_frame(frame, s) : vita::brighten_frame(frame, s)) / cam.exposure;
                        continue;
                    }
                    rgb[k] = l[n].blend == 'o' ? s : l[n].blend == '+' ? rgb[k] + s : l[n].blend == '*' ? rgb[k] * s :
                             s * l[n].alpha + rgb[k] * (1 - l[n].alpha);
                }
            }
        }
    };
    std::vector<std::thread> pool;
    for (unsigned i = 0; i < std::clamp(std::thread::hardware_concurrency(), 1u, 12u); ++i) pool.emplace_back(rows);
    for (auto& t : pool) t.join();
    return out;
}

// The game draws its haze after the scene, by the depth of the solid surface: glass in front takes the haze of what is behind it.
inline void add_haze(const MeHaze& haze, const Camera& cam, Frame& frame) {
    if (!haze.shown()) return;
    const HazeRays rays(haze, cam, frame.w, frame.h);
    for (int i = 0; i < frame.w * frame.h; ++i)
        rays.add(i % frame.w, i / frame.w, frame.complete(i) ? &frame.layers[i].back().depth : nullptr, &frame.rgb[size_t(i) * 3]);
}

struct Surface {
    std::string material;
    int pixels = 0;
    float error = 0;  // mean over its draws of the largest channel difference
    float pc[3]{}, ours[3]{};  // display values, 0..1
    std::string through;  // for a surface seen through others, the commonest stack
};

// The nearest surface owns a pixel. Pixels beside another draw are left out,
// since the PC filters and blurs edges, and so are those without anything
// opaque behind them: the sky is not part of a scene.
// `grade`: the colour curve of the PC at the camera. Without it the picture ends with the exponent.
inline std::vector<Surface> compare(const vita::SceneData& scene, const Frame& frame, const Camera& cam,
                                    const std::vector<float>& pc, int min_pixels, const MePostSettings* grade = nullptr) {
    struct Sum { int n = 0; double pc[3]{}, ours[3]{}; };
    std::map<int, Sum> draws;
    std::map<std::string, std::map<std::string, int>> stacks;
    auto name = [&](int draw) { return scene.materials[scene.draws[draw].material_index].name; };
    auto owner = [&](int x, int y) { return frame.complete(y * frame.w + x) ? frame.layers[y * frame.w + x][0].draw : -1; };
    for (int y = 1; y + 1 < frame.h; ++y) for (int x = 1; x + 1 < frame.w; ++x) {
        const int d = owner(x, y), i = y * frame.w + x;
        if (d < 0 || owner(x - 1, y) != d || owner(x + 1, y) != d || owner(x, y - 1) != d || owner(x, y + 1) != d) continue;
        auto& s = draws[d];
        ++s.n;
        const float* light = &frame.rgb[size_t(i) * 3];
        float shown[3];
        if (grade) graded(*grade, light, cam.exposure, cam.gamma, shown);
        else for (int k = 0; k < 3; ++k) shown[k] = std::pow(std::clamp(light[k] * cam.exposure, 0.f, 1.f), 1 / cam.gamma);
        for (int k = 0; k < 3; ++k) {
            s.pc[k] += pc[size_t(i) * 3 + k];
            s.ours[k] += shown[k];
        }
        if (frame.layers[i].size() > 1) {
            std::string stack;
            for (const auto& l : frame.layers[i]) stack += (stack.empty() ? "" : " > ") + name(l.draw);
            ++stacks[name(d)][stack];
        }
    }
    std::map<std::string, Surface> out;
    for (const auto& [d, s] : draws) {
        auto& o = out[name(d)];
        float worst = 0;
        for (int k = 0; k < 3; ++k) {
            worst = std::max(worst, float(std::abs(s.pc[k] - s.ours[k]) / s.n));
            o.pc[k] += float(s.pc[k]);
            o.ours[k] += float(s.ours[k]);
        }
        o.pixels += s.n;
        o.error += worst * s.n;
    }
    std::vector<Surface> result;
    for (auto& [material, s] : out) {
        if (s.pixels < min_pixels) continue;
        s.material = material;
        s.error /= s.pixels;
        for (int k = 0; k < 3; ++k) { s.pc[k] /= s.pixels; s.ours[k] /= s.pixels; }
        int best = 0;
        for (const auto& [stack, n] : stacks[material]) if (n > best) { best = n; s.through = stack; }
        result.push_back(s);
    }
    std::sort(result.begin(), result.end(), [](const Surface& a, const Surface& b) { return a.error > b.error; });
    return result;
}

}  // namespace amr::me::image_check
