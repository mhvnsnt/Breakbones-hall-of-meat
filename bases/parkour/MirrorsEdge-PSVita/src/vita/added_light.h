// Light that the air and the lens add to the finished scene: the haze toward the sun. A small picture holds it, and the
// colour table of the last pass has a second side for it, so the sum is made in linear light. No GXM here: the host tools
// use the same numbers.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>

#include "core/me_post.h"
#include "vita/camera.h"
#include "vita/lightmap_math.h"
#include "vita/post_lut.h"

namespace amr { namespace vita {
// ME enables directional haze and glare by default. sun_haze_off.flag and bloom_off.flag disable them. With both
// off, and height_fog too, nothing of this file runs and no memory is taken.
inline bool sun_haze = false, bloom = false;
// keep_depth.flag, to measure only: store the depth of the scene each frame, as both need, and draw nothing with it.
inline bool keep_depth = false;

// ME uses the cheap passes by default. effects_cheap_off.flag selects the full passes unless uber_post is on.
inline bool effects_cheap = false;
// Opt-in until the console has measured the merged passes.
inline bool uber_post = false;

// The picture stores the square root of the light, in the units of the stored scene: 1 is as far as the table goes.
constexpr int kLightWidth = 240, kLightHeight = 136;

// What shaders/sun_haze_f.cg takes. `ray` makes the ray of a pixel from its place on the screen, 1 along the view.
struct SunHazeTerms {
    float ray[4], sun[3], depth[2], distance[2], angle[4], limits[4], color[4];
    bool seen = false;

    SunHazeTerms() = default;
    // `gain`: from linear light to the stored scene. `aspect`: width over height.
    SunHazeTerms(const MeHaze& haze, const Camera& camera, float aspect, float gain) {
        if (!haze.shown()) return;
        const float ty = std::tan(camera.fov_y * .5f), tx = ty * aspect;
        const float eye[3] = {camera.x, camera.y, camera.z};
        float to[3];
        haze.toward_sun(eye, to);
        const auto axes = camera_axes(camera);
        const auto along = [&](const Vec3& axis) { return to[0] * axis.x + to[1] * axis.y + to[2] * axis.z; };
        sun[0] = along(axes.right), sun[1] = along(axes.up), sun[2] = along(axes.forward);
        // The nearest that a pixel comes to the sun, by the cone around the picture: is anything to be seen there?
        const float cone = std::atan(std::sqrt(tx * tx + ty * ty));
        const float off = std::max(0.f, std::acos(std::clamp(sun[2], -1.f, 1.f)) - cone);
        float most[3];
        haze.light(std::cos(off), 65535.f, most);
        seen = std::max({most[0], most[1], most[2]}) * gain > 1.f / 2046;  // half of a step of the darkest colours
        ray[0] = 2 * tx, ray[1] = -2 * ty, ray[2] = -tx, ray[3] = ty;
        depth[0] = camera.zfar / (camera.zfar - camera.znear);
        depth[1] = depth[0] * camera.znear;
        distance[0] = 1 / haze.distance_divider, distance[1] = haze.distance_curve;
        angle[0] = 1 / (1 + haze.angle_start), angle[1] = haze.angle_start * angle[0];
        angle[2] = haze.angle_high, angle[3] = haze.angle_curve;
        limits[0] = haze.low, limits[1] = haze.close_high, limits[2] = haze.far_high, limits[3] = haze.far_distance;
        std::copy_n(haze.color, 3, color);
        color[3] = haze.multiplier * gain;
    }

    // The shader, for the host. `u`, `v`: the place on the screen. `along`: how deep the surface lies, along the view.
    void pixel(float u, float v, float along, float out[3]) const {
        const float x = u * ray[0] + ray[2], y = v * ray[1] + ray[3], length = std::sqrt(x * x + y * y + 1);
        const float facing = (x * sun[0] + y * sun[1] + sun[2]) / length, far = std::min(65535.f, along * length);
        const float thick = std::clamp(std::pow(far * distance[0], distance[1]), 0.f, 500.f) *
                            std::pow(std::clamp(facing * angle[0] + angle[1], 0.f, angle[2]), angle[3]);
        const float high = far > limits[3] ? limits[2] : limits[1];
        for (int k = 0; k < 3; ++k) {
            const float light = std::min(std::max(thick * color[k], limits[0]), high) * color[3];
            out[k] = std::sqrt(std::clamp(light, 0.f, 1.f));
        }
    }
};

// The fog of a level (MeHeightFog, height_fog.flag), the last step over the small picture of light: shaders/fog_f, fog2_f
// and fog4_f, by the number of layers. It adds the light of the fog, and in the alpha it puts what the fog leaves of the
// scene, as a root: the last pass takes the stored scene times it. The curve of the scene is near a root: the mean
// difference is 2 steps of 255 where the fog leaves more than .7, and 5 over all.
struct HeightFogTerms {
    float slope[3]{}, depth[3]{};  // slope: how much the ray of a pixel rises for one unit along the view
    float ends[MeHeightFog::most][4]{}, light[MeHeightFog::most][4]{};  // top, low, half of the scale, start in the units of 1 / depth; light, reach
    int count = 0;
    static constexpr float dark = 2.1f;

    HeightFogTerms() = default;
    // `gain`: from linear light to the stored scene. A layer too thin to change a step of the picture is left out.
    HeightFogTerms(const MeHeightFog& fog, const Camera& camera, float aspect, float gain) {
        if (!fog.count) return;
        const float ty = std::tan(camera.fov_y * .5f), tx = ty * aspect;
        const auto axes = camera_axes(camera);
        slope[0] = 2 * tx * axes.right.z, slope[1] = -2 * ty * axes.up.z;
        slope[2] = axes.forward.z - tx * axes.right.z + ty * axes.up.z;
        depth[0] = camera.zfar / (camera.zfar - camera.znear);
        depth[1] = depth[0] * camera.znear;
        depth[2] = depth[1] / 65535;  // no fog goes further
        const float least = slope[2] + std::min(0.f, slope[0]) + std::min(0.f, slope[1]);
        const float most = slope[2] + std::max(0.f, slope[0]) + std::max(0.f, slope[1]);
        for (auto& l : light) l[3] = 1;  // fog4_f takes all four: one that is not there must let everything through
        MeHeightFog::Term terms[MeHeightFog::most];
        const int made = fog.terms(camera.z, terms);
        for (int i = 0; i < made; ++i) {
            const auto& t = terms[i];
            // The longest way through a layer goes to the furthest depth: level, or just to the other side of the layer.
            constexpr float far = 65535;
            float left = 1;
            for (float s : {least, most, 0.f, t.top / far, t.low / far}) left = std::min(left, t.left(far, std::clamp(s, least, most) * far));
            const float bright = std::max({t.light[0], t.light[1], t.light[2]}) * gain;
            if (1 - left < 1.f / 255 && bright * (1 - left) < 1.f / 2046) continue;
            const float end[4] = {t.top, t.low, t.scale / 2, t.start / depth[1]};
            std::copy_n(end, 4, ends[count]);
            for (int k = 0; k < 3; ++k) light[count][k] = t.light[k] * gain;
            light[count++][3] = t.reach;
        }
    }
    bool seen() const { return count > 0; }

    // What a view takes: the shaders have one, two or four layers.
    int layers() const { return count > 2 ? MeHeightFog::most : count; }

    // The shaders, for the host. `along`: how deep the surface lies. `before`: what the small picture holds, as roots of light. out[3]: the share.
    void pixel(float u, float v, float along, const float before[3], float out[4]) const {
        const float near = std::max(depth[1] / along, depth[2]);
        along = depth[1] / near;
        const float over = 1 / (u * slope[0] + v * slope[1] + slope[2]);  // a level ray: without end, and clamped
        float root = 1, sum[3]{};
        for (int i = 0; i < layers(); ++i) {
            const auto& e = ends[i];
            const float way = std::fabs(std::clamp(e[0] * over, 0.f, along) - std::clamp(e[1] * over, 0.f, along)) * std::max(0.f, 1 - near * e[3]);
            const float one = way < light[i][3] ? std::exp2(way * e[2]) : 0.f, left = one * one;
            root *= one;
            for (int k = 0; k < 3; ++k) sum[k] = sum[k] * left + light[i][k] * (1 - left);
        }
        for (int k = 0; k < 3; ++k) out[k] = std::min(1.f, std::sqrt(sum[k] + before[k] * before[k]));
        // The scene is stored near a root of its light, but its darkest part is a straight line: a wall of which a tenth is
        // left has less than a root of its number. 2.1 is right for a middle grey, and changes nothing above .23.
        out[3] = std::max(1.f / 255, std::min(root, dark * root * root));  // never 0: a picture without fog may be all 0
    }
};

// The flash when the slow time of the player is full again (screen_effects.flag), after the fog: shaders/charged_f. A spot in
// the middle and a glow toward the edges, blue, and much stronger over what is bright: M_FX_FullScreenFX_Reactiontime_01 with
// FXFScreen_ReactionTimeCharged. The scene comes as the square of its stored value.
struct ChargedTerms {
    static constexpr float dim[3] = {.1f, .25f, .5f}, more[3] = {.9f, 2.75f, 14.5f}, grey[3] = {.3f, .59f, .11f};
    float ring[4]{}, low[3]{};

    ChargedTerms() = default;
    ChargedTerms(float charged, float gain) {
        ring[0] = charged, ring[1] = 15000 * charged, ring[2] = .25f * charged, ring[3] = 1.777f;
        for (int k = 0; k < 3; ++k) low[k] = dim[k] * gain;
    }
    bool seen() const { return ring[0] > 0; }

    // `scene`: the stored colour. `before`: the small picture, and in its alpha what a fog leaves of the scene.
    void pixel(float u, float v, const float scene[3], const float before[4], float out[4]) const {
        const float x = (u - .5f) * ring[3], y = v - .5f, off = x * x + y * y;
        const float much = std::clamp(ring[0] - off * ring[1], 0.f, 1.f) * ring[0] + std::min(off, 1.f) * ring[2];
        float light = 0;
        for (int k = 0; k < 3; ++k) light += grey[k] * scene[k] * scene[k] * before[3] * before[3];
        for (int k = 0; k < 3; ++k) out[k] = std::min(1.f, std::sqrt((low[k] + more[k] * light) * much + before[k] * before[k]));
        out[3] = before[3];
    }
};

// The cheap way of the haze, shaders/haze_mesh_v and haze_mesh_f: what changes slowly over the screen is made at the
// corners of a mesh, and the powers are halved, so that the pixel has no root to take.
struct SunHazeMesh {
    static constexpr int across = 30, down = 17, points = (across + 1) * (down + 1), corners = across * down * 6;
    float angle[4]{}, way[2]{}, depth[2]{}, high[3]{}, color[3]{};
    bool fits = false;  // without a least light, and below the end of the power: else the full way

    SunHazeMesh() = default;
    explicit SunHazeMesh(const SunHazeTerms& t) {
        constexpr float reach = 65535;
        std::copy_n(t.angle, 3, angle);
        angle[3] = t.angle[3] / 2;
        way[0] = t.depth[1] / reach, way[1] = std::pow(reach * t.distance[0], t.distance[1] / 2);
        depth[0] = t.depth[0], depth[1] = t.distance[1] / 2;
        high[0] = std::sqrt(std::min(1.f, t.limits[1] * t.color[3])), high[1] = std::sqrt(std::min(1.f, t.limits[2] * t.color[3]));
        high[2] = t.limits[3] / reach;
        for (int k = 0; k < 3; ++k) color[k] = std::sqrt(std::max(0.f, t.color[k] * t.color[3]));
        fits = t.limits[0] <= 0 && t.limits[1] >= 0 && t.limits[2] >= 0 && std::pow(reach * t.distance[0], t.distance[1]) <= 500;
    }
    // The two numbers of a corner, at a place of the screen.
    void corner(const SunHazeTerms& t, float u, float v, float out[2]) const {
        const float x = u * t.ray[0] + t.ray[2], y = v * t.ray[1] + t.ray[3], length = std::sqrt(x * x + y * y + 1);
        out[0] = length * way[0];
        out[1] = std::pow(std::clamp((x * t.sun[0] + y * t.sun[1] + t.sun[2]) / length * angle[0] + angle[1], 0.f, angle[2]), angle[3]) * way[1];
    }
    // Both programs, for the host. `along`: how deep the surface lies, along the view.
    void pixel(const SunHazeTerms& t, float u, float v, float along, float out[3]) const {
        const float x = std::min(u * across, across - .001f), y = std::min(v * down, down - .001f), fx = x - int(x), fy = y - int(y);
        float at[4][2];
        for (int i = 0; i < 4; ++i) corner(t, float(int(x) + (i & 1)) / across, float(int(y) + (i >> 1)) / down, at[i]);
        // Two triangles, cut from the lower left to the upper right.
        const auto mix = [&](int k) {
            return fx + fy <= 1 ? at[0][k] + (at[1][k] - at[0][k]) * fx + (at[2][k] - at[0][k]) * fy
                                : at[3][k] + (at[2][k] - at[3][k]) * (1 - fx) + (at[1][k] - at[3][k]) * (1 - fy);
        };
        const float far = std::min(1.f, mix(0) / (t.depth[1] / along));
        const float root = std::pow(far, depth[1]) * mix(1);
        for (int k = 0; k < 3; ++k) out[k] = std::min(root * color[k], far > high[2] ? high[1] : high[0]);
    }
};

// The glare, DOFAndBloomEffect of FX_PostProcess: a pixel with a channel above 1 before the exposure and nearer than
// 60,000 units, the haze included, adds .15 of its light around it. That effect has bUseWorldSettings off, so no map changes the numbers. It
// blurs with exp(-i^2 / 8) in a picture of a quarter of 1280x720, so 1.5 texels here.
constexpr float kGlareScale = .15f, kGlareReach = 60000.f;
constexpr float kGlareRoom = 1.06f;  // the stored scene must reach this, or nothing in it is above white
struct GlareTerms {
    // Seven texels of the blur in four bilinear reads: places and weights, as in the shaders.
    static constexpr float place[2] = {.6156f, 2.2476f}, weight[2] = {.3521f, .1479f};
    float edge[4]{};    // glare_gather_f: one pixel of the scene, the square of white, the furthest value of the depth
    float across[2]{};  // glare_across_f
    float down[3]{};    // glare_down_f, with the scale

    GlareTerms() = default;
    GlareTerms(float gain, float znear, float zfar, int width = 960, int height = 544) {
        edge[0] = 1.f / width, edge[1] = 1.f / height;
        const float white = xbox_linear_to_gamma_fast(gain) + .5f / 255;  // above 1, not at 1
        edge[2] = white * white;
        const float span = zfar / (zfar - znear);
        edge[3] = std::min(.999999f, span - span * znear / kGlareReach);  // the sky, at 1, never glows
        across[0] = 1.f / kLightWidth;
        down[1] = 1.f / kLightHeight, down[2] = kGlareScale;
    }
};

// The cheap way of the glare. shaders/glow_f gathers it as glare_gather_f does, without the haze. shaders/glow_blur_f blurs
// both ways at once with five reads, in a picture of half the size: its own reading by the last pass blurs too.
struct GlowTerms {
    static constexpr int width = kLightWidth / 2, height = kLightHeight / 2;
    static constexpr float tap = 1.4f, middle = .2f;  // in texels of the picture that was gathered; the share of the middle read
    static constexpr float sharp = 85;  // from nothing to all in three steps of the stored scene
    float edge[2]{}, far = 0;

    GlowTerms() = default;
    explicit GlowTerms(const GlareTerms& t) {
        edge[0] = sharp, edge[1] = std::sqrt(t.edge[2]) * sharp;
        far = t.edge[3];
    }
};

// The colour table of the last pass with the added light as its second side.
class LightTable {
public:
    static constexpr int columns = 256, rows = 64;
    static constexpr size_t bytes = size_t(columns) * rows * 4;

    LightTable() : place_(std::make_unique<Places>()) {
        for (int y = 0; y < rows; ++y) for (int x = 0; x < columns; ++x) {
            const float root = float(y) / (rows - 1);
            // The two curves are not the exact inverse of each other: without light the place must not move.
            const float stored = float(x) / (columns - 1), linear = xbox_gamma_to_linear_fast(stored);
            const float moved = xbox_linear_to_gamma_fast(linear + root * root) - xbox_linear_to_gamma_fast(linear);
            const float place = std::min(1.f, stored + moved);
            (*place_)[size_t(y) * columns + x] = uint16_t(place * (PostLut::size - 1) + .5f);
        }
    }
    void build(const PostLut& lut, uint32_t* out) const { colours(lut, place_->data(), place_->size(), out); }
    // As PostLut::direct: two equal columns for each level. The rows are the same, so the small picture holds the place of
    // its light in them: root * code[0] + code[1].
    static constexpr float code[2] = {(rows - 1.f) / rows, .5f / rows};
    static constexpr int direct_columns = PostLut::direct_size, direct_stride = 512;
    static constexpr size_t direct_bytes = size_t(direct_stride) * rows * 4;
    // A swizzled 256 x 64 table has one column per code. The shader samples its centre.
    void build_swizzled(const PostLut& lut, uint32_t* out) {
        // Do the address work once. Each exposure update streams consecutive words to CDRAM.
        if (!swizzled_) {
            swizzled_ = std::make_unique<Places>();
            const auto spread = [](unsigned n) {
                n = (n | n << 4) & 0x0f0f;
                n = (n | n << 2) & 0x3333;
                return (n | n << 1) & 0x5555;
            };
            for (unsigned y = 0; y < rows; ++y)
                for (unsigned x = 0; x < columns; ++x) {
                    const unsigned at = ((x / rows) * rows * rows) | (spread(x % rows) << 1) | spread(y);
                    (*swizzled_)[at] = (*place_)[y * columns + x];
                }
        }
        colours(lut, swizzled_->data(), swizzled_->size(), out);
    }
    void build_direct(const PostLut& lut, uint32_t* out) const {
        std::array<uint32_t, PostLut::size> colour;
        colours(lut, colour);
        const uint16_t* place = place_->data();
        for (int y = 0; y < rows; ++y, out += direct_stride, place += columns) {
            out[0] = colour[place[0]];
            for (int x = 1; x < columns; ++x) out[2 * x - 1] = out[2 * x] = colour[place[x]];  // the last lies in the free end of the row
        }
    }
    static float read_direct(const uint32_t* table, float stored, float light, int channel) {
        const float x = std::clamp(stored * direct_columns - .5f, 0.f, direct_columns - 1.001f), y = std::clamp(light * rows - .5f, 0.f, rows - 1.001f);
        const int x0 = int(x), y0 = int(y);
        const auto at = [&](int i, int j) { return float(table[j * direct_stride + i] >> (8 * channel) & 255) / 255; };
        const float fx = x - x0, fy = y - y0;
        return (at(x0, y0) * (1 - fx) + at(x0 + 1, y0) * fx) * (1 - fy) + (at(x0, y0 + 1) * (1 - fx) + at(x0 + 1, y0 + 1) * fx) * fy;
    }
    // The colour of each place in the table of the grade: A8B8G8R8, red in the lowest byte.
    static void colours(const PostLut& lut, std::array<uint32_t, PostLut::size>& colour) {
        for (unsigned i = 0; i < PostLut::size; ++i) {
            uint32_t word = 0xff000000u;
            for (int k = 0; k < 3; ++k)
                word |= uint32_t(std::clamp(PostLut::unhalf(lut.data[i][k]), 0.f, 1.f) * 255 + .5f) << (8 * k);
            colour[i] = word;
        }
    }
    static void colours(const PostLut& lut, const uint16_t* place, size_t count, uint32_t* out) {
        std::array<uint32_t, PostLut::size> colour;
        colours(lut, colour);
        for (size_t i = 0; i < count; ++i) out[i] = colour[place[i]];
    }
    // One bilinear read, for the host.
    static float read(const uint32_t* table, float stored, float light, int channel) {
        const float x = std::clamp(stored, 0.f, 1.f) * (columns - 1), y = std::clamp(light, 0.f, 1.f) * (rows - 1);
        const int x0 = std::min(int(x), columns - 2), y0 = std::min(int(y), rows - 2);
        const auto at = [&](int i, int j) { return float(table[j * columns + i] >> (8 * channel) & 255) / 255; };
        const float fx = x - x0, fy = y - y0;
        return (at(x0, y0) * (1 - fx) + at(x0 + 1, y0) * fx) * (1 - fy) + (at(x0, y0 + 1) * (1 - fx) + at(x0 + 1, y0 + 1) * fx) * fy;
    }

private:
    using Places = std::array<uint16_t, size_t(columns) * rows>;
    std::unique_ptr<Places> place_, swizzled_;
};
}}  // namespace amr::vita
