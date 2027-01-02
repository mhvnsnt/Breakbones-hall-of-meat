// The flares of the lens: ui/flares.fx, written by me_cook_ui from the LensFlare objects and their materials, and the light
// that they put on the screen. No GXM here: the cook, the host tools and the renderer use the same numbers.
// The rules are those of the PC, at 0x010a0230 (place), 0x0109efc0 (values), 0x0109f450 (cone) and 0x0109ec50 (what hides it).
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "core/me_flare.h"
#include "vita/camera.h"

namespace amr { namespace vita {
// A distribution, as the PC reads it: equal steps, and straight lines between them.
struct FlareCurve {
    float start = 0, scale = 0;
    int width = 1;  // numbers in a step
    std::vector<float> values;

    void at(float x, float* out) const {
        const int steps = int(values.size()) / width;
        if (!steps) return void(std::fill_n(out, width, 0.f));
        const float place = std::min(std::max((x - start) * scale, 0.f), float(steps - 1));
        const int low = int(place), high = std::min(low + 1, steps - 1);
        for (int k = 0; k < width; ++k) {
            const float a = values[size_t(low * width + k)], b = values[size_t(high * width + k)];
            out[k] = a + (b - a) * (place - low);
        }
    }
    float operator()(float x) const { float out = 0; if (width == 1) at(x, &out); return out; }
};

// What a material does with the numbers that are the same in the whole square, in the order of a stack.
struct FlareStep {
    enum Op : uint8_t { Constant, Time, Distance, Ray, Intensity, Occlusion, Depth, Alpha,
                        Add, Subtract, Multiply, Divide, Power, Min, Max, Invert, Abs, Frac, Floor, Sine, Cosine, If, kOps };
    uint8_t op = Constant;
    float value = 0;
    static int takes(int op) { return op < Add ? 0 : op == If ? 5 : op <= Max ? 2 : 1; }
};
struct FlareInputs { float time = 0, distance = 0, ray = 0, intensity = 1, occlusion = 1, depth = 0, alpha = 1; };

inline float flare_strength(const std::vector<FlareStep>& steps, const FlareInputs& in) {
    float stack[16];
    int n = 0;
    for (const auto& s : steps) {
        const int takes = FlareStep::takes(s.op);
        if (n < takes || n - takes >= 15) return 0;
        n -= takes;
        const float *x = stack + n, a = takes ? x[0] : 0, b = takes > 1 ? x[1] : 0;
        const float turn = s.value > 0 ? a * 6.28318531f / s.value : a;
        float r = 0;
        switch (s.op) {
        case FlareStep::Constant: r = s.value; break;
        case FlareStep::Time: r = in.time; break;
        case FlareStep::Distance: r = in.distance; break;
        case FlareStep::Ray: r = in.ray; break;
        case FlareStep::Intensity: r = in.intensity; break;
        case FlareStep::Occlusion: r = in.occlusion; break;
        case FlareStep::Depth: r = in.depth; break;
        case FlareStep::Alpha: r = in.alpha; break;
        case FlareStep::Add: r = a + b; break;
        case FlareStep::Subtract: r = a - b; break;
        case FlareStep::Multiply: r = a * b; break;
        case FlareStep::Divide: r = b ? a / b : 0; break;
        case FlareStep::Power: r = std::pow(std::max(a, 0.f), b); break;
        case FlareStep::Min: r = std::min(a, b); break;
        case FlareStep::Max: r = std::max(a, b); break;
        case FlareStep::Invert: r = 1 - a; break;
        case FlareStep::Abs: r = std::abs(a); break;
        case FlareStep::Frac: r = a - std::floor(a); break;
        case FlareStep::Floor: r = std::floor(a); break;
        case FlareStep::Sine: r = std::sin(turn); break;
        case FlareStep::Cosine: r = std::cos(turn); break;
        case FlareStep::If: r = std::abs(a - b) > s.value ? x[a >= b ? 2 : 4] : x[3]; break;
        default: return 0;
        }
        stack[n++] = r;
    }
    return n == 1 && std::isfinite(stack[0]) ? stack[0] : 0;
}

// A square picture that holds the square root of the light, 1 at the brightest: DXT1, with its smaller pictures.
struct FlareImage {
    static constexpr int rings = 32;
    uint16_t side = 0, levels = 0;
    std::array<uint8_t, rings> most{};  // the most that a ring around the middle holds, out to the corners
    std::vector<uint8_t> blocks;
    static size_t bytes(int side, int levels) {
        size_t all = 0;
        for (int i = 0; i < levels; ++i) all += size_t(std::max(side >> i, 4)) * size_t(std::max(side >> i, 4)) / 2;
        return all;
    }
};

// light = min(colour^power * inside * pictures, limit) * outside. Two pictures: the green of one times the green of the other.
struct FlareMaterial {
    int8_t image[2] = {-1, -1};
    uint8_t power = 1, limited = 0;
    float spin[2]{};  // radians in a second
    float tint[3]{1, 1, 1};
    std::vector<FlareStep> inside, outside;
};

struct FlareElement {
    enum Curve { Scaling, AxisScaling, Rotation, Color, Alpha, FarScale, FarColor, FarAlpha, kCurves };
    static int width(int curve) { return curve == AxisScaling || curve == Color || curve == FarScale || curve == FarColor ? 3 : 1; }
    float ray = 0, size[2]{};
    uint8_t material = 0, by_source_distance = 0, to_the_edge = 0, source_color = 0;
    std::array<FlareCurve, kCurves> curves;
};

struct FlareLook {
    std::string name;
    float box = 0;      // half the side of the box that has to be seen
    FlareCurve seen;    // share of the screen that this box fills -> strength
    std::vector<FlareElement> elements;
};

// Reads or writes every field in the same order.
struct FlareFile {
    std::vector<FlareImage> images;
    std::vector<FlareMaterial> materials;
    std::vector<FlareLook> looks;

    const FlareLook* find(const std::string& name) const {
        const auto it = std::lower_bound(looks.begin(), looks.end(), name, [](const FlareLook& l, const std::string& n) { return l.name < n; });
        return it != looks.end() && it->name == name ? &*it : nullptr;
    }
    std::vector<uint8_t> write() const {
        Out out;
        const_cast<FlareFile*>(this)->pass(out);
        return std::move(out.data);
    }
    bool read(const std::vector<uint8_t>& data) {
        In in{data.data(), data.data() + data.size()};
        FlareFile file;
        file.pass(in);
        if (!in.good || in.at != in.end) return false;
        for (const auto& i : file.images)
            if (i.side < 4 || i.side > 1024 || (i.side & (i.side - 1)) || !i.levels || i.blocks.size() != FlareImage::bytes(i.side, i.levels)) return false;
        for (const auto& m : file.materials) {
            for (int i : m.image) if (i >= int(file.images.size())) return false;
            for (const auto* steps : {&m.inside, &m.outside})
                for (const auto& s : *steps) if (s.op >= FlareStep::kOps) return false;
        }
        for (const auto& l : file.looks) for (const auto& e : l.elements) {
            if (e.material >= file.materials.size()) return false;
            for (int i = 0; i < FlareElement::kCurves; ++i)
                if (e.curves[size_t(i)].width != FlareElement::width(i)) return false;
        }
        *this = std::move(file);
        return true;
    }

private:
    struct Out {
        std::vector<uint8_t> data;
        void raw(void* p, size_t n) { const auto* b = static_cast<uint8_t*>(p); data.insert(data.end(), b, b + n); }
        void mark() { data = {'M', 'F', 'L', '1'}; }
        uint32_t count(size_t n) { uint32_t v = uint32_t(n); raw(&v, 4); return v; }
    };
    struct In {
        const uint8_t *at, *end;
        bool good = true;
        void raw(void* p, size_t n) {
            if (!good || size_t(end - at) < n) return good = false, void(std::memset(p, 0, n));
            std::memcpy(p, at, n), at += n;
        }
        void mark() { char m[4]; raw(m, 4); good = good && !std::memcmp(m, "MFL1", 4); }
        uint32_t count(size_t) { uint32_t v = 0; raw(&v, 4); if (v > size_t(end - at)) good = false, v = 0; return v; }
    };
    template<class S, class T> static void one(S& s, T& v) { s.raw(&v, sizeof v); }
    template<class S, class T> static void all(S& s, std::vector<T>& v) {
        v.resize(s.count(v.size()));
        if (v.size() > size_t(1) << 24) return;
        for (auto& x : v) one(s, x);
    }
    template<class S> static void steps(S& s, std::vector<FlareStep>& v) {
        v.resize(s.count(v.size()));
        for (auto& x : v) one(s, x.op), one(s, x.value);
    }
    template<class S> static void curve(S& s, FlareCurve& c) {
        one(s, c.start), one(s, c.scale), one(s, c.width), all(s, c.values);
        if (c.width != 1 && c.width != 3) c.width = 1, c.values.clear();
    }
    template<class S> void pass(S& s) {
        s.mark();
        images.resize(s.count(images.size()));
        for (auto& i : images) {
            one(s, i.side), one(s, i.levels), one(s, i.most);
            i.blocks.resize(s.count(i.blocks.size()));
            s.raw(i.blocks.data(), i.blocks.size());
        }
        materials.resize(s.count(materials.size()));
        for (auto& m : materials) {
            one(s, m.image), one(s, m.power), one(s, m.limited), one(s, m.spin), one(s, m.tint);
            steps(s, m.inside), steps(s, m.outside);
        }
        looks.resize(s.count(looks.size()));
        for (auto& l : looks) {
            l.name.resize(s.count(l.name.size()));
            s.raw(l.name.data(), l.name.size());
            one(s, l.box), curve(s, l.seen);
            l.elements.resize(s.count(l.elements.size()));
            for (auto& e : l.elements) {
                one(s, e.ray), one(s, e.size), one(s, e.material), one(s, e.by_source_distance), one(s, e.to_the_edge), one(s, e.source_color);
                for (auto& c : e.curves) curve(s, c);
            }
        }
    }
};

// The eye, for the places on the screen.
struct FlareView {
    CameraAxes axes;
    Vec3 eye;
    float tan_x, tan_y, znear, zfar;
    FlareView(const Camera& c, float aspect)
        : axes(camera_axes(c)), eye{c.x, c.y, c.z}, tan_y(std::tan(c.fov_y * .5f)), znear(c.znear), zfar(c.zfar) { tan_x = tan_y * aspect; }
    // x and y of the screen, -1 to 1, and the depth.
    std::array<float, 3> place(const Vec3& p) const {
        const Vec3 d{p.x - eye.x, p.y - eye.y, p.z - eye.z};
        const auto along = [&](const Vec3& a) { return d.x * a.x + d.y * a.y + d.z * a.z; };
        const float z = along(axes.forward), w = std::max(z, 1e-3f);
        return {along(axes.right) / (w * tan_x), along(axes.up) / (w * tan_y), z};
    }
};

// The strength of the cone, 0x0109f450. The way of the cone and the eye in degrees; the two angles are added with their signs.
inline float flare_cone(const MeFlare& f, const Vec3& eye) {
    if (f.outer_cone == 0 && f.radius == 0) return 1;
    Vec3 n{f.at.x - eye.x, f.at.y - eye.y, f.at.z - eye.z};
    const float far = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
    if (f.radius != 0 && far > f.radius) return 0;
    if (f.outer_cone == 0) return 1;
    if (far > 1e-4f) n = {n.x / far, n.y / far, n.z / far};
    const auto &x = f.facing, &z = f.up;
    constexpr float degrees = 57.2957795f;
    const float across = std::acos(std::clamp(-(n.x * x.x + n.y * x.y + n.z * x.z), -1.f, 1.f)) * degrees;
    if (across > 90) return 0;
    const float above = std::asin(std::clamp(n.x * z.x + n.y * z.y + n.z * z.z, -1.f, 1.f)) * degrees;
    const float sum = (n.x * x.y - n.y * x.x < 0 ? -across : across) + (n.y * z.x - n.x * z.y < 0 ? -above : above);
    const float angle = std::abs(sum * f.cone_fudge);
    const float inner = std::clamp(f.inner_cone, 0.f, 89.99f), outer = std::clamp(f.outer_cone, inner + .001f, 89.991f);
    return angle <= inner ? 1 : angle > outer ? 0 : 1 - (angle - inner) / (outer - inner);
}

// The box around a flare. The strength of the flare follows the share of the screen where this box is in front of the scene.
// The PC counts its pixels without leaving out the far sides (0x0103b6f3), so a free box counts twice.
inline void flare_box(const FlareLook& look, const MeFlare& flare, Vec3 out[8]) {
    for (int i = 0; i < 8; ++i)
        out[i] = {flare.at.x + (i & 1 ? look.box : -look.box), flare.at.y + (i & 2 ? look.box : -look.box),
                  flare.at.z + (i & 4 ? look.box : -look.box)};
}
constexpr uint16_t flare_box_sides[36] = {0, 1, 2, 2, 1, 3, 4, 6, 5, 5, 6, 7, 0, 4, 1, 1, 4, 5, 2, 3, 6, 6, 3, 7, 0, 2, 4, 4, 2, 6, 1, 5, 3, 3, 5, 7};

// Triangles for the screen, all of them in front of everything.
struct FlarePicture {
    struct Vertex { float x, y, z, uv[2][2], light[4]; };  // light: colour, and the most it may become
    struct Batch { int image[2]; uint32_t first, count; bool veil; };
    static constexpr int most_flares = 32, most_vertices = 1024, most_indices = 3072;
    // The pixels cost, not the corners: a sun in the middle of the screen draws 1.55 screens, one lamp of a train 1.2.
    // What would go over this is left out, so the largest lights have to come first.
    static constexpr float most_screens = 1.6f;
    float screens = 0;
    std::vector<Vertex> vertices;
    std::vector<uint16_t> indices;
    std::vector<Batch> batches;

    bool split_veils = false;
    void clear() { vertices.clear(), indices.clear(), batches.clear(), screens = 0; }

    // `seen`: the share of the screen that its box fills, in front of the scene. `gain`: from linear light to the stored scene.
    void add(const FlareFile& file, const FlareLook& look, const MeFlare& flare, const FlareView& view, float seen, double seconds, float gain) {
        const auto source = view.place(flare.at);
        if (source[2] <= view.znear) return;
        FlareInputs in;
        in.occlusion = look.seen(seen);
        in.intensity = flare_cone(flare, view.eye);
        if (in.occlusion <= 0 || in.intensity <= 0) return;
        in.depth = source[2] - view.znear;
        const float dx = flare.at.x - view.eye.x, dy = flare.at.y - view.eye.y, dz = flare.at.z - view.eye.z;
        const float far = std::sqrt(dx * dx + dy * dy + dz * dz);
        for (const auto& e : look.elements) {
            const auto& m = file.materials[e.material];
            const auto number = [&](FlareElement::Curve c, float x, float* out) { e.curves[c].at(x, out); };
            const float x = source[0] * (1 - 2 * e.ray), y = source[1] * (1 - 2 * e.ray);
            const float radial = e.to_the_edge ? std::max(std::abs(x), std::abs(y)) : std::sqrt(x * x + y * y);
            in.ray = e.ray;
            in.distance = .5f * std::sqrt((source[0] - x) * (source[0] - x) + (source[1] - y) * (source[1] - y));
            const float at = e.by_source_distance ? in.distance : radial;
            float scaling, axis[3], turn, color[3], far_scale[3], far_color[3], alpha, far_alpha;
            number(FlareElement::Scaling, at, &scaling), number(FlareElement::AxisScaling, at, axis);
            number(FlareElement::Rotation, at, &turn), number(FlareElement::Color, at, color), number(FlareElement::Alpha, at, &alpha);
            number(FlareElement::FarScale, far, far_scale), number(FlareElement::FarColor, far, far_color), number(FlareElement::FarAlpha, far, &far_alpha);
            in.alpha = alpha * far_alpha * (e.source_color ? flare.color[3] : 1);
            in.time = float(std::fmod(seconds, 7200.));
            const float inside = flare_strength(m.inside, in), outside = flare_strength(m.outside, in) * gain;
            Vertex v{};
            for (int k = 0; k < 3; ++k) {
                const float c = color[k] * far_color[k] * (e.source_color ? flare.color[k] : 1);
                v.light[k] = std::max(m.tint[k] * inside * outside, 0.f);
                for (int i = 0; i < m.power; ++i) v.light[k] *= std::max(c, 0.f);
            }
            v.light[3] = m.limited ? std::max(outside, 0.f) : 1e4f;
            const float half[2] = {.5f * e.size[0] * scaling * axis[0] * far_scale[0], .5f * e.size[1] * scaling * axis[1] * far_scale[1]};
            square(file, m, v, x, y, half, turn, view, seconds);
        }
    }

private:
    void square(const FlareFile& file, const FlareMaterial& m, Vertex v, float x, float y, const float half[2], float turn, const FlareView& view,
                double seconds) {
        constexpr float least = 1.f / 1023;  // a step of the darkest colours
        const float most = std::min(std::max({v.light[0], v.light[1], v.light[2]}), v.light[3]);
        if (!(most > least) || !(std::abs(half[0]) > 0) || !(std::abs(half[1]) > 0)) return;
        // Only as far from the middle as a ring of the pictures still shows.
        int ring = FlareImage::rings;
        const auto root = [&](int i, int r) { return m.image[i] < 0 ? 1.f : file.images[size_t(m.image[i])].most[size_t(r)] / 255.f; };
        for (; ring > 0; --ring) {
            const float light = root(0, ring - 1) * root(1, ring - 1);
            if (light * light * std::max({v.light[0], v.light[1], v.light[2]}) > least) break;
        }
        if (!ring) return;
        const float reach = float(ring) / FlareImage::rings * 1.41421356f;  // of half a side
        const float c = std::cos(turn), s = std::sin(turn);
        const bool whole = reach >= 1.1f;
        const int corners = whole ? 4 : 12;
        const float wide = std::sqrt(half[0] * half[0] + half[1] * half[1]);
        if (std::abs(x) - wide / view.tan_x > 1 || std::abs(y) - wide / view.tan_y > 1) return;
        if (vertices.size() + size_t(corners) > size_t(most_vertices) || indices.size() + size_t(corners - 2) * 3 > size_t(most_indices)) return;
        float spin[2][2];
        for (int i = 0; i < 2; ++i) {
            const double angle = std::fmod(m.spin[i] * seconds, 6.283185307179586);
            spin[i][0] = float(std::cos(angle)), spin[i][1] = float(std::sin(angle));
        }
        const auto first = uint16_t(vertices.size());
        for (int i = 0; i < corners; ++i) {
            const float angle = whole ? (i + .5f) * 1.57079633f : i * 6.28318531f / 12;
            float p = std::cos(angle), q = std::sin(angle);
            const float edge = 1 / std::max(std::abs(p), std::abs(q));
            const float length = whole ? edge : std::min(edge, reach / .96592583f);
            p *= length, q *= length;
            // The square turns on the film of the camera, where both ways have the same length.
            v.x = x + (p * half[0] * c - q * half[1] * s) / view.tan_x;
            v.y = y + (p * half[0] * s + q * half[1] * c) / view.tan_y;
            for (int k = 0; k < 2; ++k) {
                v.uv[k][0] = .5f + .5f * (spin[k][0] * p - spin[k][1] * q);
                v.uv[k][1] = .5f + .5f * (spin[k][1] * p + spin[k][0] * q);
            }
            vertices.push_back(v);
        }
        float area = 0;  // of the part on the screen, a little too large
        const auto edge = [](float a) { return std::min(std::max(a, -1.f), 1.f); };
        for (int i = 0; i < corners; ++i) {
            const auto &a = vertices[size_t(first + i)], &b = vertices[size_t(first + (i + 1) % corners)];
            area += edge(a.x) * edge(b.y) - edge(b.x) * edge(a.y);
        }
        area = std::abs(area) / 8;
        if (screens + area > most_screens) return vertices.resize(first);
        screens += area;
        const bool veil = split_veils && area > .25f;
        if (batches.empty() || batches.back().veil != veil || batches.back().image[0] != m.image[0] || batches.back().image[1] != m.image[1])
            batches.push_back({{m.image[0], m.image[1]}, uint32_t(indices.size()), 0, veil});
        for (int i = 2; i < corners; ++i)
            for (int k : {0, i - 1, i}) indices.push_back(uint16_t(first + k));
        batches.back().count = uint32_t(indices.size()) - batches.back().first;
    }
};
}}  // namespace amr::vita
