// ui/flares.fx: every LensFlare of FX_LightEffects with its materials, for src/vita/flare_picture.h. A material is taken
// apart by its graph: what is the same in the whole square becomes a list of steps, the rest becomes one or two pictures.
// What does not come apart that way is reported and left out; no material name is looked at.
#pragma once
#include <cstdio>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>

#include "core/instance.h"
#include "core/linker.h"
#include "core/particle_source.h"
#include "core/texture.h"
#include "host/bc1_encode.h"
#include "me_ad_material.h"
#include "vita/flare_picture.h"

namespace amr::me {

inline uint8_t flare_ring_byte(float root) {
    // A smaller image can sample a brighter point than the original maximum.
    if (!(root > 0)) return 0;
    if (root >= 1) return 255;
    return uint8_t(std::ceil(root * 255));
}

inline uint8_t flare_round_byte(float root) {
    if (!(root > 0)) return 0;
    if (root >= 1) return 255;
    return uint8_t(std::lround(root * 255));
}

class FlareCook {
    using Vec = std::array<float, 4>;
    using Loader = std::function<TextureData(Object*)>;
    enum : unsigned { Place = 1, Clock = 2, Number = 4, Colour = 8 };  // what a node depends on

public:
    vita::FlareFile file;
    std::vector<std::string> refused;
    explicit FlareCook(Loader load) : load_(std::move(load)) {}

    void add(Object* look) {
        vita::FlareLook out;
        out.name = names().str(look->name);
        if (apt::property(look, "bUseFixedRelativeBoundingBox").flag()) {
            const auto box = apt::property(look, "FixedRelativeBoundingBox");
            out.box = std::abs(box.field("Max").as<Vec3>(PropKind::Struct).x);
        }
        if (!(out.box > 0)) return void(refused.push_back(out.name + ": no box"));
        out.seen = curve(apt::property(look, "ScreenPercentageMap"), 1);
        const auto part = [&](const apt::Value& e) {
            if (!e.field("bIsEnabled").flag() || !e.field("LFMaterials").array().num) return;
            auto* material = e.field("LFMaterials").element(0).object();
            const auto name = names().str(e.field("ElementName").as<Name>(PropKind::Name));
            try {
                if (!material) throw std::runtime_error("no material");
                if (e.field("LFMaterials").array().num > 1) throw std::runtime_error("more than one material");
                vita::FlareElement part;
                part.ray = e.field("RayDistance").as<float>(PropKind::Float);
                const auto size = e.field("Size").as<Vec3>(PropKind::Struct);
                part.size[0] = size.x, part.size[1] = size.y;
                part.by_source_distance = e.field("bUseSourceDistance").flag();
                part.to_the_edge = e.field("bNormalizeRadialDistance").flag();
                part.source_color = e.field("bModulateColorBySource").flag();
                static const char* const curves[] = {"Scaling", "AxisScaling", "Rotation", "Color", "Alpha", "DistMap_Scale", "DistMap_Color", "DistMap_Alpha"};
                for (int i = 0; i < vita::FlareElement::kCurves; ++i)
                    part.curves[size_t(i)] = curve(e.field(curves[i]), vita::FlareElement::width(i));
                for (float v : curve(e.field("Offset"), 3).values) if (v != 0) throw std::runtime_error("an offset");
                part.material = uint8_t(this->material(material));
                out.elements.push_back(std::move(part));
            } catch (const std::exception& why) {
                refused.push_back(out.name + "." + name + " (" + (material ? names().str(material->name) : "None") + "): " + why.what());
            }
        };
        part(apt::property(look, "SourceElement"));
        const auto others = apt::property(look, "Reflections");
        for (int i = 0; i < others.array().num; ++i) part(others.element(i));
        if (!out.elements.empty()) file.looks.push_back(std::move(out));
    }
    void finish() {
        std::sort(file.looks.begin(), file.looks.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
    }

private:
    struct Input { float u = 0, v = 0; };
    struct Factor { Object* node; int mask; bool outside; };
    struct Edge { Object* node = nullptr; int mask = 0; };

    Loader load_;
    std::map<Object*, int> materials_;
    std::map<Object*, std::unique_ptr<ads::Plane>> planes_;
    std::map<std::string, float> scalars_;
    std::map<std::pair<std::vector<uint8_t>, int>, int> images_;

    static vita::FlareCurve curve(const apt::Value& raw, int width) {
        vita::FlareCurve out;
        out.width = width;
        const auto table = raw.field("LookupTable");
        const int count = table.array().num;
        if (count < 2 + width) throw std::runtime_error("a value without a table");
        if (raw.field("Op").as<uint8_t>(PropKind::Byte) > 1) throw std::runtime_error("a random value");
        if (width == 1 || width == 3) {}
        for (int i = 2; i < count; ++i) out.values.push_back(table.element(i).as<float>(PropKind::Float));
        if (out.values.size() % size_t(width)) throw std::runtime_error("a table of another width");
        out.start = raw.field("LookupTableStartTime").as<float>(PropKind::Float);
        out.scale = raw.field("LookupTableTimeScale").as<float>(PropKind::Float);
        bool same = true;
        for (size_t i = size_t(width); i < out.values.size(); ++i) same = same && out.values[i] == out.values[i % size_t(width)];
        if (same) out.values.resize(size_t(width));
        return out;
    }

    static std::string kind(Object* e) {
        const auto type = apt::type_name(e);
        return type.substr(std::min(type.size(), sizeof("MaterialExpression") - 1));
    }
    static Edge pin(Object* e, const char* name) {
        const auto v = apt::property(e, name);
        Edge out{v.field("Expression").object()};
        if (v.field("Mask").as<int>(PropKind::Int))
            for (const char* k : {"MaskA", "MaskB", "MaskG", "MaskR"}) out.mask = out.mask * 2 + (v.field(k).as<int>(PropKind::Int) != 0);
        return out;
    }
    static std::string tree(Edge edge) {
        auto out = kind(edge.node) + (edge.mask ? ":" + std::to_string(edge.mask) : "") + "(";
        for (const char* p : pins(edge.node)) if (const auto to = pin(edge.node, p); to.node) out += std::string(p) + "=" + tree(to) + " ";
        return out + ")";
    }
    static float number(Object* e, const char* name, float other = 0) { return apt::property(e, name).as<float>(PropKind::Float, other); }

    static const std::vector<const char*>& pins(Object* e) {
        static const std::map<std::string, std::vector<const char*>> all{
            {"Add", {"A", "B"}}, {"Subtract", {"A", "B"}}, {"Multiply", {"A", "B"}}, {"Divide", {"A", "B"}}, {"AppendVector", {"A", "B"}},
            {"OneMinus", {"Input"}}, {"Abs", {"Input"}}, {"Frac", {"Input"}}, {"Floor", {"Input"}}, {"Sine", {"Input"}}, {"Cosine", {"Input"}},
            {"ComponentMask", {"Input"}}, {"ConstantClamp", {"Input"}}, {"Clamp", {"Input", "Min", "Max"}}, {"Power", {"Base", "Exponent"}},
            {"If", {"A", "B", "AGreaterThanB", "AEqualsB", "ALessThanB"}}, {"Rotator", {"Coordinate", "Time"}}, {"TextureSample", {"Coordinates"}},
            {"TextureCoordinate", {}}, {"Time", {}}, {"Constant", {}}, {"Constant3Vector", {}}, {"ScalarParameter", {}}, {"VertexColor", {}},
            {"LensFlareIntensity", {}}, {"LensFlareOcclusion", {}}, {"LensFlareRadialDistance", {}}, {"LensFlareRayDistance", {}},
            {"LensFlareSourceDistance", {}}, {"ScreenPosition", {}}};
        const auto it = all.find(kind(e));
        if (it == all.end()) throw std::runtime_error("unknown " + kind(e));
        return it->second;
    }
    static unsigned needs(Object* e, int mask) {
        const auto type = kind(e);
        unsigned out = 0;
        if (type == "TextureCoordinate" || type == "TextureSample" || (type == "Rotator" && !pin(e, "Coordinate").node)) out |= Place;
        else if (type == "Time" || (type == "Rotator" && !pin(e, "Time").node)) out |= Clock;
        else if (type == "VertexColor") out |= mask == 8 ? Number : Colour;
        else if (type.rfind("LensFlare", 0) == 0 || type == "ScreenPosition") out |= Number;
        for (const char* p : pins(e)) if (const auto edge = pin(e, p); edge.node) out |= needs(edge.node, edge.mask);
        return out;
    }

    // ---- the same in the whole square: steps
    void steps(Edge edge, float missing, std::vector<vita::FlareStep>& out) {
        using S = vita::FlareStep;
        const auto put = [&](int op, float value = 0) { out.push_back({uint8_t(op), value}); };
        auto* e = edge.node;
        if (!e) return put(S::Constant, missing);
        const auto type = kind(e);
        const auto two = [&](int op) { steps(pin(e, "A"), 0, out), steps(pin(e, "B"), 0, out), put(op); };
        const auto one = [&](int op, float value = 0) { steps(pin(e, "Input"), 0, out), put(op, value); };
        if (type == "Constant") put(S::Constant, number(e, "R"));
        else if (type == "ScalarParameter") put(S::Constant, scalar(e));
        else if (type == "Time") put(S::Time);
        else if (type == "LensFlareIntensity") put(S::Intensity);
        else if (type == "LensFlareOcclusion") put(S::Occlusion);
        // The pixel shaders of the PC read the distance to the source under this name (texcoord 2, y).
        else if (type == "LensFlareRadialDistance" || type == "LensFlareSourceDistance") put(S::Distance);
        else if (type == "LensFlareRayDistance") put(S::Ray);
        else if (type == "VertexColor" && edge.mask == 8) put(S::Alpha);
        else if (type == "Add") two(S::Add);
        else if (type == "Subtract") two(S::Subtract);
        else if (type == "Multiply") two(S::Multiply);
        else if (type == "Divide") two(S::Divide);
        else if (type == "OneMinus") one(S::Invert);
        else if (type == "Abs") one(S::Abs);
        else if (type == "Frac") one(S::Frac);
        else if (type == "Floor") one(S::Floor);
        else if (type == "Sine") one(S::Sine, number(e, "Period", 1));
        else if (type == "Cosine") one(S::Cosine, number(e, "Period", 1));
        else if (type == "ComponentMask" && kind(pin(e, "Input").node) == "ScreenPosition" && apt::property(e, "B").flag() &&
                 !apt::property(e, "R").flag() && !apt::property(e, "G").flag() && !apt::property(e, "A").flag()) put(S::Depth);
        else if (type == "ConstantClamp" || type == "Clamp") {
            const bool pins = type == "Clamp";
            steps(pin(e, "Input"), 0, out);
            if (!pins) put(S::Constant, number(e, "Min"));
            else steps(pin(e, "Min"), 0, out);
            put(S::Max);
            if (!pins) put(S::Constant, number(e, "Max", 1));
            else steps(pin(e, "Max"), 1, out);
            put(S::Min);
        } else if (type == "Power") {
            steps(pin(e, "Base"), 0, out), steps(pin(e, "Exponent"), number(e, "ConstExponent", 2), out), put(S::Power);
        } else if (type == "If") {
            for (const char* p : {"A", "B", "AGreaterThanB", "AEqualsB", "ALessThanB"}) steps(pin(e, p), 0, out);
            put(S::If, number(e, "EqualsThreshold", .00001f));
        } else throw std::runtime_error("no step for " + type);
    }
    float scalar(Object* e) {
        const auto it = scalars_.find(names().str(apt::property(e, "ParameterName").as<Name>(PropKind::Name)));
        return it != scalars_.end() ? it->second : number(e, "DefaultValue");
    }

    // ---- by the place in the square: a picture
    const ads::Plane& plane(Object* texture) {
        auto& at = planes_[texture];
        if (!at) at = std::make_unique<ads::Plane>(load_(texture));
        return *at;
    }
    static bool grey(const ads::Plane& p) {
        for (int y = 0; y < 64; ++y) for (int x = 0; x < 64; ++x) {
            const float u = (x + .5f) / 64, v = (y + .5f) / 64, g = p.sample(u, v, 1);
            if (std::abs(p.sample(u, v, 0) - g) > .05f || std::abs(p.sample(u, v, 2) - g) > .05f) return false;
        }
        return true;
    }
    static Vec select(const Vec& v, int mask) {
        if (!mask) return v;
        Vec out{};
        int n = 0;
        for (int k = 0; k < 4; ++k) if (mask >> k & 1) out[size_t(n++)] = v[size_t(k)];
        if (n == 1) out.fill(out[0]);
        return out;
    }
    Vec value(Edge edge, float missing, const Input& in) {
        auto* e = edge.node;
        if (!e) return {missing, missing, missing, missing};
        const auto type = kind(e);
        const auto same = [](float v) { return Vec{v, v, v, v}; };
        const auto map = [&](auto f) {
            Vec a = value(pin(e, "Input"), 0, in);
            for (float& x : a) x = f(x);
            return a;
        };
        const auto both = [&](auto f) {
            Vec a = value(pin(e, "A"), 0, in), b = value(pin(e, "B"), 0, in);
            for (size_t k = 0; k < 4; ++k) a[k] = f(a[k], b[k]);
            return a;
        };
        Vec out{};
        if (type == "Constant") out = same(number(e, "R"));
        else if (type == "ScalarParameter") out = same(scalar(e));
        else if (type == "Constant3Vector") out = {number(e, "R"), number(e, "G"), number(e, "B"), 0};
        else if (type == "TextureCoordinate") out = {in.u * number(e, "UTiling", 1), in.v * number(e, "VTiling", 1), 0, 0};
        else if (type == "Add") out = both([](float a, float b) { return a + b; });
        else if (type == "Subtract") out = both([](float a, float b) { return a - b; });
        else if (type == "Multiply") out = both([](float a, float b) { return a * b; });
        else if (type == "Divide") out = both([](float a, float b) { return b ? a / b : 0; });
        else if (type == "OneMinus") out = map([](float a) { return 1 - a; });
        else if (type == "Abs") out = map([](float a) { return std::abs(a); });
        else if (type == "Rotator") {
            const auto uv = pin(e, "Coordinate").node ? value(pin(e, "Coordinate"), 0, in) : Vec{in.u, in.v, 0, 0};
            const float turn = value(pin(e, "Time"), 0, in)[0] * number(e, "Speed", .25f), c = std::cos(turn), s = std::sin(turn);
            const float x = number(e, "CenterX", .5f), y = number(e, "CenterY", .5f), p = uv[0] - x, q = uv[1] - y;
            out = {c * p - s * q + x, s * p + c * q + y, 0, 0};
        }
        else if (type == "ComponentMask") {
            int mask = 0;
            for (const char* k : {"A", "B", "G", "R"}) mask = mask * 2 + apt::property(e, k).flag();
            out = select(value(pin(e, "Input"), 0, in), mask);
        } else if (type == "AppendVector") out = {value(pin(e, "A"), 0, in)[0], value(pin(e, "B"), 0, in)[0], 0, 0};
        else if (type == "ConstantClamp") {
            const float low = number(e, "Min"), high = number(e, "Max", 1);
            out = map([&](float a) { return std::min(std::max(a, low), high); });
        } else if (type == "Clamp") {
            out = value(pin(e, "Input"), 0, in);
            const Vec low = value(pin(e, "Min"), 0, in), high = value(pin(e, "Max"), 1, in);
            for (size_t k = 0; k < 4; ++k) out[k] = std::min(std::max(out[k], low[k]), high[k]);
        } else if (type == "Power") {
            const Vec a = value(pin(e, "Base"), 0, in), b = value(pin(e, "Exponent"), number(e, "ConstExponent", 2), in);
            for (size_t k = 0; k < 4; ++k) out[k] = std::pow(std::max(a[k], 0.f), b[k]);
        } else if (type == "TextureSample") {
            const auto& p = plane(apt::property(e, "Texture").object());
            const auto uv = pin(e, "Coordinates").node ? value(pin(e, "Coordinates"), 0, in) : Vec{in.u, in.v, 0, 0};
            for (int k = 0; k < 4; ++k) out[size_t(k)] = p.sample(uv[0], uv[1], k);
        } else throw std::runtime_error("no picture of " + type);
        return select(out, edge.mask);
    }

    // The product at the root of the graph. A clamp from 0 to 1 around a part of it splits what is inside from what is outside.
    void split(Edge edge, bool inside_clamp, std::vector<Factor>& out, bool& limited) {
        auto* e = edge.node;
        if (!e) throw std::runtime_error("a missing factor");
        const bool rgb = !edge.mask || edge.mask == 7 || edge.mask == 15;
        if (rgb && kind(e) == "Multiply") {
            split(pin(e, "A"), inside_clamp, out, limited), split(pin(e, "B"), inside_clamp, out, limited);
            return;
        }
        const auto need = needs(e, edge.mask);
        if (rgb && kind(e) == "ConstantClamp" && (need & Colour) && number(e, "Min") == 0 && number(e, "Max", 1) == 1) {
            if (limited) throw std::runtime_error("two limits");
            limited = true;
            return split(pin(e, "Input"), true, out, limited);
        }
        out.push_back({e, edge.mask, !inside_clamp});
    }

    int material(Object* object) {
        if (const auto it = materials_.find(object); it != materials_.end()) return it->second;
        scalars_.clear();
        auto* base = object;
        for (int depth = 0; depth < 16 && apt::is_a(base, "MaterialInstance"); ++depth) {
            const auto rows = apt::property(base, "ScalarParameterValues");
            for (int i = 0; i < rows.array().num; ++i)
                scalars_.emplace(names().str(rows.element(i).field("ParameterName").as<Name>(PropKind::Name)),
                                 rows.element(i).field("ParameterValue").as<float>(PropKind::Float));
            base = apt::property(base, "Parent").object();
        }
        if (!base || !apt::property(base, "BlendMode").property) throw std::runtime_error("no root");
        std::vector<Factor> factors;
        vita::FlareMaterial out;
        bool limited = false;
        split(pin(base, "EmissiveColor"), false, factors, limited);
        out.limited = limited;
        out.power = 0;
        std::vector<Edge> pictures;
        std::vector<std::pair<Object*, float>> spinning;
        bool first[2] = {true, true};
        for (const auto& f : factors) {
            const Edge edge{f.node, f.mask};
            const auto need = needs(f.node, f.mask);
            // Without a limit there is one place only.
            const bool outside = limited && f.outside;
            if (kind(f.node) == "VertexColor" && f.mask != 8) {
                if (outside) throw std::runtime_error("a colour after the limit");
                ++out.power;
            } else if (need == 0 && kind(f.node) == "Constant3Vector") {
                if (outside) throw std::runtime_error("a tint after the limit");
                const auto v = value(edge, 1, {});
                for (int k = 0; k < 3; ++k) out.tint[k] *= v[size_t(k)];
            } else if (!(need & (Place | Colour))) {
                auto& to = outside ? out.outside : out.inside;
                steps(edge, 1, to);
                if (!first[outside]) to.push_back({vita::FlareStep::Multiply, 0});
                first[outside] = false;
            } else if (need == Place) {
                if (outside) throw std::runtime_error("a picture after the limit");
                pictures.push_back(edge);
            } else if (need == (Place | Clock) && kind(f.node) == "TextureSample" && !outside &&
                       (f.mask == 2 || grey(plane(apt::property(f.node, "Texture").object())))) {
                auto* turn = pin(f.node, "Coordinates").node;
                if (!turn || kind(turn) != "Rotator" || (pin(turn, "Time").node && kind(pin(turn, "Time").node) != "Time") ||
                    number(turn, "CenterX", .5f) != .5f || number(turn, "CenterY", .5f) != .5f) throw std::runtime_error("a moving picture");
                if (auto* uv = pin(turn, "Coordinate").node; uv && (kind(uv) != "TextureCoordinate" || number(uv, "UTiling", 1) != 1 || number(uv, "VTiling", 1) != 1))
                    throw std::runtime_error("a moving picture that repeats");
                spinning.push_back({apt::property(f.node, "Texture").object(), number(turn, "Speed", .25f)});
            } else throw std::runtime_error("a part that does not come apart: " + tree(edge));
        }
        for (int i = 0; i < 2; ++i) if (first[i]) (i ? out.outside : out.inside).push_back({vita::FlareStep::Constant, 1});
        if (spinning.size() + (pictures.empty() ? 0 : 1) > 2) throw std::runtime_error("more than two pictures");
        int n = 0;
        for (const auto& [texture, speed] : spinning) {
            const auto& p = plane(texture);
            float most = 0;
            out.image[n] = int8_t(image(p.w, [&](float u, float v) { const float g = p.sample(u, v, 1); return std::array<float, 3>{g, g, g}; }, &most));
            for (float& t : out.tint) t *= most;
            out.spin[n++] = speed;
        }
        if (!pictures.empty()) {
            if (n) throw std::runtime_error("a moving and a still picture");
            int side = 4;
            const std::function<void(Object*)> widest = [&](Object* e) {
                if (kind(e) == "TextureSample") side = std::max(side, plane(apt::property(e, "Texture").object()).w);
                for (const char* p : pins(e)) if (const auto edge = pin(e, p); edge.node) widest(edge.node);
            };
            for (const auto& e : pictures) widest(e.node);
            float most = 0;
            out.image[0] = int8_t(image(side, [&](float u, float v) {
                std::array<float, 3> light{1, 1, 1};
                for (const auto& e : pictures) {
                    const auto c = value(e, 1, {u, v});
                    for (size_t k = 0; k < 3; ++k) light[k] *= std::max(c[k], 0.f);
                }
                return light;
            }, &most));
            for (float& t : out.tint) t *= most;
        }
        file.materials.push_back(std::move(out));
        return materials_[object] = int(file.materials.size()) - 1;
    }

    template<class F> int image(int side, F light, float* most) {
        side = std::min(side, 256);
        const auto draw = [&](int n) {
            std::vector<float> out(size_t(n) * n * 3);
            // Four reads in a texel: the picture of the PC is larger, or lies between two of its texels.
            for (int y = 0; y < n; ++y) for (int x = 0; x < n; ++x) for (int s = 0; s < 4; ++s) {
                const auto c = light((x + .25f + .5f * (s & 1)) / n, (y + .25f + .5f * (s >> 1)) / n);
                for (size_t k = 0; k < 3; ++k) out[(size_t(y) * n + x) * 3 + k] += c[k] / 4;
            }
            return out;
        };
        auto best = draw(side);
        *most = *std::max_element(best.begin(), best.end());
        if (!(*most > 0)) throw std::runtime_error("a black picture");
        // Smaller while the larger one can be made from it, but for one step in a hundred of the root.
        const auto root = [&](float v) { return std::sqrt(std::max(v, 0.f) / *most); };
        while (side > 16) {
            const int n = side / 2;
            const auto less = draw(n);
            double wrong = 0;
            for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x) for (int k = 0; k < 3; ++k) {
                const float u = (x + .5f) / 2 - .5f, v = (y + .5f) / 2 - .5f;
                const int i = int(std::floor(u)), j = int(std::floor(v));
                const auto at = [&](int a, int b) { return root(less[(size_t(std::clamp(b, 0, n - 1)) * n + std::clamp(a, 0, n - 1)) * 3 + k]); };
                const float top = at(i, j) + (at(i + 1, j) - at(i, j)) * (u - i), low = at(i, j + 1) + (at(i + 1, j + 1) - at(i, j + 1)) * (u - i);
                const double d = top + (low - top) * (v - j) - root(best[(size_t(y) * side + x) * 3 + k]);
                wrong += d * d;
            }
            if (std::sqrt(wrong / (side * side * 3.)) > .01) break;
            side = n, best = less;
        }
        vita::FlareImage out;
        out.side = uint16_t(side);
        for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x) {
            const float p = std::abs((x + .5f) / side - .5f) * 2, q = std::abs((y + .5f) / side - .5f) * 2;
            const float far = std::sqrt(p * p + q * q) / 1.41421356f * vita::FlareImage::rings;
            uint8_t v = 0;
            for (int k = 0; k < 3; ++k) {
                const auto channel = flare_ring_byte(root(best[(size_t(y) * side + x) * 3 + k]));
                if (channel > v) v = channel;
            }
            // A texel reaches into the rings beside its own.
            const int reach = 1 + vita::FlareImage::rings / side;
            for (int r = std::max(int(far) - reach, 0); r <= std::min(int(far) + reach, vita::FlareImage::rings - 1); ++r)
                out.most[size_t(r)] = std::max(out.most[size_t(r)], v);
        }
        for (int n = side; n >= 4; n /= 2) {
            for (int by = 0; by < n; by += 4) for (int bx = 0; bx < n; bx += 4) {
                uint8_t px[16][3], block[8];
                for (int i = 0; i < 16; ++i) for (int k = 0; k < 3; ++k)
                    px[i][k] = flare_round_byte(root(best[(size_t(by + i / 4) * n + bx + i % 4) * 3 + k]));
                encode_bc1_block(px, block);
                out.blocks.insert(out.blocks.end(), block, block + 8);
            }
            ++out.levels;
            if (n > 4) best = draw(n / 2);
        }
        const auto [it, fresh] = images_.emplace(std::pair{out.blocks, side}, int(file.images.size()));
        if (fresh) file.images.push_back(std::move(out));
        return it->second;
    }
};

}  // namespace amr::me
