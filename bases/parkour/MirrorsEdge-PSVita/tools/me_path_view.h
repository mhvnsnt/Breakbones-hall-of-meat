// Draws a cooked scene from a camera that moves, with the geometry that the
// console would send to its GPU at that moment: the same vertices
// (batch_irradiance_scene), the same draw list and indices (SceneLodStream),
// the same mip and bilinear filters. A still camera at full detail cannot show
// a fault that comes with a level of detail or a mip.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include "core/me_beam.h"
#include "core/me_waves.h"
#include "core/mesh.h"
#include "core/texture.h"
#include "me_texture_sample.h"
#include "vita/beam_sides.h"
#include "vita/decal.h"
#include "vita/scene_batch.h"
#include "vita/scene_file.h"
#include "vita/scene_lod_stream.h"
#include "vita/second_view.h"

namespace amr::me::path_view {

struct View {
    std::string zone, name;
    float eye[3]{}, yaw = 0, pitch = 0;  // radians
    float fov = 85.424f;                 // horizontal, degrees
    float exposure = 1, gamma = 2;
    bool true_depth = false;  // beams of light fade before the surface behind them, not before the measured room
    double seconds = 0;       // place of the moving noise in shafts of light
    float roll = 0;           // radians
    bool mirrored = false;    // what the eye sees in the mirror below, with nothing that is behind it
    float mirror_n[3]{}, mirror_d = 0;
    bool beam_backs = false;  // draws beams from behind too where they are dark, as beam_backs.flag does
};

// One pixel of one triangle of a beam (core/me_beam.h) that no opaque surface hides: what the fragment program runs for.
struct BeamFragment {
    size_t pixel;
    const vita::SceneDraw& draw;
    const vita::SceneMaterial& material;
    const uint32_t* corner;
    const float* weight;
    float depth, light;  // light before colour and exposure
    bool back;           // the triangle turns its other side to the eye
    const float* sample; // the two texels that it read
};
using BeamSeen = std::function<void(const BeamFragment&)>;

// One pixel that shows a picture, not a light page: how many texels of its largest level one console pixel steps over,
// along the longer side, which picks the level, and along the shorter one. Under one the picture is stretched.
struct TextureFragment {
    size_t pixel;
    int draw;  // in the geometry of the view
    float longer, shorter;
    bool blended;
};
using TextureSeen = std::function<void(const TextureFragment&)>;

// Times the pull of the console. A larger one shows the pixels where a decal loses against its own wall.
inline float decal_pull = 1;
// Multiply the light itself, as the PC does, in place of the short form of the console.
inline bool decals_exact = false;

// Hardware sRGB taps are linear here. Only legacy colour needs decoding after filtering.
struct Chain {
    struct Level { int w, h; std::vector<float> rgba; };
    std::vector<Level> levels;
    bool srgb = false, clamp_v = false;

    void bilinear(const Level& l, float u, float v, float out[4], bool clamp = false) const {
        const float x = u * l.w - .5f, y = v * l.h - .5f, fx = x - std::floor(x), fy = y - std::floor(y);
        const auto wrap = [](int i, int n) { i %= n; return i < 0 ? i + n : i; };
        const auto address = [&](int i) { return clamp ? std::clamp(i, 0, l.w - 1) : wrap(i, l.w); };
        const int x0 = address(int(std::floor(x))), x1 = address(int(std::floor(x)) + 1);
        int y0 = int(std::floor(y)), y1 = y0 + 1;
        if (clamp || clamp_v) { y0 = std::clamp(y0, 0, l.h - 1); y1 = std::clamp(y1, 0, l.h - 1); }
        else { y0 = wrap(y0, l.h); y1 = wrap(y1, l.h); }
        for (int k = 0; k < 4; ++k) {
            const auto at = [&](int px, int py) { return l.rgba[(size_t(py) * l.w + px) * 4 + k]; };
            out[k] = (at(x0, y0) * (1 - fx) + at(x1, y0) * fx) * (1 - fy) + (at(x0, y1) * (1 - fx) + at(x1, y1) * fx) * fy;
        }
    }
    // du, dv: change of the coordinates over one console pixel, both directions.
    void sample(float u, float v, const float du[2], const float dv[2], float out[4], bool clamp = false) const {
        if (levels.empty()) { std::fill_n(out, 4, 1.f); return; }
        const auto& top = levels.front();
        float span = 0;
        for (int i = 0; i < 2; ++i) span = std::max(span, std::hypot(du[i] * top.w, dv[i] * top.h));
        const float level = std::clamp(std::log2(std::max(span, 1e-6f)), 0.f, float(levels.size() - 1));
        const int a = int(level), b = std::min(a + 1, int(levels.size()) - 1);
        bilinear(levels[a], u, v, out, clamp);
        if (b == a) return;
        float far_[4];
        bilinear(levels[b], u, v, far_, clamp);
        for (int k = 0; k < 4; ++k) out[k] += (far_[k] - out[k]) * (level - a);
    }
};

// Curve of the console programs for the colour of a texture (decodeXbox in shaders/tex_lit_f.cg).
inline float decode_srgb(float x) {
    return std::max({x * 255 / 1023, x * 510 / 1023 - 64 / 1023.f, x * (387 * 255.f / (96 * 1023)) - 259 / 1023.f,
                     x * (508 * 255.f / (63 * 1023)) + 1 - 508 * 255.f / (63 * 1023)});
}

inline bool read_chain(const TextureData& tex, Chain* out, std::string* why) {
    out->srgb = tex.shader_gamma();
    out->clamp_v = tex.clamp_v;
    for (const auto& mip : tex.mips) {
        Chain::Level l{mip.width, mip.height, {}};
        l.rgba.resize(size_t(l.w) * l.h * 4);
        if (tex.format == TextureFormat::RGB9E5) {
            if (mip.data.size() < size_t(l.w) * l.h * 4) { *why = "short mip"; return false; }
            for (size_t i = 0; i < size_t(l.w) * l.h; ++i) {
                uint32_t v;
                std::memcpy(&v, mip.data.data() + i * 4, 4);
                decode_rgb9e5(v, &l.rgba[i * 4]);
                l.rgba[i * 4 + 3] = 1;
            }
        } else {
            std::vector<uint8_t> raw;
            if (!decode_texture_mip(mip, tex.format, &raw, why)) return false;
            if (raw.size() < l.rgba.size()) { *why = "short mip"; return false; }
            for (size_t i = 0; i < l.rgba.size(); ++i)
                l.rgba[i] = tex.hardware_srgb && i%4 != 3 ? pc_srgb_sample(raw[i]) : raw[i] / 255.f;
        }
        out->levels.push_back(std::move(l));
    }
    if (out->levels.empty()) { *why = "no mip"; return false; }
    return true;
}


// Draw list and 16-bit indices, relative to the first vertex of each draw.
struct Geometry {
    std::vector<vita::SceneDraw> draws;
    std::vector<uint16_t> indices;
};

struct Picture {
    int w = 0, h = 0;
    std::vector<float> rgb;       // linear, before exposure, blended surfaces included
    std::vector<uint8_t> added;   // an additive surface is in front
    std::vector<float> light;     // light map or vertex light of the opaque surface
    std::vector<int32_t> vertex;  // a vertex of the opaque triangle, -1 for the sky
    std::vector<float> depth;
    std::vector<uint8_t> covered; // something blended is in front
    float at(const View& v, size_t pixel, int k) const {
        return std::pow(std::clamp(rgb[pixel * 3 + k] * v.exposure, 0.f, 1.f), 1 / v.gamma);
    }
};

using Textures = std::function<const Chain&(int)>;

// The picture of a mirror on the surfaces that show it, as tex_mirror_f.cg adds it.
struct Reflection {
    const Picture& picture;       // of the same view, mirrored, of any size
    std::vector<int> factor;      // by material: the one whose image the picture is multiplied by, -1 for the others
    bool lit = false;
    std::vector<uint8_t>* worn = nullptr;  // the pixels that show it
};

// One thread. `scene` has passed through batch_irradiance_scene.
inline Picture draw(const vita::SceneData& scene, const Geometry& geometry, const Textures& texture,
                    const View& view, int width, int height, float console_width = 960, const BeamSeen& beam_seen = {},
                    const TextureSeen& texture_seen = {}, const Reflection* reflection = nullptr) {
    using namespace vita;
    Picture out;
    out.w = width;
    out.h = height;
    const size_t pixels = size_t(width) * height;
    out.rgb.assign(pixels * 3, 0);
    out.light.assign(pixels * 3, 0);
    out.added.assign(pixels, 0);
    out.vertex.assign(pixels, -1);
    out.depth.assign(pixels, INFINITY);
    out.covered.assign(pixels, 0);
    const float tx = std::tan(view.fov * 3.14159265f / 360), ty = tx * height / width;
    const float cy = std::cos(view.yaw), sy = std::sin(view.yaw), cp = std::cos(view.pitch), sp = std::sin(view.pitch);
    const float fwd[3] = {cy * cp, sy * cp, sp};
    float right[3] = {-sy, cy, 0}, up[3] = {-cy * sp, -sy * sp, cp};
    for (int k = 0; k < 3; ++k) {
        const float r = right[k], u = up[k];
        right[k] = std::cos(view.roll) * r - std::sin(view.roll) * u;
        up[k] = std::cos(view.roll) * u + std::sin(view.roll) * r;
    }
    float eye[3], behind_mirror[4]{};  // the eye among the things, and the depth of the mirror along a ray
    const auto side = [&](const float* p) {
        return view.mirror_n[0] * p[0] + view.mirror_n[1] * p[1] + view.mirror_n[2] * p[2] - view.mirror_d;
    };
    for (int k = 0; k < 3; ++k) eye[k] = view.eye[k] - (view.mirrored ? 2 * side(view.eye) * view.mirror_n[k] : 0.f);
    if (view.mirrored) {
        const auto along = [&](const float* a) { return a[0] * view.mirror_n[0] + a[1] * view.mirror_n[1] + a[2] * view.mirror_n[2]; };
        behind_mirror[0] = along(right) * tx, behind_mirror[1] = along(up) * ty, behind_mirror[2] = along(fwd);
        behind_mirror[3] = -side(view.eye);
    }
    std::vector<float> seen(scene.vertices.size() * 3);
    for (size_t i = 0; i < scene.vertices.size(); ++i) {
        const auto& v = scene.vertices[i];
        const float place[3] = {v.x, v.y, v.z}, away = view.mirrored ? 2 * side(place) : 0.f;
        float q[3];
        for (int k = 0; k < 3; ++k) q[k] = place[k] - away * view.mirror_n[k] - view.eye[k];
        float* c = &seen[i * 3];
        c[0] = (q[0] * right[0] + q[1] * right[1] + q[2] * right[2]) / tx;
        c[1] = (q[0] * up[0] + q[1] * up[1] + q[2] * up[2]) / ty;
        c[2] = q[0] * fwd[0] + q[1] * fwd[1] + q[2] * fwd[2];
    }

    struct Hit { int draw = -1; uint32_t corner[3]{}; };
    // 'o' opaque, 'a' alpha, '*' multiply, 'm' darken and 'b' brighten by a decal, '+' linear light, 'd' the old additive at a fixed dim strength.
    struct Layer { float depth, rgb[3], alpha; char blend; };
    std::vector<Hit> hits(pixels);
    std::vector<std::vector<Layer>> layers(pixels);

    struct Plane {  // barycentric weights on the ray of any pixel, inside the triangle or not
        float e1[3], e2[3], o[3], g[3];
        bool at(float rx, float ry, float w[3], float* depth, float* facing) const {
            const float r[3] = {rx, ry, 1};
            const float h[3] = {r[1] * e2[2] - r[2] * e2[1], r[2] * e2[0] - r[0] * e2[2], r[0] * e2[1] - r[1] * e2[0]};
            const float det = e1[0] * h[0] + e1[1] * h[1] + e1[2] * h[2];
            if (std::abs(det) < 1e-12f) return false;
            w[1] = (o[0] * h[0] + o[1] * h[1] + o[2] * h[2]) / det;
            w[2] = (r[0] * g[0] + r[1] * g[1] + r[2] * g[2]) / det;
            w[0] = 1 - w[1] - w[2];
            *depth = (e2[0] * g[0] + e2[1] * g[1] + e2[2] * g[2]) / det;
            *facing = det;
            return true;
        }
    };
    const auto plane = [&](const uint32_t v[3]) {
        const float *a = &seen[size_t(v[0]) * 3], *b = &seen[size_t(v[1]) * 3], *c = &seen[size_t(v[2]) * 3];
        Plane p;
        for (int k = 0; k < 3; ++k) { p.e1[k] = b[k] - a[k]; p.e2[k] = c[k] - a[k]; p.o[k] = -a[k]; }
        const auto &o = p.o, &e1 = p.e1;
        p.g[0] = o[1] * e1[2] - o[2] * e1[1]; p.g[1] = o[2] * e1[0] - o[0] * e1[2]; p.g[2] = o[0] * e1[1] - o[1] * e1[0];
        return p;
    };
    const auto ray = [&](float x, float y, float r[2]) { r[0] = x / width * 2 - 1; r[1] = 1 - y / height * 2; };
    const float step = float(width) / console_width;  // one console pixel, in our pixels

    // Colour, light and alpha of a surface at a pixel.
    const auto shade = [&](const SceneDraw& d, const SceneMaterial& m, const uint32_t v[3], const Plane& p, int x, int y,
                           const float w[3], float depth, float rgb[3], float light[3], float* alpha, char* blend, bool back = false, float* steps = nullptr) {
        *alpha = 1;
        *blend = 'o';
        std::fill_n(light, 3, 1.f);
        if (m.has_depth_gain()) {
            *blend = '*';
            for (int k = 0; k < 3; ++k) rgb[k] = 1 + m.loi_color[0] * std::max(depth - m.loi_color[1], 0.f);
            return true;
        }
        if (m.is_beam()) {
            *blend = '+';
            const auto& chain = texture(m.texture_index);
            const auto kind = me::beam::unpack(m.flags);
            const float* behind = view.true_depth ? &out.depth[size_t(y) * width + x] : nullptr;
            float read[2]{};
            const float x_ = me::beam::at_pixel(kind,
                [&](int j, int k) { const auto& q = scene.vertices[v[j]]; return k == 0 ? q.x : k == 1 ? q.y : q.z; },
                [&](int j) { return reinterpret_cast<const uint8_t*>(&scene.vertices[v[j]]) + 12; }, w, eye, depth,
                [&](int layer, float s, float t) {
                    float texel[4];
                    chain.bilinear(chain.levels.front(), s, t, texel);
                    return read[layer] = texel[me::beam::channel(kind.kind,layer)];
                }, me::beam::scroll(view.seconds), behind);
            for (int k = 0; k < 3; ++k) rgb[k] = m.loi_color[k] * x_;
            if (beam_seen) beam_seen({size_t(y) * width + x, d, m, v, w, depth, x_, back, read});
            return true;
        }
        float near_[2][3];  // weights one console pixel to the right and below
        for (int i = 0; i < 2; ++i) {
            float r[2], z, f;
            ray(x + .5f + (i ? 0 : step), y + .5f + (i ? step : 0), r);
            if (!p.at(r[0], r[1], near_[i], &z, &f)) std::copy_n(w, 3, near_[i]);
        }
        if (m.surface && m.surface->water) {
            const auto& water = *m.surface->water;
            float uv[3][4]{}, to_eye[3]{}, z = 0;
            for (int j = 0; j < 3; ++j) {
                const auto& q = scene.vertices[v[j]];
                const float dx = view.eye[0]-q.x, dy = view.eye[1]-q.y, dz = view.eye[2]-q.z;
                to_eye[0] += w[j]*dx; to_eye[1] += w[j]*dy; to_eye[2] += w[j]*dz;
                z += w[j]*(dx*(q.nx/127.5f-1) + dy*(q.ny/127.5f-1) + dz*(q.nz/127.5f-1));
                const float coord[] = {half_to_float(q.u), half_to_float(q.v), half_to_float(q.u2), half_to_float(q.v2)};
                for (int k = 0; k < 4; ++k) {
                    uv[0][k] += w[j]*coord[k];
                    for (int n = 0; n < 2; ++n) uv[n+1][k] += near_[n][j]*coord[k];
                }
            }
            float sample[6][4];
            for (int i = 0; i < 6; ++i) {
                const auto& chain = texture(water.image[i ? i-1 : 0]);
                const auto a = water.at(i, float(view.seconds));
                const int u = i == 4 ? 0 : 2;
                float du[2], dv[2];
                for (int n = 0; n < 2; ++n) {
                    du[n] = (uv[n+1][u]-uv[0][u])*a[0];
                    dv[n] = (uv[n+1][u+1]-uv[0][u+1])*a[1];
                }
                chain.sample(uv[0][u]*a[0]+a[2], uv[0][u+1]*a[1]+a[3], du, dv, sample[i]);
                if (chain.srgb) for (int k = 0; k < 3; ++k) sample[i][k] = decode_srgb(sample[i][k]);
            }
            const float length = std::sqrt(to_eye[0]*to_eye[0]+to_eye[1]*to_eye[1]+to_eye[2]*to_eye[2]);
            *alpha = water.coverage(z/std::max(length, 1e-6f), sample[5][0], sample[4][0], sample[3][0], sample[2][0], m.opacity());
            for (int k = 0; k < 3; ++k) rgb[k] = water.color[k] + 2*sample[0][k]*sample[1][k];
            *blend = 'w';
            return *alpha != 0;
        }
        float base[4] = {1, 1, 1, 1}, encoded[3] = {1, 1, 1};
        const bool textured = m.texture_index >= 0;
        if (textured) {
            const auto uv = [&](const float q[3], int k) {
                float s = 0;
                for (int j = 0; j < 3; ++j) s += q[j] * half_to_float(k ? scene.vertices[v[j]].v : scene.vertices[v[j]].u);
                return s;
            };
            const auto& chain = texture(m.texture_index);
            const float u0 = uv(w, 0), v0 = uv(w, 1);
            const float du[2] = {uv(near_[0], 0) - u0, uv(near_[1], 0) - u0}, dv[2] = {uv(near_[0], 1) - v0, uv(near_[1], 1) - v0};
            const auto stepped = [&](const float su[2], const float sv[2]) {
                if (!steps || chain.levels.empty()) return;
                const auto& top = chain.levels.front();
                const float a[2] = {su[0] * top.w, sv[0] * top.h}, b[2] = {su[1] * top.w, sv[1] * top.h};
                const float sum = a[0] * a[0] + a[1] * a[1] + b[0] * b[0] + b[1] * b[1], area = a[0] * b[1] - a[1] * b[0];
                const float half = std::sqrt(std::max(0.f, sum * sum / 4 - area * area));
                const float most = std::sqrt(sum / 2 + half), least = std::sqrt(std::max(0.f, sum / 2 - half));
                // Of two reads of one picture, the one with the smaller steps asks for the larger picture.
                if (steps[0] > 0 && steps[0] <= most) return;
                steps[0] = most, steps[1] = least;
            };
            if (const auto sheet = m.has_added_light() ? me::waves::read(m.name) : std::nullopt) {
                for (const auto& side : {sheet->first, sheet->second}) {
                    const auto now = me::waves::placed(side, view.seconds);
                    const float su[2] = {du[0] * now[0], du[1] * now[0]}, sv[2] = {dv[0] * now[1], dv[1] * now[1]};
                    float one[4];
                    chain.sample(u0 * now[0] + now[2], v0 * now[1] + now[3], su, sv, one);
                    stepped(su, sv);
                    for (int k = 0; k < 3; ++k) base[k] *= chain.srgb ? decode_srgb(one[k]) : one[k];
                }
            } else {
                chain.sample(u0, v0, du, dv, base);
                stepped(du, dv);
                std::copy_n(base, 3, encoded);
                if (chain.srgb) for (int k = 0; k < 3; ++k) base[k] = decode_srgb(base[k]);
                if (m.fade_texture >= 0 && m.fade_weight > 0) {
                    const auto& next = texture(m.fade_texture);
                    float b[4];
                    next.sample(u0, v0, du, dv, b);
                    for (int k = 0; k < 3; ++k)
                        base[k] += m.fade_weight * ((next.srgb ? decode_srgb(b[k]) : b[k]) - base[k]);
                }
            }
        }
        if ((m.flags & kMaterialMasked) && base[3] < .5f) return false;
        if (m.depth_emission()) {
            const auto& e=m.surface->emission;
            const auto sample = [&](int image, bool second, float out[4]) {
                const auto uv = [&](const float* weights, int axis) {
                    float value = 0;
                    for (int j = 0; j < 3; ++j) {
                        const auto& a = scene.vertices[v[j]];
                        value += weights[j] * half_to_float(second ? (axis ? a.v2 : a.u2) : (axis ? a.v : a.u));
                    }
                    return value;
                };
                const float u = uv(w,0), t = uv(w,1);
                const float du[] = {uv(near_[0],0) - u, uv(near_[1],0) - u};
                const float dt[] = {uv(near_[0],1) - t, uv(near_[1],1) - t};
                texture(image).sample(u,t,du,dt,out);
            };
            float other[4], extra[4]{};
            sample(e.texture, true, other);
            if (e.addition >= 0) sample(e.addition, false, extra);
            for (int k=0;k<3;++k) {
                float code=0;
                for (int j=0;j<3;++j) {
                    const auto& a=scene.vertices[v[j]];
                    code+=w[j]*(k==0 ? a.nx : k==1 ? a.ny : a.nz)/255.f;
                }
                light[k]=std::pow(std::max(0.f,code),2.2f);
            }
            for (int k=0;k<3;++k) rgb[k]=e.shade(base[k],decode_srgb(other[k]),light[k],depth,decode_srgb(extra[k]));
            return true;
        }
        if (m.flags & kMaterialVertexLight) {
            for (int k = 0; k < 3; ++k) {
                float s = 0;
                for (int j = 0; j < 3; ++j) {
                    uint16_t code;
                    std::memcpy(&code, reinterpret_cast<const char*>(&scene.vertices[v[j]]) + 16 + 2 * k, 2);
                    s += w[j] * half_to_float(code);
                }
                light[k] = std::pow(std::max(s, 0.f), 2.2f);
            }
        } else if (d.lightmap_index >= 0) {
            float uv[2]{};
            for (int j = 0; j < 3; ++j) {
                float s[2];
                std::memcpy(s, reinterpret_cast<const char*>(&scene.vertices[v[j]]) + 16, sizeof s);
                uv[0] += w[j] * s[0];
                uv[1] += w[j] * s[1];
            }
            float s[4];
            const auto& chain = texture(scene.lightmaps[d.lightmap_index].texture_index);
            chain.bilinear(chain.levels.front(), uv[0], uv[1], s);
            std::copy_n(s, 3, light);
        }
        // The vertex-lit shader multiplies encoded colours, by the gain too.
        const float gain = m.flags & kMaterialVertexLight ? std::pow(m.diffuse_gain(), 2.2f) : m.diffuse_gain();
        for (int k = 0; k < 3; ++k) rgb[k] = base[k] * m.base_color(k, textured) * gain * light[k];
        if (m.has_added_light()) {
            *blend = '+';
            for (int k = 0; k < 3; ++k) rgb[k] = base[k] * m.loi_color[k];
        } else if (m.flags & kMaterialAdditive) *blend = 'd';
        else if (m.flags & kMaterialModulate) {
            *blend = '*';
            // shaders/tex_decal_f: the picture holds the root of the factor.
            if (multiplies_frame(m, d)) {
                *blend = d.flags & kSceneDecalBrightens ? 'b' : 'm';
                for (int k = 0; k < 3; ++k) rgb[k] = encoded[k] + (d.flags & kSceneDecalBrightens ? base[3] : 0.f);
            }
        }
        else if (m.flags & kMaterialTranslucent) {
            *blend = 'a';
            *alpha = m.sampled_opacity(base[3]);
        }
        return true;
    };

    for (int pass = 0; pass < 2; ++pass) for (size_t di = 0; di < geometry.draws.size(); ++di) {
        const auto& d = geometry.draws[di];
        if ((d.flags & kSceneInitiallyHidden) || d.material_index < 0 || ((d.flags & kSceneDecal) && !decals)) continue;
        const auto& m = scene.materials[d.material_index];
        const bool blended = m.flags & (kMaterialTranslucent | kMaterialAdditive | kMaterialModulate);
        if (blended != (pass == 1)) continue;
        for (uint32_t t = 0; t + 2 < d.index_count; t += 3) {
            uint32_t v[3];
            int behind = 0;
            for (int k = 0; k < 3; ++k) {
                v[k] = d.first_vertex + geometry.indices[d.first_index + t + k];
                behind += seen[size_t(v[k]) * 3 + 2] < 1;
            }
            if (behind == 3) continue;
            // Box of the part in front of the eye: the corners there, and where the edges leave it.
            float lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f};
            const auto extend = [&](float cx, float cy_, float cz) {
                const float s[2] = {(cx / cz + 1) * width / 2, (1 - cy_ / cz) * height / 2};
                for (int k = 0; k < 2; ++k) { lo[k] = std::min(lo[k], s[k]); hi[k] = std::max(hi[k], s[k]); }
            };
            for (int k = 0; k < 3; ++k) {
                const float *c = &seen[size_t(v[k]) * 3], *n = &seen[size_t(v[(k + 1) % 3]) * 3];
                if (c[2] >= 1) extend(c[0], c[1], c[2]);
                if ((c[2] < 1) != (n[2] < 1)) {
                    const float q = (1 - c[2]) / (n[2] - c[2]);
                    extend(c[0] + q * (n[0] - c[0]), c[1] + q * (n[1] - c[1]), 1);
                }
            }
            if (hi[0] < 0 || lo[0] > width || hi[1] < 0 || lo[1] > height) continue;
            // Pixel centres only: most far triangles hold none.
            const int x0 = std::max(0, int(std::ceil(std::max(lo[0], 0.f) - .5f - 1e-3f)));
            const int x1 = std::min(width - 1, int(std::floor(std::min(hi[0], float(width)) - .5f + 1e-3f)));
            const int y0 = std::max(0, int(std::ceil(std::max(lo[1], 0.f) - .5f - 1e-3f)));
            const int y1 = std::min(height - 1, int(std::floor(std::min(hi[1], float(height)) - .5f + 1e-3f)));
            if (x0 > x1 || y0 > y1) continue;
            const auto p = plane(v);
            for (int y = y0; y <= y1; ++y) for (int x = x0; x <= x1; ++x) {
                float r[2], w[3], depth, facing;
                ray(x + .5f, y + .5f, r);
                if (!p.at(r[0], r[1], w, &depth, &facing)) continue;
                if (view.mirrored) {
                    facing = -facing;
                    // Of the world behind the glass, only what is further than the glass.
                    if (depth * (behind_mirror[0] * r[0] + behind_mirror[1] * r[1] + behind_mirror[2]) > behind_mirror[3]) continue;
                }
                // The converter normalises winding: a front face is negative.
                if (facing > 0 && (!(m.flags & kMaterialTwoSided) || ((d.flags & kSceneDarkBehind) && !view.beam_backs))) continue;
                if (w[0] < 0 || w[1] < 0 || w[2] < 0 || depth < 10) continue;
                const size_t i = size_t(y) * width + x;
                const float tested = d.flags & kSceneDecal ? decal_distance(depth, decal_pull) : depth;
                if (tested > out.depth[i]) continue;
                float rgb[3], light[3], alpha;
                char blend;
                if (blended) {
                    float steps[2] = {};
                    if (!shade(d, m, v, p, x, y, w, depth, rgb, light, &alpha, &blend, facing > 0, steps)) continue;
                    if (texture_seen && steps[0] > 0) texture_seen({i, int(di), steps[0], steps[1], true});
                    layers[i].push_back({tested, {rgb[0], rgb[1], rgb[2]}, alpha, blend});
                } else {
                    if ((m.flags & kMaterialMasked) && !shade(d, m, v, p, x, y, w, depth, rgb, light, &alpha, &blend)) continue;
                    out.depth[i] = depth;
                    hits[i] = {int(di), {v[0], v[1], v[2]}};
                }
            }
        }
    }
    for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
        const size_t i = size_t(y) * width + x;
        float* rgb = &out.rgb[i * 3];
        if (const auto& h = hits[i]; h.draw >= 0) {
            const auto& d = geometry.draws[h.draw];
            const auto p = plane(h.corner);
            float r[2], w[3], depth, facing, alpha;
            char blend;
            ray(x + .5f, y + .5f, r);
            p.at(r[0], r[1], w, &depth, &facing);
            float steps[2] = {};
            shade(d, scene.materials[d.material_index], h.corner, p, x, y, w, depth, rgb, &out.light[i * 3], &alpha, &blend, false, steps);
            if (texture_seen && steps[0] > 0) texture_seen({i, h.draw, steps[0], steps[1], false});
            const int factor = reflection ? reflection->factor[size_t(d.material_index)] : -1;
            if (factor >= 0) {
                // Its own colour without light: the light of the surface comes once, below.
                auto m = scene.materials[size_t(factor)];
                m.flags = (m.flags & ~kMaterialVertexLight) | kMaterialAdditive;
                float part[3], light[3];
                shade(d, m, h.corner, p, x, y, w, depth, part, light, &alpha, &blend);
                const auto& mirror = reflection->picture;
                const float at[2] = {std::clamp((x + .5f) * mirror.w / width - .5f, 0.f, float(mirror.w - 1)),
                                     std::clamp((y + .5f) * mirror.h / height - .5f, 0.f, float(mirror.h - 1))};
                const int mx = std::min(int(at[0]), mirror.w - 2), my = std::min(int(at[1]), mirror.h - 2);
                for (int k = 0; k < 3; ++k) {
                    const auto read = [&](int a, int b) { return std::min(1.f, mirror.rgb[(size_t(my + b) * mirror.w + mx + a) * 3 + k]); };
                    const float fx = at[0] - mx, fy = at[1] - my;
                    const float seen_ = (read(0, 0) * (1 - fx) + read(1, 0) * fx) * (1 - fy) + (read(0, 1) * (1 - fx) + read(1, 1) * fx) * fy;
                    rgb[k] += seen_ * part[k] * (reflection->lit ? light[k] : 1.f);
                }
                if (reflection->worn) (*reflection->worn)[i] = 1;
            }
            out.vertex[i] = int32_t(h.corner[0]);
        }
    }
    // Distortion accumulates against opaque depth, before translucent colour.
    // The RG/BA target stores positive/negative displacements separately.
    const bool bends = std::any_of(scene.materials.begin(), scene.materials.end(),
                                   [](const auto& m) { return m.surface && m.surface->water; });
    const auto opaque = bends ? out.rgb : std::vector<float>{};
    for (size_t i = 0; i < pixels; ++i) {
        auto& l = layers[i];
        auto* rgb = &out.rgb[i*3];
        int positive = 0, negative = 0;
        for (const auto& layer : l) if (layer.blend == 'w') {
            const float d = 40*layer.alpha;
            if (2*d*d >= .1f) (d > 0 ? positive : negative) += int(std::round(std::min(std::abs(d),255.f)));
        }
        if (positive != negative) {
            const float shift = (std::min(positive,255) - std::min(negative,255)) * (.25f/255);
            const float x = std::clamp(float(i%width)+shift*width,0.f,float(width-1));
            const float y = std::clamp(float(i/width)-shift*height,0.f,float(height-1));
            const int a = int(x), b = int(y);
            for (int k = 0; k < 3; ++k) {
                const auto at = [&](int u, int v) { return opaque[(size_t(std::min(v,height-1))*width+std::min(u,width-1))*3+k]; };
                const auto row = [&](int v) { return at(a,v)*(1-(x-a)) + at(a+1,v)*(x-a); };
                rgb[k] = row(b)*(1-(y-b))+row(b+1)*(y-b);
            }
        }
        std::sort(l.begin(), l.end(), [](const Layer& a, const Layer& b) { return a.depth > b.depth; });
        // The GPU blends the encoded, exposed colour of the 8-bit frame.
        if (!l.empty()) for (int k = 0; k < 3; ++k) {
            using me::beam::encode;
            float frame = encode(rgb[k] * view.exposure);
            for (const auto& s : l) switch (s.blend) {
            case 'w': {
                const float a = std::clamp(s.alpha, 0.f, 1.f);
                frame = encode(s.rgb[k] * view.exposure*a + me::beam::decode(frame)*(1-a));
                break;
            }
            case '+': frame = me::beam::add(frame, s.rgb[k] * view.exposure); break;
            case 'd': frame = std::min(1.f, frame + encode(.12f * s.rgb[k])); break;
            case '*': frame = std::min(1.f, frame * s.rgb[k]); break;
            case 'm': case 'b':
                frame = decals_exact ? std::min(1.f, encode(me::beam::decode(frame) * s.rgb[k] * s.rgb[k])) :
                    s.blend == 'm' ? darken_frame(frame, s.rgb[k]) : brighten_frame(frame, s.rgb[k]);
                break;
            default: frame = encode(s.rgb[k] * view.exposure) * s.alpha + frame * (1 - s.alpha);
            }
            rgb[k] = me::beam::decode(frame) / view.exposure;
        }
        out.covered[i] = !l.empty();
        for (const auto& s : l) out.added[i] |= s.blend == '+' || s.blend == 'd';
    }
    return out;
}

// The console state of one zone: scene, levels of detail and what is loaded in the index buffer.
class Zone {
public:
    vita::SceneData scene;
    vita::SceneLods lods;
    Geometry full;  // every triangle, no level of detail
    std::vector<int32_t> owner;  // vertex -> source draw

    // Options of Flight in src/vita/me_main.cpp.
    static vita::SceneLodOptions console_options() {
        vita::SceneLodOptions o;
        o.enabled = o.index16 = o.index_cdram = true;
        o.bias = 1.45f;
        o.cull_pixels = 14;
        o.cull_min_distance = 2500;
        o.camera_pos_epsilon = 12;
        o.camera_ang_epsilon = .01f;
        return o;
    }
    bool open(vita::SceneData input, vita::SceneLods sidecar, std::string* why) {
        if (!vita::batch_irradiance_scene(std::move(input), &scene, why, true)) return false;
        lods = std::move(sidecar);
        vita::BeamSides sides(scene.draws, scene.materials, scene.vertices.data());
        for (const auto& c : lods.clusters) for (int k = 0; k < 3; ++k) sides.add(c.draw, c.count[k], [&](uint32_t p) {
            return lods.relative.empty() ? lods.indices[c.first[k] + p] - scene.draws[c.draw].first_vertex : lods.relative[c.first[k] + p];
        });
        sides.mark(scene.draws);
        full.draws = scene.draws;
        full.indices.assign(scene.indices.begin(), scene.indices.end());
        owner.assign(scene.vertices.size(), -1);
        centers_.assign(scene.draws.size() * 3, 0);
        for (size_t d = 0; d < scene.draws.size(); ++d) for (uint32_t i = 0; i < scene.draws[d].vertex_count; ++i) {
            const size_t v = size_t(scene.draws[d].first_vertex) + i;
            owner[v] = int32_t(d);
            const float p[3] = {scene.vertices[v].x, scene.vertices[v].y, scene.vertices[v].z};
            for (int k = 0; k < 3; ++k) centers_[d * 3 + k] += p[k] / scene.draws[d].vertex_count;
        }
        clusters_.assign(scene.draws.size(), {});
        for (uint32_t i = 0; i < lods.clusters.size(); ++i) clusters_[lods.clusters[i].draw].push_back(i);
        buffer_.assign(scene.indices.size(), 0);
        if (stream_.reset(lods, scene.draws, &centers_, console_options(), buffer_.data(), buffer_.size() * 2)) return true;
        *why = "the level of detail stream refused the scene";
        return false;
    }
    // One frame of the console at this camera; `frames` lets the uploads catch up.
    Geometry move(const View& view, int frames = 1) {
        vita::Camera cam;
        cam.x = view.eye[0]; cam.y = view.eye[1]; cam.z = view.eye[2];
        cam.yaw = view.yaw; cam.pitch = view.pitch; cam.roll = view.roll;
        cam.fov_y = vita::camera_vertical_fov(view.fov, 960.f / 544.f);
        cam.zfar = 1000000.f;
        for (int i = 0; i < frames; ++i) {
            stream_.select(cam, 960, 960.f / 544.f, console_options().bias);
            stream_.upload();
        }
        applied = stream_.applied();
        return {stream_.draws(), buffer_};
    }
    // The triangles of a second view, as Renderer::draw_second takes them.
    Geometry look(const vita::SecondView& view, size_t room, float bias, vita::SecondList* list) const {
        std::vector<uint16_t> indices(room);
        list->begin(indices.data(), room);
        stream_.look(view, bias, *list);
        return {list->draws, std::move(indices)};
    }
    std::vector<int8_t> applied;  // level of each cluster in the last frame

    // Level of the cluster that holds a point of a draw, -1 when none is drawn there.
    int level_at(const std::vector<int8_t>& levels, int draw, const float p[3]) const {
        int best = -1;
        float size = INFINITY;
        for (auto i : clusters_[draw]) {
            const auto& b = lods.clusters[i].bounds;
            float volume = 1;
            bool inside = levels[i] >= 0;
            for (int k = 0; k < 3; ++k) {
                inside = inside && p[k] >= b.lo[k] - 2 && p[k] <= b.hi[k] + 2;
                volume *= b.hi[k] - b.lo[k] + 1;
            }
            if (inside && volume < size) { size = volume; best = levels[i]; }
        }
        return best;
    }

private:
    std::vector<float> centers_;
    std::vector<std::vector<uint32_t>> clusters_;
    std::vector<uint16_t> buffer_;
    vita::SceneLodStream stream_;
};

}  // namespace amr::me::path_view
