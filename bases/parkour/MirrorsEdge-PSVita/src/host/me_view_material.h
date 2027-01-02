#pragma once

// A material without a picture for its diffuse colour: glass, a lens, one plain colour. Its graph says what it
// shows as a function of the direction of the eye, which the character shader of the Vita does not read. So the
// cook runs the graph for the directions of a half sphere and writes the mean, as one picture with its opacity.
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/instance.h"
#include "core/particle_source.h"
#include "core/texture.h"
#include "core/ue_math.h"
#include "host/me_aircraft.h"

namespace amr {

// Linear light, from the top left corner. The picture repeats.
struct MeFlatImage {
    int width = 0, height = 0;
    std::vector<std::array<float, 4>> pixels;

    std::array<float, 4> sample(float u, float v) const {
        const float x = (u - std::floor(u)) * width - .5f, y = (v - std::floor(v)) * height - .5f;
        const int ix = int(std::floor(x)), iy = int(std::floor(y));
        std::array<float, 4> out{};
        for (int j = 0; j < 2; ++j)
            for (int i = 0; i < 2; ++i) {
                const float weight = (i ? x - ix : 1.f - (x - ix)) * (j ? y - iy : 1.f - (y - iy));
                const auto& p = pixels[size_t((iy + j + height) % height) * width + size_t((ix + i + width) % width)];
                for (int c = 0; c < 4; ++c) out[c] += weight * p[c];
            }
        return out;
    }
};

class MeViewMaterial {
public:
    using Four = std::array<float, 4>;
    std::function<const MeCubeImage*(Object*)> cube;
    std::function<const MeFlatImage*(Object*)> flat;

    // Reads the graph. A node that this class does not know is an error: the picture would be a guess.
    void read(Object* material) {
        if (!apt::is_a(material, "Material")) throw std::runtime_error(material->path() + ": not a material of its own");
        name_ = material->path();
        const int blend = apt::property(material, "BlendMode").as<uint8_t>(PropKind::Byte);
        if (blend > 2) throw std::runtime_error(name_ + ": blend mode " + std::to_string(blend));
        translucent_ = blend == 2;
        normal_ = apt::property(material, "Normal").field("Expression").object();
        emissive_ = input(material, "EmissiveColor", true);
        diffuse_ = input(material, "DiffuseColor", true);
        opacity_ = input(material, "Opacity", true);
        if (emissive_.node < 0 && diffuse_.node < 0) throw std::runtime_error(name_ + ": no colour");
    }
    bool translucent() const { return translucent_; }

    // The mean of what reaches the eye over a round surface, where a direction counts as much as the area that it
    // shows. The opacity is the mean cover, and the colour the one that gives the mean light with that cover.
    TextureData picture(const std::string& name) const {
        const int side = pictures_ ? 128 : 4;
        const auto eyes = directions(pictures_ ? 96 : 4096);
        std::vector<float> rgb(size_t(side) * side * 3);
        std::vector<float> cover(size_t(side) * side);
        for (int y = 0; y < side; ++y)
            for (int x = 0; x < side; ++x) {
                const size_t at = size_t(y) * side + x;
                if (!pictures_ && at) {
                    std::copy_n(rgb.begin(), 3, rgb.begin() + 3 * at);
                    cover[at] = cover[0];
                    continue;
                }
                const float uv[2] = {(x + .5f) / side, (y + .5f) / side};
                std::array<double, 3> light{};
                double open = 0;
                for (const auto& eye : eyes) {
                    const auto e = value(emissive_, eye, uv), d = value(diffuse_, eye, uv);
                    const float o = !translucent_ || opacity_.node < 0 ? 1.f : std::clamp(value(opacity_, eye, uv)[0], 0.f, 1.f);
                    for (int c = 0; c < 3; ++c) light[c] += double(std::max(0.f, e[c] + d[c])) * o;
                    open += o;
                }
                cover[at] = float(open / double(eyes.size()));
                for (int c = 0; c < 3; ++c) rgb[3 * at + c] = open > 0 ? std::min(1.f, float(light[c] / open)) : 0.f;
            }
        auto out = encode_linear_bc1(name, std::move(rgb), side, side);
        if (translucent_) add_cover(out, std::move(cover));
        return out;
    }

    // Every direction once: x and y on the surface, z towards its normal. The thing itself can stand in any way in the
    // world, so each direction comes with another turn of it.
    struct View {
        Vec3 at;
        Quat turn;
    };
    static std::vector<View> directions(int count) {
        std::vector<View> out;
        for (int i = 0; i < count; ++i) {
            const float square = (i + .5f) / count, turn = 2.39996323f * i, r = std::sqrt(square);
            const auto part = [&](double step) { return float(std::fmod((i + 1) * step, 1.)); };
            const float a = part(.8191725134), b = part(.6710436067) * 6.2831853f, c = part(.5497004779) * 6.2831853f;
            const float low = std::sqrt(1.f - a), high = std::sqrt(a);
            out.push_back({{r * std::cos(turn), r * std::sin(turn), std::sqrt(1.f - square)},
                           {low * std::sin(b), low * std::cos(b), high * std::sin(c), high * std::cos(c)}});
        }
        return out;
    }

private:
    enum class Op { Constant, Add, Multiply, OneMinus, Clamp, Fresnel, Eye, Turn, Lerp, Range, Power, Flat, Cube };
    struct Input {
        int node = -1;
        std::array<bool, 4> mask{};
        bool masked = false;
    };
    struct Node {
        Op op = Op::Constant;
        Input a, b, c;
        Four number{};
        const MeCubeImage* cube = nullptr;
        const MeFlatImage* flat = nullptr;
    };

    std::string name_;
    Object* normal_ = nullptr;
    std::vector<Node> nodes_;
    std::map<Object*, int> known_;
    Input emissive_, diffuse_, opacity_;
    bool translucent_ = false, pictures_ = false;

    Input input(Object* owner, const char* pin, bool optional = false) {
        const auto value = apt::property(owner, pin);
        auto* expression = value.field("Expression").object();
        Input out;
        if (!expression) {
            if (optional) return out;
            throw std::runtime_error(name_ + ": nothing in " + pin + " of " + owner->path());
        }
        out.node = node(expression);
        const char* const parts[] = {"MaskR", "MaskG", "MaskB", "MaskA"};
        out.masked = value.field("Mask").as<int32_t>(PropKind::Int) != 0;
        for (int i = 0; i < 4; ++i) out.mask[i] = value.field(parts[i]).as<int32_t>(PropKind::Int) != 0;
        return out;
    }

    int node(Object* o) {
        const auto found = known_.find(o);
        if (found != known_.end()) {
            if (found->second < 0) throw std::runtime_error(name_ + ": a loop in the graph");
            return found->second;
        }
        known_[o] = -1;
        const auto type = [&](const char* name) { return names().str(o->cls->name) == std::string("MaterialExpression") + name; };
        const auto number = [&](const char* field, float missing = 0.f) {
            return apt::property(o, field).as<float>(PropKind::Float, missing);
        };
        Node n;
        if (type("Constant") || type("ScalarParameter")) {
            n.number.fill(number(type("Constant") ? "R" : "DefaultValue"));
        } else if (type("Constant3Vector") || type("Constant4Vector")) {
            n.number = {number("R"), number("G"), number("B"), type("Constant4Vector") ? number("A") : 0.f};
        } else if (type("VectorParameter")) {
            const auto colour = apt::property(o, "DefaultValue");
            const char* const parts[] = {"R", "G", "B", "A"};
            for (int i = 0; i < 4; ++i) n.number[i] = colour.field(parts[i]).as<float>(PropKind::Float);
        } else if (type("Add") || type("Multiply")) {
            n.op = type("Add") ? Op::Add : Op::Multiply;
            n.a = input(o, "A"), n.b = input(o, "B");
        } else if (type("OneMinus")) {
            n.op = Op::OneMinus;
            n.a = input(o, "Input");
        } else if (type("ConstantClamp")) {
            n.op = Op::Clamp;
            n.a = input(o, "Input");
            n.number = {number("Min"), number("Max", 1.f)};
        } else if (type("Clamp")) {
            n.op = Op::Range;
            n.a = input(o, "Input"), n.b = input(o, "Min"), n.c = input(o, "Max");
        } else if (type("Fresnel")) {
            // The directions are counted from the normal that the material gives its surface.
            auto* normal = apt::property(o, "Normal").field("Expression").object();
            if (normal && normal != normal_) unknown(o, "with another normal than its surface");
            n.op = Op::Fresnel;
            n.number[0] = number("Exponent", 3.f);
        } else if (type("ReflectionVector")) {
            n.op = Op::Eye;
        } else if (type("Transform")) {  // from the surface to the world, the camera or the thing
            n.op = Op::Turn;
            n.a = input(o, "Input");
        } else if (type("LinearInterpolate")) {
            n.op = Op::Lerp;
            n.a = input(o, "A"), n.b = input(o, "B"), n.c = input(o, "Alpha");
        } else if (type("Power")) {
            n.op = Op::Power;
            n.a = input(o, "Base"), n.b = input(o, "Exponent");
        } else if (type("TextureSample") || type("TextureSampleParameter2D") || type("TextureSampleParameterCube")) {
            auto* texture = apt::property(o, "Texture").object();
            auto* at = apt::property(o, "Coordinates").field("Expression").object();
            if (texture && apt::is_a(texture, "TextureCube")) {
                if (!at) unknown(o, "a cube without a direction");
                n.op = Op::Cube;
                n.a = input(o, "Coordinates");
                n.cube = cube(texture);
            } else {
                if (at && (names().str(at->cls->name) != "MaterialExpressionTextureCoordinate" ||
                           apt::property(at, "CoordinateIndex").as<int32_t>(PropKind::Int) != 0 ||
                           apt::property(at, "UTiling").as<float>(PropKind::Float, 1.f) != 1.f ||
                           apt::property(at, "VTiling").as<float>(PropKind::Float, 1.f) != 1.f)) unknown(o, "a picture that moves or repeats");
                n.op = Op::Flat;
                n.flat = flat(texture);
                pictures_ = true;
            }
        } else {
            unknown(o, "a node without a rule");
        }
        nodes_.push_back(n);
        return known_[o] = int(nodes_.size()) - 1;
    }

    [[noreturn]] void unknown(Object* o, const char* what) const {
        throw std::runtime_error(name_ + ": " + names().str(o->cls->name) + ", " + what);
    }

    // One number stands for all the channels.
    Four value(const Input& in, const View& eye, const float uv[2]) const {
        if (in.node < 0) return {};
        const auto all = value(nodes_[size_t(in.node)], eye, uv);
        if (!in.masked) return all;
        Four out{};
        int count = 0;
        for (int i = 0; i < 4; ++i)
            if (in.mask[size_t(i)]) out[size_t(count++)] = all[size_t(i)];
        if (count == 1) out.fill(out[0]);
        return out;
    }

    Four value(const Node& n, const View& eye, const float uv[2]) const {
        const auto each = [](const auto& what) {
            Four out;
            for (size_t i = 0; i < 4; ++i) out[i] = what(i);
            return out;
        };
        const auto a = value(n.a, eye, uv), b = value(n.b, eye, uv), c = value(n.c, eye, uv);
        switch (n.op) {
            case Op::Constant: return n.number;
            case Op::Add: return each([&](size_t i) { return a[i] + b[i]; });
            case Op::Multiply: return each([&](size_t i) { return a[i] * b[i]; });
            case Op::OneMinus: return each([&](size_t i) { return 1.f - a[i]; });
            case Op::Clamp: return each([&](size_t i) { return std::min(std::max(a[i], n.number[0]), n.number[1]); });
            case Op::Range: return each([&](size_t i) { return std::min(std::max(a[i], b[i]), c[i]); });
            case Op::Fresnel: return each([&](size_t) { return std::pow(std::max(1.f - std::max(eye.at.z, 0.f), .0001f), n.number[0]); });
            case Op::Eye: return {eye.at.x, eye.at.y, eye.at.z, 0.f};
            case Op::Turn: {
                const auto v = quat_rotate(eye.turn, {a[0], a[1], a[2]});
                return {v.x, v.y, v.z, 0.f};
            }
            case Op::Lerp: return each([&](size_t i) { return a[i] + (b[i] - a[i]) * c[i]; });
            case Op::Power: return each([&](size_t i) { return std::pow(std::max(a[i], 0.f), b[0]); });
            case Op::Flat: return n.flat->sample(uv[0], uv[1]);
            case Op::Cube: {
                const auto rgb = n.cube->sample({a[0], a[1], a[2]});
                return {rgb[0], rgb[1], rgb[2], 1.f};
            }
        }
        return {};
    }

    static void add_cover(TextureData& picture, std::vector<float> cover) {
        for (auto& mip : picture.mips) {
            const int w = mip.width, h = mip.height, blocks = (w / 4) * (h / 4);
            std::vector<uint8_t> data(size_t(blocks) * 16);
            for (int b = 0; b < blocks; ++b) {
                uint8_t alpha[16];
                for (int i = 0; i < 16; ++i)
                    alpha[i] = uint8_t(std::lround(255.f * cover[size_t((b / (w / 4)) * 4 + i / 4) * w + size_t((b % (w / 4)) * 4 + i % 4)]));
                encode_bc3_alpha(alpha, data.data() + b * 16);
                std::copy_n(mip.data.begin() + b * 8, 8, data.begin() + b * 16 + 8);
            }
            mip.data.swap(data);
            mip.bulk_count = mip.bulk_size = int32_t(mip.data.size());
            std::vector<float> next(size_t(w / 2) * (h / 2));
            for (int y = 0; y < h / 2; ++y)
                for (int x = 0; x < w / 2; ++x)
                    next[size_t(y) * (w / 2) + x] = .25f * (cover[size_t(2*y) * w + 2*x] + cover[size_t(2*y) * w + 2*x + 1] +
                                                          cover[size_t(2*y + 1) * w + 2*x] + cover[size_t(2*y + 1) * w + 2*x + 1]);
            cover.swap(next);
        }
        picture.format = TextureFormat::DXT5;
    }
};

}  // namespace amr
