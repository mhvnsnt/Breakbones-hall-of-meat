// Usage: me_path_view --scenes <chapter dir> --cameras <tsv> [--captures <dir>]
//                     [--report <tsv>] [--pictures <dir>] [--threads 6]
//                     [--depths <tsv>] [--surfaces <tsv>] [--wear <part of a material path>]
//                     [--bodies 1]  the meshes that Kismet or a factory gives, where they were cooked
//                     [--depths <tsv>] [--cheap 1]  the full and the cheap way of --haze and --bloom, only that
//                     [--data <game data> --plain <dir> --chapter SP01b [--chapters table.tsv]
//                       [--haze 1] [--bloom 1] [--hit health=.3,blur=.75]]
//
// Follows a camera path through cooked scenes with the geometry the console
// draws (tools/image_check/README.md, "A camera that moves"). Every step is
// compared with full detail, and with the PC game when a capture of the same
// name exists. Exits with 1 when a level of detail changes the colour of a
// surface.
#include <array>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <numeric>
#include <sstream>
#include <thread>

#include "core/me_campaign.h"
#include "core/me_runtime.h"
#include "core/me_sp01.h"
#include "core/world.h"
#include "me_flare_view.h"
#include "me_path_view.h"
#include "me_people_picture.h"
#include "me_view_grade.h"
#include "vita/scene_worn.h"
#include "vita/speed_mesh.h"
#include "vita/added_light.h"
#include "vita/hit_picture.h"
#include "vita/post_lut.h"
#include "particle_picture.h"

namespace fs = std::filesystem;
using namespace amr;
using namespace amr::me;
using namespace amr::me::path_view;

namespace {
constexpr int kWidth = 640, kHeight = 360;
constexpr float kColour = .06f;  // difference of hue between two pictures, display range
constexpr int kMinPixels = 40;

[[noreturn]] void fail(const std::string& why) { throw std::runtime_error(why); }

std::vector<View> read_views(const fs::path& path) {
    std::ifstream in(path);
    if (!in) fail("cannot open " + path.string());
    std::vector<View> out;
    for (std::string line; std::getline(in, line);) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream row(line);
        View v;
        if (!(row >> v.zone >> v.name >> v.eye[0] >> v.eye[1] >> v.eye[2] >> v.yaw >> v.pitch >> v.fov >> v.exposure >> v.gamma))
            fail(path.string() + ": bad row: " + line);
        // Old camera paths start the material clock at zero.
        double seconds;
        if (row >> seconds) v.seconds = seconds;
        out.push_back(v);
    }
    if (out.empty()) fail("no camera");
    return out;
}

// --wear: each surface that Kismet can give a material with `asked` in its path shows it, as after the event.
void wear(vita::SceneData& scene, const std::string& asked) {
    std::map<std::string, int> chosen;
    const auto worn = [&](const vita::SceneDraw& d, vita::WornMaterial& w) {
        return d.material_index >= 0 && w.parse(scene.materials[d.material_index].name);
    };
    vita::WornMaterial w;
    for (const auto& d : scene.draws)
        if (worn(d, w) && !w.asked.empty() && w.asked.find(asked) != std::string::npos) chosen.emplace(w.where, d.material_index);
    for (auto& d : scene.draws) {
        if (!worn(d, w)) continue;
        const auto it = chosen.find(w.where);
        if (it == chosen.end()) continue;
        if (it->second != d.material_index) { d.flags |= vita::kSceneInitiallyHidden; continue; }
        d.flags &= ~vita::kSceneInitiallyHidden;
        const auto& at = scene.vertices[d.first_vertex];
        std::printf("wears %s at %.0f %.0f %.0f\n", scene.materials[d.material_index].name.c_str(), at.x, at.y, at.z);
    }
    if (chosen.empty()) fail("--wear: no surface can wear " + asked);
}

// 32-bit top-down BMP of the recorder.
std::vector<float> capture(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::vector<char> b{std::istreambuf_iterator<char>(in), {}};
    uint32_t start = 0;
    int32_t size[2]{};
    if (b.size() > 54) { std::memcpy(&start, &b[10], 4); std::memcpy(size, &b[18], 8); }
    if (size[0] != kWidth || size[1] != -kHeight || b.size() < start + size_t(kWidth) * kHeight * 4)
        fail(path.string() + ": not a 640x360 capture of the recorder");
    std::vector<float> out(size_t(kWidth) * kHeight * 3);
    for (size_t i = 0; i < out.size() / 3; ++i) for (int k = 0; k < 3; ++k)
        out[i * 3 + k] = uint8_t(b[start + i * 4 + 2 - k]) / 255.f;
    return out;
}

// Hue: the part of a colour that a change of brightness or exposure leaves nearly alone.
float hue_gap(const float a[3], const float b[3]) {
    const float ma = (a[0] + a[1] + a[2]) / 3, mb = (b[0] + b[1] + b[2]) / 3;
    float gap = 0;
    for (int k = 0; k < 3; ++k) gap = std::max(gap, std::abs((a[k] - ma) - (b[k] - mb)));
    return gap;
}

void write_ppm(const fs::path& path, const std::function<float(size_t, int)>& value) {
    std::vector<uint8_t> b(size_t(kWidth) * kHeight * 3);
    for (size_t i = 0; i < b.size(); ++i) b[i] = uint8_t(std::clamp(value(i / 3, int(i % 3)), 0.f, 1.f) * 255 + .5f);
    std::ofstream out(path, std::ios::binary);
    out << "P6 " << kWidth << ' ' << kHeight << " 255\n";
    out.write(reinterpret_cast<const char*>(b.data()), std::streamsize(b.size()));
}

// The last two passes of the console (tex_lit_f_post_opaque, grade_post_lut_me_f): exposure in the
// material, an 8-bit target with the Xbox curve, then the table of the grade. `exact` has no 8-bit step.
struct Finish {
    vita::PostLut lut;
    const MePostSettings& settings;
    float exposure, gamma;
    static float encode(float x) {
        return std::clamp(std::min({x * 1023 / 255, x * 511.5f / 255 + 32 / 255.f, x * 255.75f / 255 + 64 / 255.f,
                                    x * 127.875f / 255 + 128 / 255.f}), 0.f, 1.f);
    }
    Finish(const MePostSettings& s, const Picture& p, float g) : settings(s), gamma(g) {
        double sum = 0;
        size_t n = 0;
        for (size_t i = 0; i < p.vertex.size(); ++i) if (p.vertex[i] >= 0) {
            sum += p.rgb[i * 3] * .3f + p.rgb[i * 3 + 1] * .59f + p.rgb[i * 3 + 2] * .11f;
            ++n;
        }
        const float light = n ? float(sum / n) : .25f;
        const float root = s.bound(std::sqrt(.25f / std::clamp(light, 1.e-7f, 5000.f)));
        exposure = root * root * s.manual;
        lut.rebuild_me(s, gamma);
    }
    void shown(const float linear[3], float out[3]) const {
        float stored[3];
        for (int k = 0; k < 3; ++k)
            stored[k] = std::round(encode(std::max(0.f, linear[k]) * exposure / vita::PostLut::range(settings)) * 255) / 255;
        lut.apply(stored, out);
    }
    void exact(const float linear[3], float out[3]) const { graded(settings, linear, exposure, gamma, out); }
};

// The haze toward the sun, on the light of the scene before the exposure.
void add_haze(const MeHaze& haze, const View& v, Picture& p) {
    if (!haze.shown()) return;
    const HazeRays rays(haze, v, kWidth, kHeight);
    for (size_t i = 0; i < p.depth.size(); ++i)
        rays.add(int(i % kWidth), int(i / kWidth), p.vertex[i] < 0 ? nullptr : &p.depth[i], &p.rgb[i * 3]);
}

// The fog of the levels on the light of the scene, before the exposure. `exact`: the formula of each pixel; else as the
// console does it, with the scene and the small picture in 8 bits, for the exposure of the view.
void add_fog(const MeHeightFog& fog, const View& v, Picture& p, bool exact) {
    using namespace vita;
    Camera camera{v.eye[0], v.eye[1], v.eye[2], v.yaw, v.pitch};
    camera.fov_y = 2 * std::atan(std::tan(v.fov * 3.14159265f / 360) * kHeight / kWidth);
    camera.zfar = 1000000;
    const HeightFogTerms view(fog, camera, float(kWidth) / kHeight, exact ? 1 : v.exposure);
    if (!view.seen()) return;
    if (exact) {
        MeHeightFog::Term terms[MeHeightFog::most];
        const int count = fog.terms(v.eye[2], terms);
        for (size_t i = 0; i < p.depth.size(); ++i) {
            const float along = p.vertex[i] < 0 ? 65535.f : std::min(p.depth[i], 65535.f);
            const float rise = (i % kWidth + .5f) / kWidth * view.slope[0] + (i / kWidth + .5f) / kHeight * view.slope[1] + view.slope[2];
            for (int n = 0; n < count; ++n) {
                const float left = terms[n].left(along, along * rise);
                for (int k = 0; k < 3; ++k) p.rgb[i * 3 + k] = p.rgb[i * 3 + k] * left + terms[n].light[k] * (1 - left);
            }
        }
        return;
    }
    std::vector<float> small(size_t(kLightWidth) * kLightHeight * 4);
    for (int y = 0; y < kLightHeight; ++y) for (int x = 0; x < kLightWidth; ++x) {
        const float a = (x + .5f) / kLightWidth, b = (y + .5f) / kLightHeight, none[3]{};
        const size_t i = size_t(b * kHeight) * kWidth + size_t(a * kWidth);
        float* to = &small[(size_t(y) * kLightWidth + x) * 4];
        view.pixel(a, b, p.vertex[i] < 0 ? camera.zfar : p.depth[i], none, to);
        for (int k = 0; k < 4; ++k) to[k] = std::round(to[k] * 255) / 255;
    }
    for (size_t i = 0; i < p.depth.size(); ++i) {
        const float x = std::clamp((i % kWidth + .5f) / kWidth * kLightWidth - .5f, 0.f, kLightWidth - 1.001f);
        const float y = std::clamp((i / kWidth + .5f) / kHeight * kLightHeight - .5f, 0.f, kLightHeight - 1.001f);
        const int x0 = int(x), y0 = int(y);
        float read[4];
        for (int k = 0; k < 4; ++k) {
            const auto at = [&](int a, int b) { return small[(size_t(b) * kLightWidth + a) * 4 + k]; };
            const float up = at(x0, y0) + (at(x0 + 1, y0) - at(x0, y0)) * (x - x0), low = at(x0, y0 + 1) + (at(x0 + 1, y0 + 1) - at(x0, y0 + 1)) * (x - x0);
            read[k] = up + (low - up) * (y - y0);
        }
        for (int k = 0; k < 3; ++k) {
            const float stored = std::round(xbox_linear_to_gamma_fast(std::max(0.f, p.rgb[i * 3 + k]) * v.exposure) * 255) / 255;
            p.rgb[i * 3 + k] = (xbox_gamma_to_linear_fast(stored * read[3]) + read[k] * read[k]) / v.exposure;
        }
    }
}

// One way of the blur of the glare, over a picture of 8 bits.
std::vector<float> glare_blur(const std::vector<float>& from, const float step[2]) {
    using namespace vita;
    std::vector<float> to(from.size());
    for (int y = 0; y < kLightHeight; ++y) for (int x = 0; x < kLightWidth; ++x) for (int k = 0; k < 3; ++k) {
        const auto read = [&](float side) {
            const float fx = std::clamp(x + side * step[0] * kLightWidth, 0.f, kLightWidth - 1.001f);
            const float fy = std::clamp(y + side * step[1] * kLightHeight, 0.f, kLightHeight - 1.001f);
            const int x0 = int(fx), y0 = int(fy);
            const auto at = [&](int a, int b) { return from[(size_t(b) * kLightWidth + a) * 3 + k]; };
            const float up = at(x0, y0) + (at(x0 + 1, y0) - at(x0, y0)) * (fx - x0);
            const float low = at(x0, y0 + 1) + (at(x0 + 1, y0 + 1) - at(x0, y0 + 1)) * (fx - x0);
            return up + (low - up) * (fy - y0);
        };
        float sum = 0;
        for (int i = 0; i < 2; ++i) sum += (read(GlareTerms::place[i]) + read(-GlareTerms::place[i])) * GlareTerms::weight[i];
        to[(size_t(y) * kLightWidth + x) * 3 + k] = sum;
    }
    return to;
}

// The light of the air as the console makes it: 8-bit scene, small picture of light, colour table with two sides.
// `made`: draws a view. The layers of the frame are blended as the frame stores them, so it needs that exposure.
template <class Draw>
std::vector<float> console_picture(const MePostSettings& s, const View& v, const Draw& made, bool hazy, bool glows, bool cheap = false) {
    using namespace vita;
    static const LightTable maker;
    PostLut lut;
    // The renderer takes the exposure from its own camera; here it is the exposure of the capture.
    MePost fixed;
    static_cast<MePostSettings&>(fixed) = s;
    fixed.low = fixed.high = std::sqrt(v.exposure);
    fixed.manual = 1;
    if (glows) lut.room = kGlareRoom;
    lut.build_me(fixed, v.gamma);
    std::vector<uint32_t> table(size_t(LightTable::columns) * LightTable::rows);
    maker.build(lut, table.data());
    std::vector<uint32_t> direct(LightTable::direct_bytes / 4);
    maker.build_direct(lut, direct.data());
    Camera camera{v.eye[0], v.eye[1], v.eye[2], v.yaw, v.pitch};
    camera.fov_y = 2 * std::atan(std::tan(v.fov * 3.14159265f / 360) * kHeight / kWidth);
    camera.zfar = 1000000;
    if (std::abs(lut.camera.exposure() - v.exposure) > .001f) fail("exposure of the table");
    const float gain = v.exposure / lut.peak;
    auto stored = v;
    stored.exposure = gain;
    const Picture scene = made(stored);
    const SunHazeTerms haze(s.haze, camera, float(kWidth) / kHeight, gain);
    std::vector<float> light(size_t(kLightWidth) * kLightHeight * 3), glare(light.size()), out(scene.rgb.size());
    const GlareTerms terms(gain, camera.znear, camera.zfar, kWidth, kHeight);
    const auto stored_at = [&](size_t i, int k) {
        return std::round(xbox_linear_to_gamma_fast(std::max(0.f, scene.rgb[i * 3 + k]) * gain) * 255) / 255;
    };
    const auto bytes = [](std::vector<float> x) {
        for (float& f : x) f = std::round(std::clamp(f, 0.f, 1.f) * 255) / 255;
        return x;
    };
    if (hazy && haze.seen) for (int y = 0; y < kLightHeight; ++y) for (int x = 0; x < kLightWidth; ++x) {
        const float a = (x + .5f) / kLightWidth, b = (y + .5f) / kLightHeight;
        const size_t i = size_t(b * kHeight) * kWidth + size_t(a * kWidth);
        float* to = &light[(size_t(y) * kLightWidth + x) * 3];
        haze.pixel(a, b, std::min(scene.depth[i], camera.zfar), to);
    }
    if (cheap && hazy && haze.seen) {
        const SunHazeMesh mesh(haze);
        static bool said = false;
        if (!std::exchange(said, true)) std::printf("haze mesh fits: %d, low %g, high %g %g beyond %g, curves %g %g\n", mesh.fits, haze.limits[0],
            haze.limits[1], haze.limits[2], haze.limits[3], haze.distance[1], haze.angle[3]);
        if (mesh.fits) for (int y = 0; y < kLightHeight; ++y) for (int x = 0; x < kLightWidth; ++x) {
            const float a = (x + .5f) / kLightWidth, b = (y + .5f) / kLightHeight;
            mesh.pixel(haze, a, b, std::min(scene.depth[size_t(b * kHeight) * kWidth + size_t(a * kWidth)], camera.zfar),
                       &light[(size_t(y) * kLightWidth + x) * 3]);
        }
    }
    light = bytes(light);
    // One bilinear read of a small picture of three channels.
    const auto small = [](const std::vector<float>& from, int width, int height, float u, float v, int k) {
        const float x = std::clamp(u * width - .5f, 0.f, width - 1.001f), y = std::clamp(v * height - .5f, 0.f, height - 1.001f);
        const int x0 = int(x), y0 = int(y);
        const auto at = [&](int a, int b) { return from[(size_t(b) * width + a) * 3 + k]; };
        const float up = at(x0, y0) + (at(x0 + 1, y0) - at(x0, y0)) * (x - x0), low = at(x0, y0 + 1) + (at(x0 + 1, y0 + 1) - at(x0, y0 + 1)) * (x - x0);
        return up + (low - up) * (y - y0);
    };
    std::vector<float> glow;  // the cheap glare
    if (glows && cheap) {
        const GlowTerms g(terms);
        for (int y = 0; y < kLightHeight; ++y) for (int x = 0; x < kLightWidth; ++x) {
            const int cx = (2 * x + 1) * kWidth / (2 * kLightWidth), cy = (2 * y + 1) * kHeight / (2 * kLightHeight);
            if (scene.depth[size_t(cy) * kWidth + cx] >= kGlareReach) continue;
            float* to = &glare[(size_t(y) * kLightWidth + x) * 3];
            for (int dy : {-2, 0}) for (int dx : {-2, 0}) {
                float c[3]{};
                for (int k = 0; k < 3; ++k) for (int n = 0; n < 4; ++n)
                    c[k] += stored_at(size_t(std::clamp(cy + dy + (n >> 1), 0, kHeight - 1)) * kWidth + std::clamp(cx + dx + (n & 1), 0, kWidth - 1), k) / 4;
                const float on = std::clamp(std::max({c[0], c[1], c[2]}) * g.edge[0] - g.edge[1], 0.f, 1.f);
                for (int k = 0; k < 3; ++k) to[k] += c[k] * c[k] * on / 4;
            }
        }
        glare = bytes(glare);
        glow.resize(size_t(GlowTerms::width) * GlowTerms::height * 3);
        static const float tap = std::getenv("TAP") ? std::stof(std::getenv("TAP")) : GlowTerms::tap, middle = std::getenv("MIDDLE") ? std::stof(std::getenv("MIDDLE")) : GlowTerms::middle;
        for (int y = 0; y < GlowTerms::height; ++y) for (int x = 0; x < GlowTerms::width; ++x) for (int k = 0; k < 3; ++k) {
            const float u = (x + .5f) / GlowTerms::width, v = (y + .5f) / GlowTerms::height, du = tap / kLightWidth, dv = tap / kLightHeight;
            float sum = small(glare, kLightWidth, kLightHeight, u, v, k) * middle;
            for (int n = 0; n < 4; ++n)
                sum += small(glare, kLightWidth, kLightHeight, u + (n & 1 ? du : -du), v + (n >> 1 ? dv : -dv), k) * (1 - middle) / 4;
            glow[(size_t(y) * GlowTerms::width + x) * 3 + k] = haze.seen && hazy ? sum : std::sqrt(sum * kGlareScale);
        }
        glow = bytes(glow);
        glare.assign(glare.size(), 0);
        if (hazy && haze.seen) for (int y = 0; y < kLightHeight; ++y) for (int x = 0; x < kLightWidth; ++x) for (int k = 0; k < 3; ++k)
            glare[(size_t(y) * kLightWidth + x) * 3 + k] = small(glow, GlowTerms::width, GlowTerms::height, (x + .5f) / kLightWidth, (y + .5f) / kLightHeight, k);
    } else if (glows) {
        for (int y = 0; y < kLightHeight; ++y) for (int x = 0; x < kLightWidth; ++x) {
            const int cx = (2 * x + 1) * kWidth / (2 * kLightWidth), cy = (2 * y + 1) * kHeight / (2 * kLightHeight);
            const float z = scene.depth[size_t(cy) * kWidth + cx] < kGlareReach ? 1.f : 0.f;
            float* to = &glare[(size_t(y) * kLightWidth + x) * 3];
            const float* haze_light = &light[(size_t(y) * kLightWidth + x) * 3];
            // Four reads, each the middle of four pixels.
            for (int dy : {-2, 0}) for (int dx : {-2, 0}) {
                float c[3]{};
                for (int k = 0; k < 3; ++k) for (int n = 0; n < 4; ++n) {
                    const int px = std::clamp(cx + dx + (n & 1), 0, kWidth - 1), py = std::clamp(cy + dy + (n >> 1), 0, kHeight - 1);
                    c[k] += stored_at(size_t(py) * kWidth + px, k) / 4;
                }
                for (int k = 0; k < 3; ++k) c[k] = c[k] * c[k] + haze_light[k] * haze_light[k];
                if (std::max({c[0], c[1], c[2]}) >= terms.edge[2]) for (int k = 0; k < 3; ++k) to[k] += c[k] * z / 4;
            }
        }
        const float down[2] = {terms.down[0], terms.down[1]};
        glare = glare_blur(bytes(glare_blur(bytes(glare), terms.across)), down);
    }
    for (size_t i = 0; i < light.size(); ++i) light[i] = std::sqrt(light[i] * light[i] + glare[i] * kGlareScale);
    light = bytes(light);
    if (cheap) {
        const bool only_glow = !glow.empty() && !(hazy && haze.seen);
        for (auto* p : {&glow, &light}) for (float& f : *p) f = f * LightTable::code[0] + LightTable::code[1];
        glow = bytes(glow), light = bytes(light);
        for (int y = 0; y < kHeight; ++y) for (int x = 0; x < kWidth; ++x) for (int k = 0; k < 3; ++k) {
            const float u = (x + .5f) / kWidth, v = (y + .5f) / kHeight;
            // The picture holds places in the table, in bytes.
            const float add = only_glow ? small(glow, GlowTerms::width, GlowTerms::height, u, v, k) : small(light, kLightWidth, kLightHeight, u, v, k);
            const size_t i = size_t(y) * kWidth + x;
            out[i * 3 + k] = LightTable::read_direct(direct.data(), stored_at(i, k), add, k);
        }
        return out;
    }
    for (int y = 0; y < kHeight; ++y) for (int x = 0; x < kWidth; ++x) {
        const float fx = std::clamp((x + .5f) / kWidth * kLightWidth - .5f, 0.f, kLightWidth - 1.001f);
        const float fy = std::clamp((y + .5f) / kHeight * kLightHeight - .5f, 0.f, kLightHeight - 1.001f);
        const int x0 = int(fx), y0 = int(fy);
        const size_t i = size_t(y) * kWidth + x;
        for (int k = 0; k < 3; ++k) {
            const auto at = [&](int a, int b) { return light[(size_t(b) * kLightWidth + a) * 3 + k]; };
            const float up = at(x0, y0) + (at(x0 + 1, y0) - at(x0, y0)) * (fx - x0);
            const float low = at(x0, y0 + 1) + (at(x0 + 1, y0 + 1) - at(x0, y0 + 1)) * (fx - x0);
            out[i * 3 + k] = LightTable::read(table.data(), stored_at(i, k), up + (low - up) * (fy - y0), k);
        }
    }
    return out;
}

// --hit health=.3,blur=.75,...: the values of MeHitPicture by their names.
MeHitPicture read_hit(const std::string& text) {
    MeHitPicture hit;
    std::istringstream in(text);
    for (std::string part; std::getline(in, part, ',');) {
        const auto at = part.find('=');
        const std::map<std::string, float*> all{{"blur", &hit.blur}, {"near", &hit.near_blur}, {"focus", &hit.focus},
            {"health", &hit.health}, {"beat", &hit.beat}, {"melee", &hit.melee}, {"side", &hit.melee_side},
            {"fall", &hit.fall}, {"flash", &hit.flash}, {"taser", &hit.taser}, {"time", &hit.taser_time}};
        const auto to = all.find(part.substr(0, at));
        if (at == std::string::npos || to == all.end()) fail("--hit: " + part);
        *to->second = std::stof(part.substr(at + 1));
    }
    return hit;
}

// A small picture of four channels, and one bilinear read of it.
struct Small {
    int width, height;
    std::vector<float> data;
    Small(int w, int h) : width(w), height(h), data(size_t(w) * h * 4) {}
    float* at(int x, int y) { return &data[(size_t(y) * width + x) * 4]; }
    float read(float u, float v, int k) const {
        const float x = std::clamp(u * width - .5f, 0.f, width - 1.001f), y = std::clamp(v * height - .5f, 0.f, height - 1.001f);
        const int x0 = int(x), y0 = int(y);
        const auto get = [&](int a, int b) { return data[(size_t(b) * width + a) * 4 + k]; };
        const float up = get(x0, y0) + (get(x0 + 1, y0) - get(x0, y0)) * (x - x0);
        const float low = get(x0, y0 + 1) + (get(x0 + 1, y0 + 1) - get(x0, y0 + 1)) * (x - x0);
        return up + (low - up) * (y - y0);
    }
    void bytes() { for (float& f : data) f = std::round(std::clamp(f, 0.f, 1.f) * 255) / 255; }
    // The whole blur of the lens in one way, exp(-i^2 / 8) in texels of a quarter of 1280, or the four reads of ours.
    Small blurred(float du, float dv, bool four) const {
        Small out(width, height);
        float all = 0;
        const float texel = width / 320.f;
        for (int i = -6; i <= 6; ++i) all += std::exp(-i * i / 8.f);
        for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) for (int k = 0; k < 4; ++k) {
            const float u = (x + .5f) / width, v = (y + .5f) / height;
            float sum = 0;
            if (four) for (int i = 0; i < 2; ++i) for (int s : {-1, 1})
                sum += read(u + s * du * vita::GlareTerms::place[i], v + s * dv * vita::GlareTerms::place[i], k) * vita::GlareTerms::weight[i];
            else for (int i = -6; i <= 6; ++i)
                sum += read(u + i * texel * du, v + i * texel * dv, k) * std::exp(-i * i / 8.f) / all;
            out.at(x, y)[k] = sum;
        }
        return out;
    }
};

// A hit on the picture. `exact`: the materials and the lens of the PC on the light of the scene; else what the console
// does, shaders/lens_*_f and grade_hit_f. `cheap`: what it does with effects_cheap.flag.
std::vector<float> hit_picture(const MePostSettings& s, const View& v, const Picture& scene, const MeHitPicture& hit,
                               const vita::TaserPicture& taser, bool exact, bool cheap = false) {
    using namespace vita;
    PostLut lut;
    lut.rebuild_me(s, v.gamma);
    std::vector<PostLut::Row> direct(PostLut::direct_size);
    lut.direct(direct.data());
    const float gain = v.exposure / lut.peak;
    std::vector<float> from(scene.rgb.size()), out(from.size());
    if (exact) for (size_t i = 0; i < from.size(); ++i) if (!(std::abs(scene.rgb[i]) < 100)) {
        std::printf("light %g at %zu %zu, depth %g\n", scene.rgb[i], i / 3 % kWidth, i / 3 / kWidth, scene.depth[i / 3]);
        break;
    }
    for (size_t i = 0; i < from.size(); ++i)
        from[i] = exact ? std::max(0.f, scene.rgb[i]) : std::round(std::clamp(xbox_linear_to_gamma_fast(std::max(0.f, scene.rgb[i]) * gain), 0.f, 1.f) * 255) / 255;
    // The PC takes a quarter of its 1280x720, the console 240x136.
    Small lens(exact ? kWidth / 2 : kLightWidth, exact ? kHeight / 2 : kLightHeight);
    if (hit.blur > 0 || hit.near_blur > 0) {
        for (int y = 0; y < lens.height; ++y) for (int x = 0; x < lens.width; ++x) {
            const int px = x * kWidth / lens.width, py = y * kHeight / lens.height;
            const int ex = (x + 1) * kWidth / lens.width, ey = (y + 1) * kHeight / lens.height;
            float* to = lens.at(x, y);
            const float one = LensTerms::share(hit, scene.depth[size_t((py + ey) / 2) * kWidth + (px + ex) / 2]);
            const float part = 1.f / ((ex - px) * (ey - py));
            for (int j = py; j < ey; ++j) for (int i = px; i < ex; ++i) {
                const size_t p = size_t(j) * kWidth + i;
                const float share = exact ? LensTerms::share(hit, scene.depth[p]) : one;
                for (int k = 0; k < 3; ++k) to[k] += from[p * 3 + k] * share * part;
                to[3] += share * part;
            }
        }
        if (!exact) lens.bytes();
        if (cheap) {
            Small low(GlowTerms::width, GlowTerms::height);
            for (int y = 0; y < low.height; ++y) for (int x = 0; x < low.width; ++x) for (int k = 0; k < 4; ++k) {
                const float a = (x + .5f) / low.width, b = (y + .5f) / low.height, u = GlowTerms::tap / kLightWidth, w = GlowTerms::tap / kLightHeight;
                low.at(x, y)[k] = (lens.read(a, b, k) + lens.read(a - u, b - w, k) + lens.read(a + u, b - w, k) +
                                   lens.read(a - u, b + w, k) + lens.read(a + u, b + w, k)) * .2f;
            }
            lens = low;
        } else {
            lens = lens.blurred(1.f / lens.width, 0, !exact);
            if (!exact) lens.bytes();
            lens = lens.blurred(0, 1.f / lens.height, !exact);
        }
        if (!exact) lens.bytes();
    }
    const HitMix terms(hit);
    std::vector<HitGrid::Vertex> grid(HitGrid::points);
    const bool tased = taser.ready() && hit.taser > 0;
    HitGrid::fill(hit, grid.data(), tased ? &taser : nullptr);
    const TaserTerms electric = tased ? TaserTerms(hit, taser) : TaserTerms();
    // A corner of the grid between its two triangles, as HitGrid::indices.
    const auto held = [&](float u, float w, int k) {
        const float gx = u * HitGrid::columns, gy = w * HitGrid::rows, fx = gx - int(gx), fy = gy - int(gy);
        const auto* c = &grid[size_t(gy) * (HitGrid::columns + 1) + size_t(gx)];
        const float p0 = c[0].part[k], p1 = c[1].part[k], p2 = c[HitGrid::columns + 1].part[k], p3 = c[HitGrid::columns + 2].part[k];
        return (fy > fx ? p0 + (p2 - p0) * fy + (p3 - p2) * fx : p0 + (p1 - p0) * fx + (p3 - p1) * fy) / 255;
    };
    Small field(kLightWidth, kLightHeight);  // shaders/taser_field_f
    if (cheap && tased) {
        for (int y = 0; y < field.height; ++y) for (int x = 0; x < field.width; ++x) {
            const float a = (x + .5f) / field.width, b = (y + .5f) / field.height, glow = held(a, b, 3);
            float* to = field.at(x, y);
            for (int l = 0; l < 2; ++l) to[l] = electric.cloud(taser, l, a, b);
            to[2] = glow * to[0] * electric.mix[1] + electric.mix[3];
            to[3] = 2 * glow * to[0] * electric.mix[1] + glow * electric.mix[2] + 10 * electric.mix[3];
        }
        field.bytes();
    }
    std::vector<float> still;  // the picture before the taser, for the way of the PC
    for (int y = 0; y < kHeight; ++y) for (int x = 0; x < kWidth; ++x) {
        size_t i = size_t(y) * kWidth + x;
        float a = (x + .5f) / kWidth, b = (y + .5f) / kHeight;
        const float screen_a = a, screen_b = b;
        const size_t to = i;
        float n[2]{}, moved[4]{1, 0, 0, 0};
        const auto sample = [&](const std::vector<float>& p, int k) { return p[i * 3 + k] * moved[0] + p[(i + 1) * 3 + k] * moved[1] +
            (moved[2] > 0 ? p[(i + kWidth) * 3 + k] * moved[2] : 0) + (moved[3] > 0 ? p[(i + kWidth + 1) * 3 + k] * moved[3] : 0); };
        if (tased && !exact) {
            for (int l = 0; l < 2; ++l) n[l] = cheap ? field.read(screen_a, screen_b, l) : electric.cloud(taser, l, a, b);
            a -= a * n[0] * electric.mix[0], b -= b * n[1] * electric.mix[0];
            const float sx = std::clamp(a * kWidth - .5f, 0.f, kWidth - 1.001f), sy = std::clamp(b * kHeight - .5f, 0.f, kHeight - 1.001f);
            const float fx = sx - int(sx), fy = sy - int(sy);
            i = size_t(sy) * kWidth + size_t(sx);
            moved[0] = (1 - fx) * (1 - fy), moved[1] = fx * (1 - fy), moved[2] = (1 - fx) * fy, moved[3] = fx * fy;
        }
        const float around = lens.read(a, b, 3);
        float c[3];
        if (exact) {
            const float own = 1 - LensTerms::share(hit, scene.depth[i]);
            for (int k = 0; k < 3; ++k) c[k] = (from[i * 3 + k] * own + lens.read(a, b, k)) / std::max(.001f, own + around);
            graded(s, c, v.exposure, v.gamma, &out[i * 3]);
            HitMaterials::apply(hit, a, b, &out[i * 3]);
            // The PC does not cut at white between two materials.
            for (int k = 0; k < 3; ++k) out[i * 3 + k] = std::clamp(out[i * 3 + k], 0.f, tased ? 35.f : 1.f);
            continue;
        }
        for (int k = 0; k < 3; ++k) c[k] = sample(from, k) * (1 - around) + lens.read(a, b, k);
        if (cheap) for (int k = 0; k < 3; ++k) c[k] = PostLut::read(direct.data(), PostLut::direct_size, c[k], k);
        else lut.apply(c, c);
        const float pale = c[0] * terms.grey[0] + c[1] * terms.grey[1] + c[2] * terms.grey[2] + terms.mix[1];
        for (int k = 0; k < 3; ++k) {
            const float part = held(screen_a, screen_b, k);
            const float glow = tased && k ? held(screen_a, screen_b, 3) : 0, wave = glow * n[0] * electric.mix[1];
            const float added = cheap ? k && tased ? field.read(screen_a, screen_b, k + 1) : 0 : k == 1 ? wave + electric.mix[3] : k == 2 ? wave * 2 + glow * electric.mix[2] + electric.mix[3] * 10 : 0;
            out[to * 3 + k] = std::clamp((c[k] * terms.mix[0] + pale) * part + added, 0.f, 1.f);
        }
    }
    if (exact && tased) {
        // The material as it is written: two pictures mixed by the strength, each with its own place.
        still = out;
        const float much = std::min(1.f, 5 * hit.taser), beat = taser.beat(hit.taser_time);
        for (int y = 0; y < kHeight; ++y) for (int x = 0; x < kWidth; ++x) {
            const float a = (x + .5f) / kWidth, b = (y + .5f) / kHeight;
            const float n = beat * electric.cloud(taser, 0, a, b);
            const float m = beat * electric.cloud(taser, 1, a, b);
            const float sx = std::clamp((1 - .2f * n) * a * kWidth - .5f, 0.f, kWidth - 1.001f), sy = std::clamp((1 - .2f * m) * b * kHeight - .5f, 0.f, kHeight - 1.001f);
            const float gx = a * TaserPicture::columns, gy = b * TaserPicture::rows, fx = gx - int(gx), fy = gy - int(gy);
            const auto* r = &taser.round[size_t(gy) * (TaserPicture::columns + 1) + size_t(gx)];
            const float round = ((r[0] * (1 - fx) + r[1] * fx) * (1 - fy) +
                                 (r[TaserPicture::columns + 1] * (1 - fx) + r[TaserPicture::columns + 2] * fx) * fy) / 255 / TaserPicture::round_scale;
            const float tint[3] = {0, .5f * 5 * round * n + .02f, 5 * round * (n + .25f) + .2f};
            const float px = sx - int(sx), py = sy - int(sy);
            const size_t i = size_t(sy) * kWidth + size_t(sx), to = size_t(y) * kWidth + x;
            for (int k = 0; k < 3; ++k) {
                const float seen = (still[i * 3 + k] * (1 - px) + still[(i + 1) * 3 + k] * px) * (1 - py) +
                                   (still[(i + kWidth) * 3 + k] * (1 - px) + still[(i + kWidth + 1) * 3 + k] * px) * py;
                out[to * 3 + k] = std::clamp(still[to * 3 + k] + (seen + tint[k] - still[to * 3 + k]) * much, 0.f, 1.f);
            }
        }
    }
    return out;
}

// The blur of a fast run after the grade. `way`: 8, the places of the PC; 4, grade_speed_f; 0, with effects_cheap.flag.
std::vector<float> speed_picture(const MePostSettings& s, const View& v, const Picture& scene, float amount, int way) {
    using namespace vita;
    PostLut lut;
    lut.rebuild_me(s, v.gamma);
    std::vector<PostLut::Row> direct(PostLut::direct_size);
    lut.direct(direct.data());
    const float gain = v.exposure / lut.peak;
    std::vector<float> from(scene.rgb.size()), out(from.size());
    for (size_t i = 0; i < from.size(); ++i)
        from[i] = std::round(std::clamp(xbox_linear_to_gamma_fast(std::max(0.f, scene.rgb[i]) * gain), 0.f, 1.f) * 255) / 255;
    const auto read = [&](float x, float y, int k) {
        x = std::clamp(x, 0.f, kWidth - 1.001f), y = std::clamp(y, 0.f, kHeight - 1.001f);
        const size_t i = size_t(y) * kWidth + size_t(x);
        const float fx = x - int(x), fy = y - int(y);
        const float up = from[i * 3 + k] * (1 - fx) + from[i * 3 + 3 + k] * fx, low = from[(i + kWidth) * 3 + k] * (1 - fx) + from[(i + kWidth) * 3 + 3 + k] * fx;
        return up * (1 - fy) + low * fy;
    };
    static constexpr float place4[4] = {.05833f, .30682f, .55357f, .79167f}, weight4[4] = {.41667f, .30556f, .19444f, .08333f};
    static constexpr float place3[3] = {.1131f, .47917f, .79167f}, weight3[3] = {.58333f, .33333f, .08333f};
    static const vita::SpeedMesh mesh;
    for (int y = 0; y < kHeight; ++y) for (int x = 0; x < kWidth; ++x) {
        const float a = (x + .5f) / kWidth * 2 - 1, b = 1 - (y + .5f) / kHeight * 2, far = std::sqrt(a * a + b * b);
        const float line = vita::SpeedMesh::line(a, b) * amount;
        const int ring = far < .75f ? 0 : far < .95f ? 1 : 2;
        const int reads = way ? way : line == 0 ? 1 : vita::SpeedMesh::reads(mesh.longest[ring] * amount);
        for (int k = 0; k < 3; ++k) {
            float c = 0;
            for (int i = 0; i < reads; ++i) {
                const float at = reads == 8 ? i / 8.f : reads == 4 ? place4[i] : reads == 3 ? place3[i] : 0;
                const float share = reads == 8 ? (8 - i) / 36.f : reads == 4 ? weight4[i] : reads == 3 ? weight3[i] : 1;
                c += read(x + line * at * kWidth, y + line * at * kHeight, k) * share;
            }
            out[(size_t(y) * kWidth + x) * 3 + k] = std::clamp(way ? lut.last_pass(nullptr, c, k) : PostLut::read(direct.data(), PostLut::direct_size, c, k), 0.f, 1.f);
        }
    }
    return out;
}

// How far two pictures are apart, in steps of 255: the mean, what 1 channel in 1000 goes over, the most.
void picture_gap(const std::vector<float>& a, const std::vector<float>& b, double out[3]) {
    std::vector<float> all(a.size());
    out[0] = 0;
    for (size_t i = 0; i < a.size(); ++i) all[i] = std::abs(std::round(a[i] * 255) - std::round(b[i] * 255)), out[0] += all[i];
    out[0] /= double(a.size());
    std::nth_element(all.begin(), all.end() - all.size() / 1000, all.end());
    out[1] = all[all.size() - all.size() / 1000];
    out[2] = *std::max_element(all.begin(), all.end());
}

struct Sum {
    int pixels = 0, bad = 0;
    double a[3]{}, b[3]{}, gap = 0, light_a[3]{}, light_b[3]{};
    float at[3]{}, worst = 0;
    std::map<int, int> levels;
};

int run(int argc, char** argv) {
    std::map<std::string, std::string> arg;
    for (int i = 1; i + 1 < argc; i += 2) arg[argv[i]] = argv[i + 1];
    if (argc % 2 == 0 || !arg.count("--scenes") || !arg.count("--cameras"))
        fail("usage: me_path_view --scenes <chapter dir> --cameras <tsv> [--captures <dir>] [--report <tsv>] "
             "[--pictures <dir>] [--threads 6] [--data <game data> --plain <dir> --chapter SP01b [--chapters table.tsv]] [--gamma 2]");
    if (arg.count("--chapters")) {
        if (!arg.count("--data") || !arg.count("--chapter")) fail("--chapters requires --data and --chapter");
        std::ifstream table(arg.at("--chapters"));
        if (!table) fail("cannot open " + arg.at("--chapters"));
        for (const auto& id : campaign::add_chapters(table))
            if (id == arg.at("--chapter")) fail("conflicting chapter " + id);
    }
    const auto views = read_views(arg["--cameras"]);
    vita::decals = !arg.count("--decals") || arg["--decals"] != "0";
    if (arg.count("--decal-pull")) decal_pull = std::stof(arg["--decal-pull"]);
    decals_exact = arg.count("--decals-exact") && arg["--decals-exact"] != "0";
    const int threads = arg.count("--threads") ? std::stoi(arg["--threads"]) : 6;
    const float screen_gamma = arg.count("--gamma") ? std::stof(arg["--gamma"]) : kMeDisplayGamma;
    const FlareScene lens(arg.count("--flares") ? arg["--flares"] : "");  // FILE SECONDS NAME X Y Z ...
    const bool hazy = arg.count("--haze") && arg["--haze"] != "0", glows = arg.count("--bloom") && arg["--bloom"] != "0";
    const fs::path root = arg["--scenes"], pictures = arg["--pictures"], captures = arg["--captures"];
    height_fog = arg.count("--fog");
    if (!pictures.empty()) fs::create_directories(pictures);
    std::ofstream report;
    if (arg.count("--report")) report.open(arg["--report"]);
    std::ofstream depths;  // --depths: only the distance at the middle of each view and the share of it that lies 400, 800, 2000 behind
    if (arg.count("--depths")) depths.open(arg["--depths"]);
    report << "camera\tagainst\tdraw\tmaterial\tlight_map\tlevels\tpixels\tbad\tworst\tours\treference\tlight\treference_light\tat\n";

    // --surfaces: each material of each view beside the capture, with the grade and without, the light of the air when it is
    // asked for, and by how much its light would have to grow to give the PC colour.
    std::ofstream surfaces;
    if (arg.count("--surfaces")) surfaces.open(arg["--surfaces"]);
    surfaces << "camera\tmaterial\tpixels\tpc\tours\twith_air\tno_grade\tlinear\tlight\tlight_factor\tpc_white\twhite\n";

    int red = 0, against_pc = 0;
    for (size_t first = 0; first < views.size();) {
        size_t last = first;
        while (last < views.size() && views[last].zone == views[first].zone) ++last;
        const auto dir = root / views[first].zone / "scene";
        fs::path file;
        for (const auto& e : fs::directory_iterator(dir)) if (e.path().extension() == ".vsc") file = e.path();
        std::string why;
        Zone zone;
        {
            vita::SceneData scene;
            vita::SceneLods lods;
            if (!load_scene_file(file.string(), &scene, &why)) fail(file.string() + ": " + why);
            if (arg.count("--bodies") && arg["--bodies"] != "0")
                for (auto& d : scene.draws)
                    if (d.binding_index >= 0 && scene.bindings[size_t(d.binding_index)].body()) d.flags &= ~vita::kSceneInitiallyHidden;
            if (!load_scene_lods(file.string() + ".vsl", file.string(), scene, &lods, &why, false)) fail(file.string() + ": " + why);
            if (arg.count("--wear")) wear(scene, arg["--wear"]);
            if (!zone.open(std::move(scene), std::move(lods), &why)) fail(file.string() + ": " + why);
        }
        const auto& scene = zone.scene;
        std::vector<Chain> chains(scene.textures.size());
        {
            std::atomic<size_t> next{0};
            std::mutex mutex;
            std::string bad;
            std::vector<std::thread> pool;
            for (int t = 0; t < threads; ++t) pool.emplace_back([&] {
                for (size_t i; (i = next++) < chains.size();) {
                    TextureData tex;
                    std::string reason;
                    const auto own = dir / scene.textures[i], shared = root / "textures" / scene.textures[i];
                    if (!read_vita_texture((fs::exists(own) ? own : shared).string(), &tex, &reason) ||
                        !read_chain(tex, &chains[i], &reason)) {
                        std::lock_guard<std::mutex> lock(mutex);
                        bad = scene.textures[i] + ": " + reason;
                    }
                }
            });
            for (auto& t : pool) t.join();
            if (!bad.empty()) fail(bad);
        }
        std::vector<Grade> grade;
        if (arg.count("--data")) grade = grades(arg["--data"], arg.count("--plain") ? arg["--plain"] : root.string(),
                                                arg.count("--chapter") ? arg["--chapter"] : "SP01b", views, first, last);
        const Textures texture = [&](int i) -> const Chain& { return chains[i]; };
        // --people DIR: the people of DIR/<camera>.people, with --people-light rooftop, shade or exact.
        std::map<std::string, Chain> faces;
        std::mutex faces_lock;
        const auto face = [&](const std::string& name) -> const Chain* {
            std::lock_guard<std::mutex> lock(faces_lock);
            auto [it, fresh] = faces.try_emplace(name);
            if (fresh) {
                TextureData tex;
                std::string reason;
                const auto at = root / "characters" / (name + ".vtex");
                if (!read_vita_texture(at.string(), &tex, &reason) || !read_chain(tex, &it->second, &reason))
                    fail(at.string() + ": " + reason);
            }
            return &it->second;
        };
        const auto paint = [&](const Geometry& geometry, const View& view) {
            auto p = draw(scene, geometry, texture, view, kWidth, kHeight);
            if (arg.count("--people")) {
                const auto file = fs::path(arg.at("--people")) / (view.name + ".people");
                if (fs::exists(file)) {
                    std::vector<Person> people;
                    PeopleFile(file.string(), false).people(people);
                    const auto way = arg.count("--people-light") ? arg.at("--people-light") : "shade";
                    if (!arg.count("--no-shadows")) add_shadows(people, view, p);
                    add_people(people, way == "rooftop" ? PeopleLight::Rooftop : way == "exact" ? PeopleLight::Exact : PeopleLight::Shade,
                               face, view, p);
                }
            }
            return p;
        };

        // The stream depends on every camera before it, the pictures do not.
        struct Job { size_t view; Geometry geometry; std::vector<int8_t> levels; };
        std::mutex order;
        size_t next = first;
        std::map<size_t, std::string> lines;
        const auto with_particles = [&](Picture p, const View& view) {
            const auto file = fs::path(arg.count("--particles") ? arg["--particles"] : "") / (view.name + ".particles");
            if (arg.count("--particles") && fs::exists(file)) me::ParticlePicture(file.string(), arg["--particle-textures"]).over(view, p);
            return p;
        };
        const auto work = [&] {
            for (;;) {
                Job job;
                {
                    std::lock_guard<std::mutex> lock(order);
                    if (next == last) return;
                    job.view = next++;
                    job.geometry = zone.move(views[job.view], job.view == first ? 60 : 2);
                    job.levels = zone.applied;
                }
                const auto& v = views[job.view];
                const auto made = [&](const Geometry& geometry, const View& view) {
                    auto p = with_particles(paint(geometry, view), view);
                    if (hazy && !grade.empty()) add_haze(grade[job.view - first].haze, view, p);
                    lens.add(view, p, kWidth, kHeight, 1, false);
                    return p;
                };
                const auto ours = made(job.geometry, v);
                if (depths.is_open()) {
                    // What the eye rests on, and how much of the picture is well behind it.
                    const float eye = ours.depth[size_t(kHeight / 2) * kWidth + kWidth / 2];
                    size_t behind[3]{};
                    for (float z : ours.depth) for (int k = 0; k < 3; ++k) behind[k] += z > eye + std::array{400.f, 800.f, 2000.f}[k];
                    std::lock_guard<std::mutex> lock(order);
                    depths << v.zone << '\t' << v.name << '\t' << eye;
                    for (size_t n : behind) depths << '\t' << double(n) / ours.depth.size();
                    depths << std::endl;
                    continue;
                }
                const auto full = made(zone.full, v);
                const bool has_pc = !captures.empty() && fs::exists(captures / (v.name + ".bmp"));
                const auto pc = has_pc ? capture(captures / (v.name + ".bmp")) : std::vector<float>{};
                std::ostringstream text;
                // What the screen shows: the exposure of the capture, then the grade when the data is given.
                const auto screen = [&](const Picture& p) {
                    std::vector<float> out(p.rgb.size());
                    for (size_t i = 0; i < out.size() / 3; ++i) {
                        if (grade.empty()) for (int k = 0; k < 3; ++k) out[i * 3 + k] = p.at(v, i, k);
                        else graded(grade[job.view - first], &p.rgb[i * 3], v.exposure, v.gamma, &out[i * 3]);
                    }
                    return out;
                };
                const auto seen = screen(ours), whole = screen(full);
                if (arg.count("--fog") && !grade.empty()) {
                    // --fog <dir>: captures of the PC with its fog switched off; --captures holds those with it.
                    const auto& g = grade[job.view - first];
                    const fs::path bare = fs::path(arg["--fog"]) / (v.name + ".bmp");
                    const auto shown = [&](const Picture& p, const View& at) {
                        std::vector<float> out(p.rgb.size());
                        for (size_t i = 0; i < out.size(); i += 3) graded(g, &p.rgb[i], at.exposure, at.gamma, &out[i]);
                        return out;
                    };
                    // A shot does not say its exposure: the one that gives the brightness of the shot without fog.
                    View w = v;
                    if (fs::exists(bare)) {
                        const auto clear = capture(bare);
                        const double want = std::accumulate(clear.begin(), clear.end(), 0.);
                        float low = .25f, high = 4;
                        for (int step = 0; step < 12; ++step) {
                            w.exposure = std::sqrt(low * high);
                            const auto now = shown(ours, w);
                            (std::accumulate(now.begin(), now.end(), 0.) < want ? low : high) = w.exposure;
                        }
                    }
                    auto exact = ours, console = ours;
                    add_fog(g.fog, w, exact, true), add_fog(g.fog, w, console, false);
                    const auto seen = shown(ours, w), a = shown(exact, w), b = shown(console, w);
                    double way[3], effect[3], pc_effect = 0, apart = 0, was = 0, is = 0;
                    picture_gap(a, b, way), picture_gap(seen, a, effect);
                    const bool both = has_pc && fs::exists(bare);
                    if (both) {
                        const auto clear = capture(bare);
                        for (size_t i = 0; i < a.size(); ++i) {
                            const double change = (pc[i] - clear[i]) * 255;
                            pc_effect += std::abs(change), apart += std::abs(change - (a[i] - seen[i]) * 255);
                            was += std::abs(pc[i] - seen[i]) * 255, is += std::abs(pc[i] - a[i]) * 255;
                        }
                    }
                    const double n = double(a.size());
                    std::printf("fog %s %s: exposure %.2f, %d layers; ours changes %.2f, most %.0f; console from exact %.2f, 1 in 1000 over %.0f", v.zone.c_str(),
                                v.name.c_str(), w.exposure, g.fog.count, effect[0], effect[2], way[0], way[1]);
                    if (both) std::printf("; the PC changes %.2f, ours differs from that by %.2f; picture from the PC %.2f, without fog %.2f", pc_effect / n,
                                          apart / n, is / n, was / n);
                    std::printf("\n");
                    if (!pictures.empty()) {
                        write_ppm(pictures / (v.name + ".clear.ppm"), [&](size_t i, int k) { return seen[i * 3 + k]; });
                        write_ppm(pictures / (v.name + ".fog.ppm"), [&](size_t i, int k) { return a[i * 3 + k]; });
                        write_ppm(pictures / (v.name + ".fogconsole.ppm"), [&](size_t i, int k) { return b[i * 3 + k]; });
                    }
                    continue;
                }
                if (arg.count("--hit") && !grade.empty()) {
                    const auto hit = read_hit(arg["--hit"]);
                    vita::TaserPicture taser;
                    if (arg.count("--taser")) {
                        std::ifstream file(arg["--taser"], std::ios::binary);
                        if (!taser.read(std::vector<uint8_t>(std::istreambuf_iterator<char>(file), {}))) fail("--taser: not a taser.fx");
                    }
                    const auto pc_way = hit_picture(grade[job.view - first], v, ours, hit, taser, true);
                    const auto our_way = hit_picture(grade[job.view - first], v, ours, hit, taser, false);
                    double sum = 0, moved = 0;
                    int far = 0, most = 0;
                    for (size_t i = 0; i < our_way.size(); ++i) {
                        const float gap = std::abs(our_way[i] - pc_way[i]) * 255;
                        sum += gap, moved += std::abs(pc_way[i] - seen[i]) * 255;
                        far += gap > 8, most = std::max(most, int(gap));
                    }
                    std::printf("hit %s: gap to the PC way %.2f of 255 (the hit itself %.1f), over 8: %.2f %%, worst %d\n",
                                v.name.c_str(), sum / our_way.size(), moved / our_way.size(), 100. * far / our_way.size(), most);
                    if (arg.count("--cheap")) {
                        const auto light = hit_picture(grade[job.view - first], v, ours, hit, taser, false, true);
                        double effect[3], cost[3], left[3], right[3];
                        picture_gap(seen, our_way, effect), picture_gap(our_way, light, cost);
                        picture_gap(our_way, pc_way, left), picture_gap(light, pc_way, right);
                        std::printf("cheap hit %s %s: effect mean %.2f most %.0f; cheap from full mean %.3f, 1 in 1000 over %.0f, most %.0f; from the PC way full %.2f cheap %.2f\n",
                                    v.zone.c_str(), v.name.c_str(), effect[0], effect[2], cost[0], cost[1], cost[2], left[0], right[0]);
                        if (!pictures.empty()) write_ppm(pictures / (v.name + ".hitcheap.ppm"), [&](size_t i, int k) { return light[i * 3 + k]; });
                    }
                    if (!pictures.empty()) {
                        write_ppm(pictures / (v.name + ".hit.ppm"), [&](size_t i, int k) { return our_way[i * 3 + k]; });
                        write_ppm(pictures / (v.name + ".hitpc.ppm"), [&](size_t i, int k) { return pc_way[i * 3 + k]; });
                    }
                }
                if (arg.count("--speed") && !grade.empty()) {
                    const float amount = std::stof(arg["--speed"]);
                    const auto way = [&](int n) { return speed_picture(grade[job.view - first], v, ours, amount, n); };
                    const auto pc_way = way(8), our_way = way(4), light = way(0);
                    double effect[3], cost[3], left[3], right[3];
                    picture_gap(seen, our_way, effect), picture_gap(our_way, light, cost);
                    picture_gap(our_way, pc_way, left), picture_gap(light, pc_way, right);
                    std::printf("cheap speed %s %s: effect mean %.2f most %.0f; cheap from full mean %.3f, 1 in 1000 over %.0f, most %.0f; from the PC way full %.3f cheap %.3f\n",
                                v.zone.c_str(), v.name.c_str(), effect[0], effect[2], cost[0], cost[1], cost[2], left[0], right[0]);
                    if (!pictures.empty()) {
                        write_ppm(pictures / (v.name + ".speed.ppm"), [&](size_t i, int k) { return our_way[i * 3 + k]; });
                        write_ppm(pictures / (v.name + ".speedcheap.ppm"), [&](size_t i, int k) { return light[i * 3 + k]; });
                    }
                }
                if (std::any_of(ours.added.begin(), ours.added.end(), [](uint8_t a) { return a != 0; })) {
                    // Additive light: how far from the PC where it falls, and how far the measured rooms are
                    // from the depth that the PC reads.
                    auto deep = v;
                    deep.true_depth = true;
                    const auto exact = screen(made(job.geometry, deep));
                    if (!pictures.empty())
                        write_ppm(pictures / (v.name + ".depth.ppm"), [&](size_t i, int k) { return exact[i * 3 + k]; });
                    double off[2]{}, light = 0;
                    float most = 0;
                    int n = 0, far = 0;
                    for (size_t i = 0; i < ours.added.size(); ++i) {
                        if (!ours.added[i]) continue;
                        ++n;
                        float gap = 0;
                        for (int k = 0; k < 3; ++k) {
                            gap = std::max(gap, std::abs(seen[i * 3 + k] - exact[i * 3 + k]));
                            if (has_pc) {
                                off[0] += std::abs(seen[i * 3 + k] - pc[i * 3 + k]) / 3;
                                light += (seen[i * 3 + k] - pc[i * 3 + k]) / 3;
                            }
                        }
                        off[1] += gap;
                        far += gap > .03f;
                        most = std::max(most, gap);
                    }
                    char b[200];
                    std::snprintf(b, sizeof b, "%s\tadded\t-1\tadditive light\toff the PC %.4f, brighter by %.4f\t-\t%d\t%d\t%.3f\troom against depth %.4f\n",
                                  v.name.c_str(), off[0] / n, light / n, n, far, most, off[1] / n);
                    text << b;
                }
                for (int against = 0; against < (has_pc ? 2 : 1); ++against) {
                    std::map<int, Sum> draws;
                    for (int y = 1; y + 1 < kHeight; ++y) for (int x = 1; x + 1 < kWidth; ++x) {
                        const size_t i = size_t(y) * kWidth + x;
                        if (ours.vertex[i] < 0) continue;
                        const int d = zone.owner[ours.vertex[i]];
                        const auto same = [&](size_t j) { return ours.vertex[j] >= 0 && zone.owner[ours.vertex[j]] == d &&
                                                                 full.vertex[j] >= 0 && zone.owner[full.vertex[j]] == d; };
                        // A silhouette moves with the level of detail: that is not a fault of colour.
                        if (!same(i) || !same(i - 1) || !same(i + 1) || !same(i - kWidth) || !same(i + kWidth)) continue;
                        float a[3], b[3];
                        for (int k = 0; k < 3; ++k) {
                            a[k] = seen[i * 3 + k];
                            b[k] = against ? pc[i * 3 + k] : whole[i * 3 + k];
                        }
                        const float gap = hue_gap(a, b);
                        auto& s = draws[d];
                        ++s.pixels;
                        if (gap <= kColour) continue;
                        ++s.bad;
                        s.gap += gap;
                        for (int k = 0; k < 3; ++k) {
                            s.a[k] += a[k]; s.b[k] += b[k];
                            s.light_a[k] += ours.light[i * 3 + k]; s.light_b[k] += full.light[i * 3 + k];
                        }
                        float r[2] = {(x + .5f) / kWidth * 2 - 1, 1 - (y + .5f) / kHeight * 2};
                        const float tx = std::tan(v.fov * 3.14159265f / 360), ty = tx * kHeight / kWidth;
                        const float cy = std::cos(v.yaw), sy = std::sin(v.yaw), cp = std::cos(v.pitch), sp = std::sin(v.pitch);
                        const float z = ours.depth[i];
                        const float p[3] = {v.eye[0] + z * (cy * cp - r[0] * tx * sy - r[1] * ty * cy * sp),
                                            v.eye[1] + z * (sy * cp + r[0] * tx * cy - r[1] * ty * sy * sp),
                                            v.eye[2] + z * (sp + r[1] * ty * cp)};
                        ++s.levels[zone.level_at(job.levels, d, p)];
                        if (gap > s.worst) { s.worst = gap; std::copy_n(p, 3, s.at); }
                    }
                    for (const auto& [d, s] : draws) {
                        if (s.bad < kMinPixels) continue;
                        const auto& source = scene.draws[d];
                        (against ? against_pc : red)++;
                        const auto& m = scene.materials[source.material_index];
                        std::string levels;
                        for (auto [l, n] : s.levels) levels += (levels.empty() ? "" : " ") + std::to_string(l) + ":" + std::to_string(n);
                        char b[512];
                        std::snprintf(b, sizeof b, "%s\t%d\t%d\t%.3f\t%.2f %.2f %.2f\t%.2f %.2f %.2f\t%.3f %.3f %.3f\t%.3f %.3f %.3f\t%.0f %.0f %.0f",
                                      levels.c_str(), s.pixels, s.bad, s.worst, s.a[0] / s.bad, s.a[1] / s.bad, s.a[2] / s.bad,
                                      s.b[0] / s.bad, s.b[1] / s.bad, s.b[2] / s.bad, s.light_a[0] / s.bad, s.light_a[1] / s.bad,
                                      s.light_a[2] / s.bad, s.light_b[0] / s.bad, s.light_b[1] / s.bad, s.light_b[2] / s.bad,
                                      s.at[0], s.at[1], s.at[2]);
                        text << v.name << '\t' << (against ? "pc" : "full") << '\t' << d << '\t' << m.name << '\t'
                             << ((m.flags & vita::kMaterialVertexLight) ? "vertices" : source.lightmap_index < 0 ? "none"
                                 : scene.lightmaps[source.lightmap_index].name) << '\t' << b << '\n';
                    }
                }
                if ((hazy || glows) && !grade.empty() && arg.count("--cheap")) {
                    // Off, full and cheap, on the same picture.
                    const auto one = [&](bool h, bool g, bool cheap) { return console_picture(grade[job.view - first], v,
                        [&](const View& view) { return with_particles(paint(job.geometry, view), view); }, h, g, cheap); };
                    const auto off = one(false, false, false), full = one(hazy, glows, false), light = one(hazy, glows, true);
                    double effect[3], cost[3], left[3]{}, right[3]{};
                    picture_gap(off, full, effect), picture_gap(full, light, cost);
                    if (has_pc) picture_gap(full, pc, left), picture_gap(light, pc, right);
                    std::printf("cheap %s %s: effect mean %.2f most %.0f; cheap from full mean %.3f, 1 in 1000 over %.0f, most %.0f; from the PC full %.2f cheap %.2f\n",
                                v.zone.c_str(), v.name.c_str(), effect[0], effect[2], cost[0], cost[1], cost[2], left[0], right[0]);
                    if (!pictures.empty()) {
                        write_ppm(pictures / (v.name + ".off.ppm"), [&](size_t i, int k) { return off[i * 3 + k]; });
                        write_ppm(pictures / (v.name + ".whole.ppm"), [&](size_t i, int k) { return full[i * 3 + k]; });
                        write_ppm(pictures / (v.name + ".cheap.ppm"), [&](size_t i, int k) { return light[i * 3 + k]; });
                    }
                    continue;
                }
                std::vector<float> air;
                if (surfaces.is_open() && has_pc && !grade.empty()) {
                    if (hazy || glows) air = console_picture(grade[job.view - first], v,
                        [&](const View& view) { auto p = with_particles(paint(job.geometry, view), view); lens.add(view, p, kWidth, kHeight, 1, false); return p; }, hazy, glows);
                    struct Row { size_t n = 0, pc_white = 0, white = 0; double pc[3]{}, ours[3]{}, air[3]{}, plain[3]{}, linear[3]{}, light[3]{}; };
                    std::map<int, Row> rows;
                    for (int y = 1; y + 1 < kHeight; ++y) for (int x = 1; x + 1 < kWidth; ++x) {
                        const size_t i = size_t(y) * kWidth + x;
                        const auto material = [&](size_t j) { return ours.vertex[j] < 0 ? -1 : scene.draws[zone.owner[ours.vertex[j]]].material_index; };
                        const int m = material(i);
                        if (m < 0 || ours.added[i] || m != material(i - 1) || m != material(i + 1) || m != material(i - kWidth) || m != material(i + kWidth)) continue;
                        auto& r = rows[m];
                        ++r.n;
                        const auto white = [](const float* c) { return c[0] > .996f && c[1] > .996f && c[2] > .996f; };
                        r.pc_white += white(&pc[i * 3]);
                        r.white += white(air.empty() ? &seen[i * 3] : &air[i * 3]);
                        for (int k = 0; k < 3; ++k) {
                            r.pc[k] += pc[i * 3 + k], r.ours[k] += seen[i * 3 + k], r.plain[k] += ours.at(v, i, k);
                            r.linear[k] += ours.rgb[i * 3 + k], r.light[k] += ours.light[i * 3 + k];
                            r.air[k] += air.empty() ? 0 : air[i * 3 + k];
                        }
                    }
                    std::lock_guard<std::mutex> lock(order);
                    for (auto& [m, r] : rows) {
                        if (r.n < 150) continue;
                        for (auto* c : {r.pc, r.ours, r.air, r.plain, r.linear, r.light}) for (int k = 0; k < 3; ++k) c[k] /= double(r.n);
                        const auto grey = [](const auto& c) { return c[0] * .3 + c[1] * .59 + c[2] * .11; };
                        float low = 1 / 16.f, high = 16;
                        for (int step = 0; step < 30; ++step) {
                            const float middle = std::sqrt(low * high);
                            float in[3], out[3];
                            for (int k = 0; k < 3; ++k) in[k] = float(r.linear[k]) * middle;
                            graded(grade[job.view - first], in, v.exposure, v.gamma, out);
                            (grey(out) < grey(r.pc) ? low : high) = middle;
                        }
                        surfaces << v.name << '\t' << scene.materials[m].name << '\t' << r.n;
                        for (auto* c : {r.pc, r.ours, r.air, r.plain, r.linear, r.light}) {
                            char b[64];
                            std::snprintf(b, sizeof b, "\t%.3f %.3f %.3f", c[0], c[1], c[2]);
                            surfaces << b;
                        }
                        surfaces << '\t' << low << '\t' << r.pc_white << '\t' << r.white << std::endl;
                    }
                }
                if (!pictures.empty() && (hazy || glows) && !grade.empty()) {
                    const auto shown = console_picture(grade[job.view - first], v,
                        [&](const View& view) { auto p = with_particles(paint(job.geometry, view), view); lens.add(view, p, kWidth, kHeight, 1, true); return p; }, hazy, glows);
                    write_ppm(pictures / (v.name + ".console.ppm"), [&](size_t i, int k) { return shown[i * 3 + k]; });
                }
                if (!pictures.empty()) {
                    write_ppm(pictures / (v.name + ".ours.ppm"), [&](size_t i, int k) { return seen[i * 3 + k]; });
                    write_ppm(pictures / (v.name + ".full.ppm"), [&](size_t i, int k) { return whole[i * 3 + k]; });
                    write_ppm(pictures / (v.name + ".light.ppm"), [&](size_t i, int k) {
                        return std::sqrt(std::max(0.f, ours.light[i * 3 + k] * v.exposure)); });
                }
                if (!grade.empty()) {
                    const Finish finish(grade[job.view - first], ours, screen_gamma);
                    std::vector<float> shown(ours.rgb.size()), exact(ours.rgb.size());
                    double worst = 0;
                    size_t steps = 0;
                    for (size_t i = 0; i < ours.vertex.size(); ++i) {
                        finish.shown(&ours.rgb[i * 3], &shown[i * 3]);
                        finish.exact(&ours.rgb[i * 3], &exact[i * 3]);
                        const float gap = hue_gap(&shown[i * 3], &exact[i * 3]);
                        steps += gap > .01f;
                        worst = std::max(worst, double(gap));
                    }
                    // The last pass as before and with the table of 256 levels, on the bytes of the scene.
                    std::vector<vita::PostLut::Row> direct(vita::PostLut::direct_size);
                    finish.lut.direct(direct.data());
                    float gap[256][3], largest = 0;
                    int step[256][3];
                    for (int i = 0; i < 256; ++i) for (int k = 0; k < 3; ++k) {
                        const float was = finish.lut.last_pass(nullptr, i / 255.f, k) * 255, is = finish.lut.last_pass(direct.data(), i / 255.f, k) * 255;
                        gap[i][k] = std::fabs(was - is), step[i][k] = std::abs(int(was + .5f) - int(is + .5f));
                        largest = std::max(largest, gap[i][k]);
                    }
                    double mean = 0;
                    size_t moved = 0;
                    int most = 0;
                    for (size_t i = 0; i < ours.rgb.size(); ++i) {
                        const int level = int(Finish::encode(std::max(0.f, ours.rgb[i]) * finish.exposure / vita::PostLut::range(finish.settings)) * 255 + .5f);
                        mean += gap[level][i % 3], moved += step[level][i % 3] > 0, most = std::max(most, step[level][i % 3]);
                    }
                    std::printf("table %s %s: all levels at most %.4f of 255; picture mean %.5f, %.3f %% one step apart, most %d\n", v.zone.c_str(),
                                v.name.c_str(), largest, mean / ours.rgb.size(), 100. * moved / ours.rgb.size(), most);
                    char b[160];
                    std::snprintf(b, sizeof b, "%s\tstore\t-1\t8-bit target\texposure %.3f\t-\t%zu\t%zu\t%.3f\n", v.name.c_str(),
                                  finish.exposure, ours.vertex.size(), steps, worst);
                    text << b;
                    if (!pictures.empty()) {
                        write_ppm(pictures / (v.name + ".shown.ppm"), [&](size_t i, int k) { return shown[i * 3 + k]; });
                        write_ppm(pictures / (v.name + ".exact.ppm"), [&](size_t i, int k) { return exact[i * 3 + k]; });
                    }
                }
                std::lock_guard<std::mutex> lock(order);
                lines[job.view] = text.str();
            }
        };
        std::vector<std::thread> pool;
        for (int t = 0; t < threads; ++t) pool.emplace_back(work);
        for (auto& t : pool) t.join();
        for (const auto& [i, text] : lines) report << text;
        first = last;
    }
    std::cout << views.size() << " cameras, " << red << " surfaces changed by a level of detail, " << against_pc
              << " surfaces with another hue than the PC\n";
    return red ? 1 : 0;
}
}  // namespace

int main(int argc, char** argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception& e) {
        std::cerr << "me_path_view: " << e.what() << '\n';
        return 2;
    }
}
