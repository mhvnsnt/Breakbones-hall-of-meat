#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <functional>
#include <optional>

#include <limits>
#include <map>
#include <set>
#include <sstream>

#include "core/material.h"
#include "core/mesh.h"
#include "host/bc3_alpha.h"
#include "host/me_aircraft.h"
#include "me_ad_material.h"
#include "me_material_parameters.h"
#include "vita/lightmap_math.h"
#include "vita/scene_file.h"

namespace amr::me {

namespace diffuse {

// The engine material is drawn in an empty slot after component overrides.
// Use the loaded export, including the authored default diffuse texture.
inline Object* surface_material(Linker& lk, Object* mat) {
    return mat ? mat : lk.find("EngineMaterials.DefaultMaterial","Material");
}

// Resolve the selected path of an instance, closest override first. Native
// permutation tables are needed only if a switch is actually encountered.
// Why a texture cannot be a colour, or null. The PC says it: a normal map has its own compression,
// and data is stored without sRGB. The art also names its masks, gloss and occlusion by suffix.
inline const char* not_a_colour(const Object* texture) {
    if (!texture) return nullptr;
    const auto packing = apt::property(texture,"CompressionSettings").as<uint8_t>(PropKind::Byte);
    if (packing == 1 || packing == 3) return "normal-map";  // TC_Normalmap, TC_NormalmapAlpha
    if (const auto srgb = apt::property(texture,"SRGB"); srgb.property && !srgb.flag()) return "linear-data";
    auto name = names().str(texture->name);
    std::transform(name.begin(),name.end(),name.begin(),[](unsigned char c) { return char(std::tolower(c)); });
    const auto at = name.rfind('_');
    const auto suffix = at == std::string::npos ? std::string() : name.substr(at+1);
    // A letter after _D_ can be the variant of a painting, including n.
    // The compression and colour space above still take precedence.
    if (suffix == "n") return name.size()>=4 && name.compare(name.size()-4,4,"_d_n")==0 ? nullptr : "normal-map";
    if (name.find("_d_") != std::string::npos) return nullptr;
    for (const char* s : {"s","spec","m","mask","ao","o"}) if (suffix == s) return "mask";
    return nullptr;
}

struct Inputs {
    Object* base;
    std::vector<Object*> instances;
    std::vector<std::vector<uint8_t>> tables;

    // Index overrides before lowering any pin. First insertion wins, including
    // scalar zero and black. The original property storage belongs to the linker.
    std::map<std::pair<std::string, uint64_t>, apt::Value> overrides;
    explicit Inputs(Object* material) : base(material) {
        while (instances.size() < 16 && apt::is_a(base, "MaterialInstance")) {
            instances.push_back(base);
            for (auto list : {"VectorParameterValues","ScalarParameterValues","TextureParameterValues"}) {
                auto rows = apt::property(base,list);
                for (int i = 0; i < rows.array().num; ++i) {
                    auto row = rows.element(i);
                    auto name = row.field("ParameterName").as<Name>(PropKind::Name);
                    auto v = row.field("ParameterValue");
                    // The artists left some parameters without a name. "None" is a name like any other.
                    if (row.data && v.data &&
                        (std::strcmp(list,"TextureParameterValues") != 0 || v.object()))
                        overrides.emplace(std::make_pair(list,name_key(name)),v);
                }
            }
            base = apt::property(base, "Parent").object();
        }
    }

    apt::Value value(Object* e, const char* list, const char* fallback) const {
        const auto key = apt::property(e, "ParameterName").as<Name>(PropKind::Name);
        auto it = overrides.find({list,name_key(key)});
        if (it != overrides.end()) return it->second;
        return apt::property(e, fallback);
    }

    int setting(Object* e, bool mask = false) {
        if (tables.empty() && !instances.empty()) {
            tables.resize(instances.size());
            for (size_t i = 0; i < instances.size(); ++i) {
                auto* obj = instances[i];
                if (!apt::property(obj, "bHasStaticPermutationResource").flag()) continue;
                if (!obj->package || obj->export_index < 0 ||
                    !obj->package->read_native_export(obj->export_index, tables[i]))
                    throw std::runtime_error(obj->path() + ": missing switch table");
            }
        }
        const Name key = apt::property(e, "ParameterName").as<Name>(PropKind::Name);
        const int override_value = params::inherited(instances.size(), [&](size_t i) {
            return params::static_value(instances[i], tables[i], e, key, mask, true);
        });
        if (override_value >= 0) return override_value;
        if (!mask) return apt::property(e, "DefaultValue").flag();
        int bits = 0;
        for (auto k : {"DefaultA", "DefaultB", "DefaultG", "DefaultR"})
            bits = bits * 2 + int(apt::property(e, k).flag());
        return bits;
    }

    bool enabled(Object* e) { return setting(e) != 0; }

    static Object* pin(Object* node, const char* port) {
        return apt::property(node, port).field("Expression").object();
    }

    Object* selected(Object* n) {
        for (int d = 0; n && d < 16; ++d) {
            if (apt::is_a(n, "MaterialExpressionStaticSwitchParameter"))
                n = pin(n, enabled(n) ? "A" : "B");
            else if (apt::is_a(n, "MaterialExpressionLinearInterpolate") && pin(n, "A") == pin(n, "B"))
                n = pin(n, "A");
            else return n;
        }
        return nullptr;
    }

    bool color(Object* e, std::array<float, 3>& rgb) const {
        if (apt::is_a(e, "MaterialExpressionConstant3Vector")) {
            int i = 0;
            for (auto* key : {"R", "G", "B"})
                rgb[i++] = apt::property(e, key).as<float>(PropKind::Float);
        } else if (apt::is_a(e, "MaterialExpressionVectorParameter")) {
            rgb = value(e, "VectorParameterValues", "DefaultValue")
                      .as<std::array<float, 3>>(PropKind::Struct, {-1.f,-1.f,-1.f});
        } else if (apt::is_a(e, "MaterialExpressionConstant")) {
            rgb.fill(apt::property(e, "R").as<float>(PropKind::Float));
        } else return false;
        return std::all_of(rgb.begin(), rgb.end(), [](float x) { return x >= 0 && std::isfinite(x); });
    }
};

// The engine's surface replacement can be an import without a Material export. Keep the
// full package identity here so a missing user material still produces a diagnostic.
inline bool remove_surface(const Object* material) {
    return material && !material->cls && material->path() == "EngineMaterials.RemoveSurfaceMaterial";
}

// A material that has a glow and no colour. The PC draws the glow, and light changes nothing.
inline bool only_emits(Object* material) {
    const Inputs in(material);
    if (remove_surface(in.base)) return true;
    return Inputs::pin(in.base, "EmissiveColor") && !Inputs::pin(in.base, "DiffuseColor") &&
           !apt::property(in.base, "DiffuseColor").field("UseConstant").flag();
}

}  // namespace diffuse

// Bake the linear diffuse multiplier into the existing fragment tint.
// The moving cubemap and macro dirt remain separate from this base term.
inline void apply_diffuse_tint(vita::SceneMaterial& m, const MaterialInfo& info) {
    using diffuse::Inputs;
    using apt::is_a;
    if (info.blend != MaterialBlend::Opaque || info.has_loi_strength ||
        (m.flags & vita::kMaterialRunnerVision) || m.diffuse_gain() != 1.f) return;
    Inputs in(info.material);
    if (!in.base || !in.base->package || !in.base->package->summary().is_me()) return;
    auto* n = in.selected(Inputs::pin(in.base, "DiffuseColor"));
    if (!n) return;
    auto* a = Inputs::pin(n, "A");
    auto* b = Inputs::pin(n, "B");
    std::array<float, 3> color{};
    if (m.texture_index < 0) {
        if (info.texture) return;
        // A reflective wall may still have a perfectly defined solid base.
        if (is_a(n, "MaterialExpressionAdd") && is_a(a, "MaterialExpressionMultiply") &&
            is_a(Inputs::pin(a, "A"), "MaterialExpressionTextureSampleParameterCube") &&
            is_a(Inputs::pin(a, "B"), "MaterialExpressionVectorParameter"))
            n = in.selected(b);
        if (!in.color(n, color)) return;
    } else {
        if (!info.texture || !is_a(n, "MaterialExpressionMultiply")) return;
        if (is_a(b, "MaterialExpressionPower") &&
            is_a(Inputs::pin(b, "Base"), "MaterialExpressionStaticComponentMaskParameter")) {
            n = in.selected(a);
            if (!is_a(n, "MaterialExpressionMultiply")) return;
            a = Inputs::pin(n, "A");
            b = Inputs::pin(n, "B");
        }
        a = in.selected(a);
        b = in.selected(b);
        if (is_a(a, "MaterialExpressionTextureSample")) std::swap(a, b);
        if (!is_a(b, "MaterialExpressionTextureSample") ||
            in.value(b, "TextureParameterValues", "Texture").object() != info.texture ||
            !in.color(a, color)) return;
        if (color == std::array<float, 3>{1,1,1}) return;
    }
    m.flags |= vita::SceneMaterial::kBaseTint;
    std::copy(color.begin(), color.end(), m.loi_color);
}

}  // namespace amr::me

// Host-only lowering. Each expression is evaluated once per texel, while
// masks belong to the incoming edge (one sample can feed R, G and RGB).
namespace amr::me::graph {

using Vec = std::array<float, 4>;
using UV = std::array<float, 2>;
using Streams = std::array<UV, 4>;

enum class Op {
    Constant, Coord, Sample, Mask, Append, Add, Subtract, Multiply, Divide, Lerp,
    Invert, Clamp, Power, Dot, Desaturate, Min, Max, Abs, Frac, Ceil, Sine, Fresnel, Cube, Vertex, View, Greater, Equal,
    Reflect, Fade, Pan,  // only in additive materials and particles, see Look
    Scene,               // the light behind, only in particles
    Turn,                // a coordinate that turns with the time, only in particles
    MeanHighlight,       // product for a known view, mean of the product for the baked image
    Page                 // a coordinate in one picture of a flip-book, another as the time goes on, only in particles
};

constexpr unsigned vertex_input = 1u << 4;
constexpr unsigned view_input = 1u << 5;

// What a pixel depends on besides its place on the surface.
struct Look {
    Vec reflection{0,0,1,0};  // of the eye, in the frame of the surface
    float gap = 0;            // depth from the pixel to the surface behind it
    float time = 0;           // seconds
    Vec behind{};             // linear light of the scene at the pixel
};

struct Node {
    Op op;
    int a = 0, b = 0, c = 0;
    Vec value{};
    int width = 1;
    unsigned streams = 0;
    bool clamp_u = false, clamp_v = false;
    bool nearest = false;  // the texture is not filtered: one texel, one tile
    bool operator==(const Node& n) const {
        return op == n.op && a == n.a && b == n.b && c == n.c && value == n.value && width == n.width &&
               streams == n.streams && clamp_u == n.clamp_u && clamp_v == n.clamp_v && nearest == n.nearest;
    }
};

inline Vec scalar(float v) { return {v,v,v,v}; }

// The three directions of a light map, in the frame of the surface (x, y, z of each).
inline constexpr float kLightDirections[3][3] = {{0,.81649658f,.57735027f}, {-.70710678f,-.40824829f,.57735027f},
                                                 {.70710678f,-.40824829f,.57735027f}};

inline float highlight_in_direction(const Vec& r, float power) {
    float sum = 0;
    for (const auto& d : kLightDirections)
        sum += std::pow(std::max(0.f,r[0]*d[0]+r[1]*d[1]+r[2]*d[2]),power+1);
    return sum;
}

// Signed, one-based source channels of a reflection vector. UE3 materials
// can address different faces of the same cube through different pins.
using CubeAxes = std::array<int, 3>;
inline constexpr CubeAxes natural_axes{1, 2, 3};
using CubeRead = std::pair<Object*, CubeAxes>;

inline Vec3 cube_direction(Vec3 v, const CubeAxes& axes) {
    const float a[] = {v.x, v.y, v.z};
    const auto channel = [&](int i) { return i < 0 ? -a[-i-1] : a[i-1]; };
    return {channel(axes[0]), channel(axes[1]), channel(axes[2])};
}

// Recognize only an exact permutation and sign changes. Reject projections,
// offsets and non-unit scales. A zero channel is an unused vector component.
inline CubeAxes reflection_channels(Object* node, unsigned depth = 0) {
    if (!node || depth >= 12) return {};
    const auto type = apt::type_name(node);
    if (type == "MaterialExpressionReflectionVector") return natural_axes;
    const auto input = [&](const char* port) -> Object* {
        const auto edge = apt::property(node,port);
        return edge.field("Mask").as<int>(PropKind::Int) ? nullptr : edge.field("Expression").object();
    };
    if (type == "MaterialExpressionMultiply") {
        auto* sign = input("B");
        auto* vector = input("A");
        if (!sign || !vector) return {};
        if (apt::type_name(sign) != "MaterialExpressionConstant3Vector") std::swap(sign,vector);
        if (apt::type_name(sign) != "MaterialExpressionConstant3Vector") return {};
        auto axes = reflection_channels(vector, depth+1);
        const char* names[] = {"R","G","B"};
        for (size_t i = 0; i < 3; ++i) {
            const float m = apt::property(sign,names[i]).as<float>(PropKind::Float);
            if (std::abs(m) != 1.f || !axes[i]) return {};
            if (m < 0) axes[i] = -axes[i];
        }
        return axes;
    }
    if (type == "MaterialExpressionComponentMask") {
        if (apt::property(node,"A").flag()) return {};
        const auto axes = reflection_channels(input("Input"),depth+1);
        CubeAxes out{};
        size_t used = 0;
        const char* names[] = {"R","G","B"};
        for (size_t i = 0; i < 3; ++i)
            if (apt::property(node,names[i]).flag()) out[used++] = axes[i];
        return out;
    }
    if (type == "MaterialExpressionAppendVector") {
        CubeAxes a = reflection_channels(input("A"),depth+1), b = reflection_channels(input("B"),depth+1);
        if (!a[0] || !b[0]) return {};
        auto at = std::find(a.begin(),a.end(),0);
        for (int v : b) {
            if (!v) break;
            if (at == a.end()) return {};
            *at++ = v;
        }
        return a;
    }
    return {};
}

inline CubeAxes cube_axes(Object* sample) {
    const auto edge = apt::property(sample,"Coordinates");
    if (edge.field("Mask").as<int>(PropKind::Int)) return natural_axes;
    const auto axes = reflection_channels(edge.field("Expression").object());
    unsigned mask = 0;
    for (int v : axes) mask |= 1u << std::abs(v);
    return mask == 14u ? axes : natural_axes;
}

struct Program {
    std::vector<Node> code;
    std::vector<Object*> textures;
    std::vector<CubeRead> cubes;  // what the reflections of the graph read
    int highlight_node = -1;  // the mean multiplier of SpecularColor, replaced only for a known view
    float highlight_power = 15;
    // Channel provenance is transactional with its pin; never treat a texture
    // as control-only if DiffuseColor/EmissiveColor failed and rolled back.
    std::set<Object*> controls, rgb_inputs;
    bool control_only(Object* t) const { return !color_error && controls.count(t) && !rgb_inputs.count(t); }
    int color = -1, alpha = -1, emission = -1;
    int glow = -1;  // EmissiveColor next to a DiffuseColor, when it can be baked
    float depth_fade = 0;  // glow * (1 - saturate(clip.z * depth_fade)), evaluated per fragment
    int coverage = -1;     // Opacity of an additive material; `color` is then emission * coverage
    bool sheen = false;    // an additive material that light also touches, which is not drawn
    bool color_error = false, alpha_error = false;
    bool complete() const { return !color_error && !alpha_error; }
    // True when both give the same image.
    bool same(const Program& p) const {
        return code == p.code && cubes == p.cubes && textures == p.textures && color == p.color && alpha == p.alpha && glow == p.glow &&
               masked == p.masked && clip == p.clip && fades == p.fades;
    }
    bool reflection = false, fresnel = false, masked = false, emitter = false;
    float clip = .5f;
    std::map<std::string,float> scalars;  // authored value of each scalar parameter, lower-case
    std::map<std::string,Vec> colours;    // the same for each vector parameter
    bool runner = false;                  // reads the strength of Runner Vision
    bool fades = false;                   // reads the distance to the eye, taken from the settings
    bool timed = false;                   // reads the time, taken from the settings
    Object* film = nullptr;               // the TextureMovie that it shows
    bool distant = false;                 // a still picture that reads the distance to the eye, Settings::away
    bool rolls = false;                   // a still picture of one that a Panner moves behind a frame that stands
    std::map<int,std::array<float,2>> pans;  // the nodes that a Panner has moved to Settings::clock, and its speed
    Object* mirror = nullptr;             // the picture of a mirror that it shows, see Settings::reflects
    std::set<int> mirror_reads;           // the nodes that read it
    std::vector<Program> moments;         // the same graph at other times, when its coverage is a mean over them
    std::string trace, error;

    int emit(Node n) {
        auto pin = [&](int i) -> const Node& { return code.at(i); };
        switch (n.op) {
        case Op::Vertex: n.width = 4; n.streams = vertex_input; break;
        case Op::View: n.width = 4; n.streams = view_input; break;
        case Op::Reflect: case Op::Scene: n.width = 3; n.streams = view_input; break;
        case Op::Fade: n.width = 1; n.streams = pin(n.a).streams | pin(n.b).streams | view_input; break;
        case Op::Pan: case Op::Turn: case Op::Page: n.width = 2; n.streams = pin(n.a).streams | view_input; break;
        case Op::Fresnel: n.streams = n.b ? view_input : 0; break;
        case Op::Constant: case Op::Cube: break;
        case Op::Coord: n.width = 2; n.streams = 1u << n.a; break;
        case Op::Sample: n.width = 4; n.streams = pin(n.a).streams; break;
        case Op::Mask:
            n.streams = pin(n.a).streams;
            n.width = 0;
            for (int i = 0; i < 4; ++i) n.width += (n.b >> i) & 1;
            if (!n.width) throw std::runtime_error("empty component mask");
            break;
        case Op::Invert: case Op::Abs: case Op::Frac: case Op::Ceil: case Op::Sine:
            n.width = pin(n.a).width; n.streams = pin(n.a).streams;
            break;
        default:
            n.width = std::max(pin(n.a).width, pin(n.b).width);
            n.streams = pin(n.a).streams | pin(n.b).streams;
            if (n.op == Op::Lerp || n.op == Op::Clamp) n.streams |= pin(n.c).streams;
            if (n.op == Op::Dot) n.width = 1;
            if (n.op == Op::Append) n.width = std::min(4, pin(n.a).width + pin(n.b).width);
            break;
        }
        code.push_back(n);
        return int(code.size()) - 1;
    }

    int constant(float x) { return emit({Op::Constant,0,0,0,scalar(x)}); }
    int select(int input, int bits) { return bits ? emit({Op::Mask,input,bits}) : input; }

    // Scratch registers live for the duration of a bake, never on Vita.
    bool evaluate(const Streams& uv, const std::vector<ads::Plane>& images,
                  std::vector<Vec>& reg, float facing = -1.f, Vec vertex = scalar(1),
                  float depth = NAN, const Look* look = nullptr) const {
        bool valid = true;
        reg.resize(code.size());
        for (size_t j = 0; j < code.size(); ++j) {
            const auto& n = code[j];
            auto& out = reg[j];
            if (n.op == Op::View) {
                if (std::isnan(depth)) throw std::logic_error("view-dependent graph evaluated offline");
                // Clip z is w minus the near plane (10 units in this game).
                out = n.b ? Vec{NAN,NAN,depth-10.f,depth} : scalar(NAN);
                continue;
            }
            if (n.op == Op::Vertex) { out = vertex; continue; }
            if (n.op == Op::Constant || n.op == Op::Cube) {
                out = look && int(j) == highlight_node ? scalar(highlight_in_direction(look->reflection, highlight_power)) : n.value;
                continue;
            }
            if (n.op == Op::Fresnel) {
                // Midpoint of the authored facing/grazing range when the
                // camera is unknown. Tests can supply the actual N.V.
                out = scalar(facing < 0 ? .5f : std::pow(1.f-std::clamp(facing,0.f,1.f),n.value[0]));
                continue;
            }
            if (n.op == Op::Coord) {
                out = {uv[n.a][0]*n.value[0]+n.value[2],uv[n.a][1]*n.value[1]+n.value[3],0,0};
                continue;
            }
            const auto& a = reg[n.a];
            if (n.op == Op::Reflect || n.op == Op::Fade || n.op == Op::Pan || n.op == Op::Scene || n.op == Op::Turn ||
                n.op == Op::Page) {
                if (!look) throw std::logic_error("view-dependent graph evaluated offline");
                if (n.op == Op::Reflect) out = look->reflection;
                else if (n.op == Op::Scene) out = look->behind;
                else if (n.op == Op::Fade) out = scalar(a[0]*std::clamp(look->gap/(reg[n.b][0]*n.value[0]),0.f,1.f));
                else if (n.op == Op::Page) {
                    // Columns, rows and the time of one picture: left to right, then the next row.
                    const int columns = int(n.value[0]), rows = int(n.value[1]);
                    const int at = int(std::floor(look->time/n.value[2]+1e-3f))%(columns*rows);
                    out = {(a[0]+at%columns)/columns,(a[1]+at/columns)/rows,0,0};
                }
                else if (n.op == Op::Turn) {
                    const float s = std::sin(n.value[2]*look->time), c = std::cos(n.value[2]*look->time);
                    const float x = a[0]-n.value[0], y = a[1]-n.value[1];
                    out = {x*c-y*s+n.value[0],x*s+y*c+n.value[1],0,0};
                }
                else out = {a[0]+n.value[0]*look->time,a[1]+n.value[1]*look->time,0,0};
                continue;
            }
            if (n.op == Op::Sample) {
                if (!std::isfinite(a[0]) || !std::isfinite(a[1])) {
                    valid = false;
                    out = scalar(NAN);
                    continue;
                }
                const auto& p = images.at(n.b);
                float u = n.clamp_u ? a[0] : a[0]-std::floor(a[0]);
                float v = n.clamp_v ? a[1] : a[1]-std::floor(a[1]);
                if (n.nearest) {
                    const int x = std::clamp(int(std::floor(u*p.w)),0,p.w-1), y = std::clamp(int(std::floor(v*p.h)),0,p.h-1);
                    for (int k = 0; k < 4; ++k) out[k] = p.at(x,y,k);
                    continue;
                }
                for (int k = 0; k < 4; ++k)
                    out[k] = p.sample(u,v,k,n.clamp_u,n.clamp_v);
                continue;
            }
            if (n.op == Op::Mask) {
                out = {};
                int i = 0;
                for (int k = 0; k < 4; ++k) if (n.b & (1<<k)) out[i++] = a[k];
                if (i == 1) out = scalar(out[0]);
                continue;
            }
            const auto& b = reg[n.b];
            const auto& c = reg[n.c];
            if (n.op == Op::Dot) {
                float sum = 0;
                for (int k = 0; k < std::max(code[n.a].width,code[n.b].width); ++k) sum += a[k]*b[k];
                out = scalar(sum);
                continue;
            }
            for (int k = 0; k < 4; ++k) {
                switch (n.op) {
                case Op::Append:
                    out[k] = k < code[n.a].width ? a[k] : k < n.width ? b[k-code[n.a].width] : 0.f;
                    break;
                case Op::Greater: out[k] = a[0]>=b[0]; break;
                case Op::Equal: out[k] = std::abs(a[0]-b[0])<=n.value[0]; break;
                case Op::Add: out[k] = a[k]+b[k]; break;
                case Op::Subtract: out[k] = a[k]-b[k]; break;
                case Op::MeanHighlight: out[k] = facing < 0 && !look ? n.value[k] : a[k]*b[k]; break;
                case Op::Multiply: out[k] = a[k]*b[k]; break;
                case Op::Divide: out[k] = b[k] ? a[k]/b[k] : 0; break;
                case Op::Lerp: out[k] = a[k]+(b[k]-a[k])*c[k]; break;
                case Op::Invert: out[k] = 1-a[k]; break;
                case Op::Clamp: out[k] = std::min(std::max(a[k],b[k]),c[k]); break;
                case Op::Power: out[k] = std::pow(std::max(0.f,a[k]),b[k]); break;
                case Op::Min: out[k] = std::min(a[k],b[k]); break;
                case Op::Max: out[k] = std::max(a[k],b[k]); break;
                case Op::Abs: out[k] = std::abs(a[k]); break;
                case Op::Ceil: out[k] = std::ceil(a[k]); break;
                case Op::Sine: out[k] = std::sin(a[k]*n.value[0]); break;
                case Op::Frac: out[k] = a[k]-std::floor(a[k]); break;
                case Op::Desaturate: {
                    float l = a[0]*n.value[0]+a[1]*n.value[1]+a[2]*n.value[2];
                    out[k] = a[k]+(l-a[k])*b[0];
                    break;
                }
                default: throw std::logic_error("unhandled material operation");
                }
            }
        }
        return valid;
    }
};

// GOG FLocalVertexFactory::InitRHI, 0xf802a4 .. 0xf80389. Components
// start at +0x1f4, stride 12. Fill slots through TEXCOORD3 with the
// descriptor at +0x1e8 + 12*NumTexCoords, i.e. the last real stream.
inline int stream(int requested, int count) {
    return std::min(requested, std::max(0,count-1));
}

// A BSP vertex has one coordinate, the world projection (count 1 at 0x00be1dfe). Its light map pair goes to the light alone
// (0x00be1e02). A material that asks for UV1, UV2 or UV3 gets UV0 there, at its own rate.
inline int coordinate_count(const RenderMesh* mesh) { return mesh ? int(mesh->num_tex_coords) : 1; }
inline MaterialCoordinates coordinates(const MaterialInfo& info, const RenderMesh* mesh) {
    if (mesh) return info.coordinates_for_mesh(mesh->num_tex_coords);
    auto out = info.coordinates_for_mesh(4);
    out.channel = 0;
    return out;
}

// A screen that rolls a picture behind its frame, as the news in the lifts does: it is there to be read from near.
inline bool rolling_text(Object* material, MaterialBlend blend, const Program& p) {
    return p.rolls && blend == MaterialBlend::Opaque && material && diffuse::only_emits(material);
}

// A timed, opaque display blends pictures under a Fresnel screen layer.
// Keep the frame and the entire cycle at the same resolution. One extra
// mip at the 128 preset reaches the native 128 x 256 screen overlay.
inline int display_limit(Object* material, MaterialBlend blend, const Program& p, int usual) {
    if (rolling_text(material,blend,p)) return 4 * usual;
    if (usual == 128 && p.timed && p.fresnel && !p.film && p.alpha < 0 &&
        blend == MaterialBlend::Opaque && material && diffuse::only_emits(material))
        return 2 * usual;
    return usual;
}

// What a graph is compiled for. The default is the authored look.
struct Settings {
    std::map<std::string,float> scalars;  // instead of the authored values, lower-case
    std::map<std::string,Vec> colours;    // the same for the vector parameters
    float runner = 0;                     // strength of Runner Vision
    bool still = false;                   // a picture that slides over its mesh stands where it is at time 0
    float clock = 0;                      // or at this time, in seconds
    float away = 1000;                    // and from this distance, see fullest()
    bool keep_dark = false;               // keep a glow that is black in this look
    bool distortion_field = false;         // Bake the displacement where the opaque depth is behind the sheet
    bool scene = false;                   // SceneTexture is the light behind the pixel, see Look
    std::optional<float> depth;           // the distance to the eye, for a graph that reads it
    std::optional<Vec> mirror;            // the light that stands for a picture drawn while the game runs (a mirror)
    std::function<TextureData(Object*)> load;  // with it, reflections and highlights take the values of their pictures
    Object* sky = nullptr;                     // CubeMapOverride of the map that is cooked
    std::function<bool(Object*)> film;  // true for a TextureMovie whose pictures the cook has
    std::function<bool(Object*)> reflects;  // true for a picture that a mirror of the map draws; it is black here
    bool moving_emission = false;
    bool unlit_opacity = false;         // an empty unlit colour pin contributes black
    bool highlight = true;              // the mean of SpecularColor over all views stands on the surface
    float time = 0;                     // of a screen that changes its picture with the time
};

// The cube that a material shows. The PC marks a cube with "CM_GenericOutdoor" in its name (0x00e9fd24) and reads the
// CubeMapOverride of the main map in its place (0x00ecd751, 0x00f7ba29). The marked picture is only a stand-in.
inline Object* shown_cube(Object* cube, Object* sky) {
    return sky && NameTable::lower(names().str(cube->name)).find("cm_genericoutdoor") != std::string::npos ? sky : cube;
}

// What stands for a reflection, which has no direction in a baked image. The sky and the city are the mean of that cube
// picture over the half in front of the surface: they are blue and lighter than the neutral grey of all others.
inline Vec reflected_light(const std::string& cube) {
    if (cube == "M_GenericCubemaps.Outdoors.CM_GenericOutdoors") return {.293f,.357f,.583f,1};
    return {.18f,.18f,.18f,1};
}

// Calls `use` with directions that reflect the view, as often as the pixels of a flat surface show them from anywhere.
template<class Use>
void seen_reflections(Use use, int count = 4096) {
    for (int i = 0; i < count; ++i) {
        const float z = std::sqrt(1-(i+.5f)/count), flat = std::sqrt(1-z*z), turn = i*2.39996323f;
        use(Vec3{flat*std::cos(turn),flat*std::sin(turn),z},1.f/count);
    }
}

// How much of its SpecularColor a surface shows under a light of one, over all views. The PC adds, for each direction of
// the light map, light x max(0, reflection . direction) ^ (SpecularPower + 1).
inline float highlight(float power) {
    float sum = 0;
    seen_reflections([&](Vec3 r, float share) {
        for (const auto& d : kLightDirections)
            sum += share*std::pow(std::max(0.f,r.x*d[0]+r.y*d[1]+r.z*d[2]),power+1);
    });
    return sum;
}

// The mean colour that a cube picture shows, over the same views.
template<class Load>
Vec mean_reflection(Object* cube, Load load, const CubeAxes& axes = natural_axes) {
    MeCubeImage image;
    const char* sides[] = {"FacePosX","FaceNegX","FacePosY","FaceNegY","FacePosZ","FaceNegZ"};
    for (int i = 0; i < 6; ++i) {
        auto* face = apt::property(cube,sides[i]).object();
        if (!face) throw std::runtime_error("cube without a face");
        const ads::Plane plane(load(face));
        image.faces[i].side = plane.w;
        for (int y = 0; y < plane.h; ++y) for (int x = 0; x < plane.w; ++x)
            image.faces[i].pixels.push_back({plane.at(x,y,0),plane.at(x,y,1),plane.at(x,y,2)});
    }
    Vec out{0,0,0,1};
    seen_reflections([&](Vec3 r, float share) {
        const auto c = image.sample(cube_direction(r,axes));
        for (int k = 0; k < 3; ++k) out[k] += share*c[k];
    });
    return out;
}

struct Compiler {
    // Runner Vision adds its colour at run time, so its strength is zero in the
    // cooked base. The player's controller raises it on the actors it lights.
    static bool runner_strength(Object* e) {
        if (!apt::is_a(e,"MaterialExpressionScalarParameter")) return false;
        const auto key = apt::property(e,"ParameterName").as<Name>(PropKind::Name);
        return key != Name{} && NameTable::lower(names().str(key)) == "loi_strength";
    }
    diffuse::Inputs inputs;
    Program p;
    std::map<Object*, int> registers;
    std::map<Object*, Vec> means;
    std::ostringstream trace;
    bool control_root = false;
    bool live = false;  // keep what the eye and the time change
    Settings settings;
    explicit Compiler(Object* obj, Settings look = {}) : inputs(obj), settings(std::move(look)) {}

    // True when this pin is the strength and the strength is zero.
    bool unlit(Object* e) {
        if (!runner_strength(e)) return false;
        p.runner = true;
        return settings.runner == 0;
    }

    // The screens on the walls change their picture with the time, through a Cosine. Those materials, and no other,
    // are baked as they are at the time 0: one of their pictures, not a mix.
    std::optional<bool> screen;
    bool is_screen() {
        if (!screen) {
            screen = false;
            const auto list = apt::property(inputs.base,"Expressions");
            for (int i = 0; i < list.array().num; ++i)
                if (auto* e = list.element(i).object(); e && apt::type_name(e) == "MaterialExpressionCosine") screen = true;
        }
        return *screen;
    }
    // True when the texture is read at the place that the pixel has on the screen.
    static bool at_its_pixel(Object* sample) {
        auto edge = apt::property(sample,"Coordinates");
        for (int i = 0; i < 4; ++i) {
            auto* e = edge.field("Expression").object();
            if (!e) return false;
            if (edge.field("Mask").as<int>(PropKind::Int) &&
                !(edge.field("MaskR").as<int>(PropKind::Int) && edge.field("MaskG").as<int>(PropKind::Int))) return false;
            const auto type = apt::type_name(e);
            if (type == "MaterialExpressionScreenPosition") return apt::property(e,"ScreenAlign").flag();
            if (type != "MaterialExpressionComponentMask" || !apt::property(e,"R").flag() || !apt::property(e,"G").flag()) return false;
            edge = apt::property(e,"Input");
        }
        return false;
    }
    static std::vector<int> inputs_of(const Node& n) {
        switch (n.op) {
        case Op::Constant: case Op::Coord: case Op::Cube: case Op::Fresnel: case Op::Vertex: case Op::View: case Op::Reflect: case Op::Scene: return {};
        case Op::Sample: case Op::Mask: case Op::Invert: case Op::Abs: case Op::Frac: case Op::Ceil: case Op::Sine: case Op::Pan: case Op::Turn: case Op::Page: return {n.a};
        case Op::Lerp: case Op::Clamp: return {n.a,n.b,n.c};
        default: return {n.a,n.b};
        }
    }
    // The value of a register that holds one number everywhere.
    std::optional<float> number_of(int id) const {
        const auto& n = p.code[id];
        if (n.op == Op::Constant) return n.value[0];
        if (n.op != Op::Multiply && n.op != Op::Add) return {};
        const auto a = number_of(n.a), b = number_of(n.b);
        if (!a || !b) return {};
        return n.op == Op::Add ? *a + *b : *a * *b;
    }

    static float number(Object* o, const char* key, float fallback = 0) {
        return apt::property(o,key).as<float>(PropKind::Float,fallback);
    }

    int pin(Object* obj, const char* name, float fallback = 0, bool control = false) {
        const auto edge = apt::property(obj,name);
        auto* e = edge.field("Expression").object();
        if (!e) return p.constant(fallback);
        int bits = 0;
        if (edge.field("Mask").as<int>(PropKind::Int)) {
            for (auto k : {"MaskA","MaskB","MaskG","MaskR"})
                bits = bits*2 + (edge.field(k).as<int>(PropKind::Int) != 0);
        }
        auto [it, fresh] = registers.emplace(e,-1);
        if (fresh) {
            if (registers.size() > 512) throw std::runtime_error("graph limit");
            it->second = expression(e);
        }
        if (it->second < 0) throw std::runtime_error("cyclic graph");
        const auto& node = p.code[it->second];
        if (node.op == Op::Sample) {
            auto* texture = p.textures[node.b];
            if (control_root || control || (bits && (bits & 7) != 7)) p.controls.insert(texture);
            else p.rgb_inputs.insert(texture);
        }
        if (bits) {
            trace << " #" << e->export_index+1 << '.';
            for (int k=0;k<4;++k) if (bits & (1<<k)) trace << "RGBA"[k];
        }
        return p.select(it->second,bits);
    }

    // Two pictures, of which a Panner moves one, and a third that says where each is seen.
    bool rolls_behind_a_frame(Object* lerp) const {
        const auto moved = [&](const char* side) {
            auto* picture = inputs.pin(lerp,side);
            if (!picture || !apt::is_a(picture,"MaterialExpressionTextureSample")) return -1;
            auto* at = inputs.pin(picture,"Coordinates");
            return int(at && apt::is_a(at,"MaterialExpressionPanner") && (number(at,"SpeedX") || number(at,"SpeedY")));
        };
        const int a = moved("A"), b = moved("B");
        return a >= 0 && b >= 0 && a != b && moved("Alpha") == 0;
    }

    int expression(Object* e) {
        using apt::property;
        const auto cls = apt::type_name(e);
        const auto type = cls.substr(std::min(cls.size(),sizeof("MaterialExpression")-1));
        trace << ' ' << type << '#' << e->export_index+1;
        if (type == "StaticSwitchParameter") {
            bool yes = inputs.enabled(e);
            trace << '=' << yes;
            return pin(e,yes ? "A" : "B");
        }
        if (type == "StaticComponentMaskParameter" || type == "ComponentMask") {
            int bits = 0;
            if (type == "StaticComponentMaskParameter") bits = inputs.setting(e,true);
            else for (auto k : {"A","B","G","R"}) bits = bits*2 + property(e,k).flag();
            int input = pin(e,"Input",0,(bits & 7)!=7);
            return p.emit({Op::Mask,input,bits});
        }
        if (type == "TextureCoordinate") {
            int ch = property(e,"CoordinateIndex").as<int>(PropKind::Int);
            if (ch < 0 || ch > 3) throw std::runtime_error("invalid UV");
            Vec scale{number(e,"UTiling",1),number(e,"VTiling",1)};
            if (!std::isfinite(scale[0]) || !std::isfinite(scale[1]))
                throw std::runtime_error("non-finite UV tiling");
            trace << "=UV" << ch << '*' << scale[0] << ',' << scale[1];
            return p.emit({Op::Coord,ch,0,0,scale});
        }
        // Camera-facing tangent-space view has xy=0, hence no parallax
        // offset at this representative angle. Keep the authored UV input.
        if (type == "BumpOffset") {
            trace << "=facing";
            return inputs.pin(e,"Coordinate") ? pin(e,"Coordinate") : p.emit({Op::Coord,0,0,0,{1,1}});
        }
        // Screen reads are runtime dependencies, not texture assets or a
        // constant alpha. They must never be reduced to white by a baker.
        if (live && type == "DepthBiasedAlpha")
            return p.emit({Op::Fade,pin(e,"Alpha",1),pin(e,"Bias",number(e,"Bias")),0,{number(e,"BiasScale",1)}});
        // Close before a surface it goes over into the light behind. A particle in the open has the colour alone, see Look::soft.
        if (settings.scene && type == "DepthBiasedBlend") return pin(e,"RGB",0);
        // A soft edge where the surface meets another one. Away from there it has its own opacity.
        if (settings.still && type == "DepthBiasedAlpha") return pin(e,"Alpha",1);
        if (settings.still && type == "ScreenPosition" && !property(e,"ScreenAlign").flag()) {
            p.distant = true;
            return p.emit({Op::Constant,0,0,0,{0,0,settings.away-10,settings.away},4});
        }
        if (settings.still && type == "Panner") {
            const int at = inputs.pin(e,"Coordinate") ? pin(e,"Coordinate") : p.emit({Op::Coord,0,0,0,{1,1}});
            const float x = number(e,"SpeedX"), y = number(e,"SpeedY");
            if (!settings.clock || (!x && !y)) return at;
            const int moved = p.emit({Op::Add,at,p.emit({Op::Constant,0,0,0,{x*settings.clock,y*settings.clock,0,0},2})});
            p.pans[moved] = {x,y};
            return moved;
        }
        if (settings.still && type == "Rotator") {
            // It stands at the angle of time 0, or of its own clock when that is a number (the shadow of the fan in the subway).
            const int at = inputs.pin(e,"Coordinate") ? pin(e,"Coordinate") : p.emit({Op::Coord,0,0,0,{1,1}});
            const auto clock = inputs.pin(e,"Time") ? number_of(pin(e,"Time")) : std::optional<float>(0);
            if (clock) {
                const float angle = *clock * number(e,"Speed",.25f);
                if (angle == 0) return at;
                const auto pair = [&](float x, float y) { return p.emit({Op::Constant,0,0,0,{x,y,0,0},2}); };
                const int centre = pair(number(e,"CenterX",.5f),number(e,"CenterY",.5f));
                const int from = p.emit({Op::Subtract,at,centre});
                const int x = p.emit({Op::Dot,from,pair(std::cos(angle),-std::sin(angle))});
                const int y = p.emit({Op::Dot,from,pair(std::sin(angle),std::cos(angle))});
                return p.emit({Op::Add,p.emit({Op::Append,x,y}),centre});
            }
        }
        if (live && type == "Panner")
            return p.emit({Op::Pan,inputs.pin(e,"Coordinate") ? pin(e,"Coordinate") : p.emit({Op::Coord,0,0,0,{1,1}}),
                           0,0,{number(e,"SpeedX"),number(e,"SpeedY")}});
        if (settings.distortion_field) {
            if (type == "SceneDepth") return p.constant(100000.f);
            if (type == "PixelDepth") return p.constant(1000.f);
            if (type == "CameraVector") return p.emit({Op::Constant,0,0,0,{0,0,1,0},3});
        }
        if (settings.scene && type == "SceneTexture") return p.emit({Op::Scene});
        if (settings.scene && type == "Rotator")
            return p.emit({Op::Turn,inputs.pin(e,"Coordinate") ? pin(e,"Coordinate") : p.emit({Op::Coord,0,0,0,{1,1}}),
                           0,0,{number(e,"CenterX",.5f),number(e,"CenterY",.5f),number(e,"Speed",.25f)}});
        if (type == "SceneTexture" || type == "DepthBiasedAlpha" ||
            type == "ScreenPosition" || type == "SceneDepth")
            return p.emit({Op::View,0,type == "ScreenPosition" && !property(e,"ScreenAlign").flag()});
        if (type == "If") {
            int a=pin(e,"A"), b=pin(e,"B");
            int greater=p.emit({Op::Greater,a,b});
            int choice=p.emit({Op::Lerp,pin(e,"ALessThanB"),pin(e,"AGreaterThanB"),greater});
            if (!inputs.pin(e,"AEqualsB")) return choice;
            int equal=p.emit({Op::Equal,a,b,0,{number(e,"EqualsThreshold",.00001f)}});
            return p.emit({Op::Lerp,choice,pin(e,"AEqualsB"),equal});
        }
        if (type == "VertexColor" || type == "MeshEmitterVertexColor") {
            if (type == "MeshEmitterVertexColor") p.emitter = true;
            return p.emit({Op::Vertex});
        }
        if (type == "ReflectionVector") {
            p.reflection = true;
            if (live) return p.emit({Op::Reflect});
            return p.emit({Op::Constant,0,0,0,{0,0,1,0},3});
        }
        if (type == "Fresnel") {
            const float exponent = number(e,"Exponent",3);
            if (exponent == 0) return p.emit({Op::Constant,0,0,0,scalar(1)});  // the same from everywhere
            p.fresnel = true;
            return p.emit({Op::Fresnel,0,live,0,{exponent}});
        }
        if (apt::is_a(e,"MaterialExpressionTextureSample")) {
            auto* t = inputs.value(e,"TextureParameterValues","Texture").object();
            if (!t) throw std::runtime_error("missing texture");
            trace << '=' << names().str(t->name);
            if (apt::is_a(t,"TextureCube") || type == "TextureSampleParameterCube") {
                // Neutral incident radiance proxy. Keep the actual graph's
                // reflection weights, tint, exponent and desaturation.
                p.reflection = true;
                auto* cube = shown_cube(t,settings.sky);
                const CubeRead read{cube,cube_axes(e)};
                const int face = int(std::find(p.cubes.begin(),p.cubes.end(),read)-p.cubes.begin());
                if (size_t(face) == p.cubes.size()) p.cubes.push_back(read);
                const auto& axes = read.second;
                if (axes != natural_axes) trace << " axes=" << axes[0] << ',' << axes[1] << ',' << axes[2];
                return p.emit({Op::Cube,face,0,0,settings.load ? mean_reflection(cube,settings.load,axes) : reflected_light(t->path()),4});
            }
            if (settings.mirror && apt::is_a(t,"TextureRenderTarget2D")) {
                p.reflection = true;
                return p.emit({Op::Cube,0,0,0,*settings.mirror,4});
            }
            if (settings.reflects && settings.reflects(t)) {
                if (!at_its_pixel(e)) throw std::runtime_error("mirror read at another place");
                if (p.mirror && p.mirror != t) throw std::runtime_error("two mirrors");
                p.mirror = t;
                const int id = p.emit({Op::Cube,0,0,0,{0,0,0,1},4});
                p.mirror_reads.insert(id);
                return id;
            }
            const bool film = settings.film && settings.film(t);
            if (film) {
                if (p.film && p.film != t) throw std::runtime_error("two films");
                p.film = t;
            } else if (!is_level_texture(t)) throw std::runtime_error("non-2D texture"+(settings.scene ? " "+t->path() : std::string()));
            int uv = inputs.pin(e,"Coordinates") ? pin(e,"Coordinates") :
                p.emit({Op::Coord,0,0,0,{1,1}});
            if (settings.scene && type == "FlipBookSample") {
                const Vec book{float(property(t,"HorizontalImages").as<int>(PropKind::Int,1)),
                               float(property(t,"VerticalImages").as<int>(PropKind::Int,1)),number(t,"FrameTime",.25f)};
                if (!(book[0] >= 1) || !(book[1] >= 1) || !(book[2] > 0) ||
                    property(t,"FBMovementMethod").as<uint8_t>(PropKind::Byte)) throw std::runtime_error("another order of the pictures");
                uv = p.emit({Op::Page,uv,0,0,book});
            }
            auto it = std::find(p.textures.begin(),p.textures.end(),t);
            int i = int(it-p.textures.begin());
            if (it == p.textures.end()) p.textures.push_back(t);
            auto is = [&](const char* axis, const char* mode) {
                auto* prop = t->cls->find_prop(names().make(axis));
                if (!prop || prop->pk != PropKind::Byte || !prop->ref ||
                    prop->ref->kind != ObjKind::Enum || !t->props) return false;
                const auto& modes = static_cast<const Enum*>(prop->ref)->values;
                const auto index = t->props[prop->offset];
                return index < modes.size() && modes[index] == names().make(mode);
            };
            Node sample{Op::Sample,uv,i};
            sample.clamp_u = is("AddressX","TA_Clamp");
            sample.clamp_v = is("AddressY","TA_Clamp");
            sample.nearest = is("Filter","TF_Nearest");
            return p.emit(sample);
        }
        if (runner_strength(e)) {
            p.runner = true;
            return p.constant(settings.runner);
        }
        if (type == "ScalarParameter") {
            float value = inputs.value(e,"ScalarParameterValues","DefaultValue").as<float>(PropKind::Float);
            const auto key = NameTable::lower(names().str(property(e,"ParameterName").as<Name>(PropKind::Name)));
            p.scalars.emplace(key,value);
            if (auto it = settings.scalars.find(key); it != settings.scalars.end()) value = it->second;
            return p.constant(value);
        }
        if (type == "VectorParameter") {
            auto value = inputs.value(e,"VectorParameterValues","DefaultValue").as<Vec>(PropKind::Struct);
            const auto key = NameTable::lower(names().str(property(e,"ParameterName").as<Name>(PropKind::Name)));
            p.colours.emplace(key,value);
            if (auto it = settings.colours.find(key); it != settings.colours.end()) value = it->second;
            return p.emit({Op::Constant,0,0,0,value,4});
        }
        if (type == "Constant") return p.constant(number(e,"R"));
        // The distance to the eye, the same number as the third part of ScreenPosition.
        if (settings.scene && type == "PixelDepth") return p.emit({Op::Mask,p.emit({Op::View,0,1}),4});
        if (settings.depth && type == "PixelDepth") {
            p.fades = true;
            return p.constant(*settings.depth);
        }
        if (type == "Constant2Vector" || type == "Constant3Vector" || type == "Constant4Vector")
            return p.emit({Op::Constant,0,0,0,
                {number(e,"R"),number(e,"G"),number(e,"B"),number(e,"A")},type[8]-'0'});
        if (type == "LinearInterpolate") {
            if (unlit(inputs.pin(e,"Alpha"))) return pin(e,"A");
            int a=pin(e,"A"), b=pin(e,"B",1);
            // Equal expressions with different pin masks are not identical.
            if (a == b) return a;
            p.rolls |= settings.still && rolls_behind_a_frame(e);
            return p.emit({Op::Lerp,a,b,pin(e,"Alpha",.5f)});
        }
        // In a particle a number that only the time changes, the pulse of a lamp, stands still.
        if (type == "Time" && (settings.scene || (!live && is_screen()))) {
            trace << '=' << settings.time;
            p.timed = true;
            return p.constant(settings.time);
        }
        if ((type == "Sine" || type == "Cosine") && (settings.scene || (!live && is_screen()))) {
            // Nothing else than the time may move it: a wave over the surface is not one picture.
            if (const auto x = number_of(pin(e,"Input"))) {
                const float period = number(e,"Period",1), angle = period > 0 ? *x * 6.28318531f / period : *x;
                return p.constant(type == "Sine" ? std::sin(angle) : std::cos(angle));
            }
        }
        if (type == "Ceil") return p.emit({Op::Ceil,pin(e,"Input")});
        if (type == "Sine") {
            const float period = number(e,"Period",1);
            const float rate = period > 0 ? 6.28318531f / period : 1;
            // A flare scales its own UVs with the screen position of the light. Bake its
            // on-axis size. Depth, coverage and unaligned clip coordinates still need the eye.
            auto* mask = inputs.pin(e,"Input");
            if (live && !control_root && !settings.scene && mask && apt::is_a(mask,"MaterialExpressionComponentMask") &&
                property(mask,"R").flag() != property(mask,"G").flag() && !property(mask,"B").flag() && !property(mask,"A").flag()) {
                auto* screen = inputs.pin(mask,"Input");
                if (screen && apt::is_a(screen,"MaterialExpressionScreenPosition") && property(screen,"ScreenAlign").flag()) {
                    trace << "=screen-centre";
                    return p.constant(std::sin(.5f*rate));
                }
            }
            return p.emit({Op::Sine,pin(e,"Input"),0,0,{rate}});
        }
        if (type == "SquareRoot")
            return p.emit({Op::Power,pin(e,"Input"),p.constant(.5f)});
        if (type == "Power")
            return p.emit({Op::Power,pin(e,"Base"),pin(e,"Exponent",number(e,"ConstExponent",2))});
        if (type == "Desaturation")
            return p.emit({Op::Desaturate,pin(e,"Input"),pin(e,"Percent",1),0,
                property(e,"LuminanceFactors").as<Vec>(PropKind::Struct,{.3f,.59f,.11f,0})});
        if (type == "Clamp") {
            // An unconnected bound is no bound at all.
            int x=pin(e,"Input");
            if (inputs.pin(e,"Min")) x=p.emit({Op::Max,x,pin(e,"Min")});
            if (inputs.pin(e,"Max")) x=p.emit({Op::Min,x,pin(e,"Max")});
            return x;
        }
        if (type == "ConstantClamp")
            return p.emit({Op::Clamp,pin(e,"Input"),pin(e,"Min",number(e,"Min")),
                           pin(e,"Max",number(e,"Max",1))});
        if (type == "OneMinus" || type == "Abs" || type == "Frac")
            return p.emit({type=="OneMinus" ? Op::Invert : type=="Abs" ? Op::Abs : Op::Frac,pin(e,"Input")});
        static const std::map<std::string,Op> binary{
            {"Add",Op::Add},{"Multiply",Op::Multiply},{"Subtract",Op::Subtract},{"Divide",Op::Divide},
            {"AppendVector",Op::Append},{"DotProduct",Op::Dot},{"Min",Op::Min},{"Max",Op::Max}};
        if (auto it = binary.find(type); it != binary.end()) {
            if (it->second == Op::Multiply &&
                (unlit(inputs.pin(e,"A")) || unlit(inputs.pin(e,"B")))) return p.constant(0);
            // A lamp with zero pulse amplitude is steady. Read the parameter through
            // pin so a different material look still sees its own amplitude.
            if (it->second == Op::Multiply) {
                auto* amplitude = inputs.pin(e,"A");
                auto* wave = inputs.pin(e,"B");
                if (amplitude && wave && apt::is_a(amplitude,"MaterialExpressionScalarParameter") &&
                    apt::is_a(wave,"MaterialExpressionSine") && apt::is_a(inputs.pin(wave,"Input"),"MaterialExpressionTime")) {
                    const int value = pin(e,"A");
                    if (number_of(value) == 0.f) return value;
                }
            }
            return p.emit({it->second,pin(e,"A"),pin(e,"B")});
        }
        throw std::runtime_error("unsupported "+cls);
    }

    // The highlight term of a Runner Vision material is black until it is lit.
    bool black(int id) const {
        const auto& n = p.code[id];
        if (n.op == Op::Multiply) return black(n.a) || black(n.b);
        return n.op == Op::Constant && n.value[0] == 0 && n.value[1] == 0 && n.value[2] == 0;
    }

    Vec mean_of(Object* texture) {
        auto [it, fresh] = means.emplace(texture,Vec{});
        if (!fresh) return it->second;
        const ads::Plane plane(settings.load(texture));
        std::array<double,4> sum{};
        for (int y = 0; y < plane.h; ++y) for (int x = 0; x < plane.w; ++x)
            for (int k = 0; k < 4; ++k) sum[k] += plane.at(x,y,k);
        for (int k = 0; k < 4; ++k) it->second[k] = float(sum[k]/plane.w/plane.h);
        return it->second;
    }

    // One number for a register that may follow a picture.
    float typical(int id) {
        Program q;
        std::map<int,int> at;
        const std::function<int(int)> copy = [&](int from) {
            if (auto it = at.find(from); it != at.end()) return it->second;
            Node n = p.code[from];
            if (n.op == Op::Sample) return at[from] = q.emit({Op::Constant,0,0,0,mean_of(p.textures[n.b]),4});
            if (n.streams & (vertex_input | view_input)) throw std::runtime_error("view");
            const auto parts = inputs_of(n);
            if (parts.size() > 0) n.a = copy(parts[0]);
            if (parts.size() > 1) n.b = copy(parts[1]);
            if (parts.size() > 2) n.c = copy(parts[2]);
            return at[from] = q.emit(n);
        };
        const int out = copy(id);
        std::vector<Vec> reg;
        if (!q.evaluate({},{},reg) || !(reg[out][0] >= 0)) throw std::runtime_error("power");
        return reg[out][0];
    }

    // A nonlinear SpecularColor must see the same direction as the light-map
    // lobe. The specular branch may share nodes with a textured diffuse input.
    // Isolate its registers so no unrelated texture or view input is sampled.
    std::optional<Vec> facing_highlight(const std::map<int,int>& copies, int pattern, float power) const {
        if (p.code[pattern].streams) return {};
        bool fresnel = false;
        for (const auto& entry : copies) {
            const auto op = p.code[entry.second].op;
            if (op == Op::Cube || op == Op::Sample) return {};
            fresnel |= op == Op::Fresnel;
        }
        if (!fresnel) return {};
        Program spec;
        spec.code.resize(pattern + 1, Node{Op::Constant});
        for (const auto& entry : copies) spec.code.at(entry.second) = p.code[entry.second];

        // Same projected area measure as seen_reflections, 2z dz dphi/(2pi).
        // Reflection preserves z = N.V. Integrate in z with Simpson's rule
        // to resolve narrow grazing highlights even near the horizon.
        constexpr int intervals = 512, angles = 64;
        std::array<double,4> mean{};
        std::vector<Vec> reg;
        for (int i = 1; i <= intervals; ++i) {
            const float z = float(i)/intervals, radius = std::sqrt(1-z*z);
            if (!spec.evaluate({}, {}, reg, z)) throw std::runtime_error("specular colour");
            double light = 0;
            for (int j = 0; j < angles; ++j) {
                const float phi = 6.28318530718f*j/angles;
                light += highlight_in_direction({radius*std::cos(phi),radius*std::sin(phi),z,0},power);
            }
            const int weight = i == intervals ? 1 : i%2 ? 4 : 2;
            for (int k = 0; k < 4; ++k) mean[k] += weight*2*z*light*reg[pattern][k];
        }
        Vec result{};
        for (int k = 0; k < 4; ++k) result[k] = float(mean[k]/(3*intervals*angles));
        return result;
    }

    // The highlight of the light map: SpecularColor under the light of the surface, for no view in particular. The image
    // has room for the pattern of the colour, so a highlight with other coordinates gives its mean.
    void shine() {
        auto* base = inputs.base;
        const auto lighting = apt::property(base,"LightingModel");
        if (!inputs.pin(base,"SpecularColor") || (lighting.data && lighting.as<uint8_t>(PropKind::Byte) != 0)) return;
        const auto saved = p;
        const auto saved_registers = registers;
        const auto give_up = [&](const std::string& why) {
            p = saved;
            registers = saved_registers;
            trace << " highlight-dropped=" << why;
        };
        try {
            const int diffuse = p.color;
            trace << " SpecularColor:";
            const int colour = pin(base,"SpecularColor");
            const float power = inputs.pin(base,"SpecularPower") ? typical(pin(base,"SpecularPower")) : 15.f;
            std::vector<bool> read(p.code.size());
            const std::function<void(int)> walk = [&](int id) {
                if (read[id]) return;
                read[id] = true;
                const auto& n = p.code[id];
                for (int next : inputs_of(n)) walk(next);
            };
            walk(diffuse);
            std::vector<int> patterns;
            for (size_t i = 0; i < read.size(); ++i) if (read[i] && p.code[i].op == Op::Sample) patterns.push_back(p.code[i].a);
            std::map<int,int> copies;
            const std::function<int(int)> copy = [&](int id) {
                if (auto it = copies.find(id); it != copies.end()) return it->second;
                Node n = p.code[id];
                if (n.op == Op::Vertex || n.op == Op::View || n.op == Op::Reflect || n.op == Op::Fade || n.op == Op::Pan)
                    throw std::runtime_error("view");
                if (n.op == Op::Sample && std::none_of(patterns.begin(),patterns.end(),[&](int other) { return p.code[other] == p.code[n.a]; })) {
                    return copies[id] = p.emit({Op::Constant,0,0,0,mean_of(p.textures[n.b]),4});
                }
                const auto from = inputs_of(n);
                if (n.op != Op::Sample) {
                    if (from.size() > 0) n.a = copy(from[0]);
                    if (from.size() > 1) n.b = copy(from[1]);
                    if (from.size() > 2) n.c = copy(from[2]);
                }
                return copies[id] = p.emit(n);
            };
            const int pattern = copy(colour);
            p.highlight_power = power;
            p.highlight_node = p.constant(highlight(power));
            Node light_term{Op::Multiply,pattern,p.highlight_node};
            if (auto mean = facing_highlight(copies,pattern,power)) {
                light_term.op = Op::MeanHighlight;
                light_term.value = *mean;
            }
            const int light = p.emit(light_term);
            p.color = p.emit({Op::Add,diffuse,light});
            // What was only read for its mean must not ask for its texels.
            for (size_t i = saved.code.size(); i < p.code.size(); ++i)
                if (p.code[i].op == Op::Sample && std::none_of(copies.begin(),copies.end(),[&](const auto& c) { return size_t(c.second) == i; }))
                    p.code[i] = Node{Op::Constant,0,0,0,{},4};
            for (int i = int(p.textures.size()); i-- > int(saved.textures.size());) {
                if (std::any_of(p.code.begin(),p.code.end(),[&](const Node& n) { return n.op == Op::Sample && n.b == i; })) continue;
                p.textures.erase(p.textures.begin()+i);
                for (auto& n : p.code) if (n.op == Op::Sample && n.b > i) --n.b;
            }
            registers = saved_registers;
            p.controls = saved.controls;
            p.rgb_inputs = saved.rgb_inputs;
            p.reflection = saved.reflection;
            p.fresnel = saved.fresnel;
            trace << " highlight power=" << power;
        } catch (const std::runtime_error& e) {
            give_up(e.what());
        }
    }

    // Keep the eye-dependent factor outside the offline texture. Match pins, including an
    // instance override on the slope, without assuming the parameter or the material name.
    float emission_fade(Object* lerp) const {
        using diffuse::Inputs;
        const auto pin = Inputs::pin;
        if (!apt::is_a(lerp,"MaterialExpressionLinearInterpolate")) return 0;
        auto* black = pin(lerp,"B");
        if (!apt::is_a(black,"MaterialExpressionConstant") || apt::property(black,"R").as<float>(PropKind::Float) != 0) return 0;
        return clip_ramp(pin(lerp,"Alpha"));
    }

    float clip_ramp(Object* limit) const {
        const auto pin = diffuse::Inputs::pin;
        if (!apt::is_a(limit,"MaterialExpressionConstantClamp") || apt::property(limit,"Min").as<float>(PropKind::Float) != 0 ||
            apt::property(limit,"Max").as<float>(PropKind::Float,1) != 1) return 0;
        auto* product = pin(limit,"Input");
        if (!apt::is_a(product,"MaterialExpressionMultiply")) return 0;
        auto *mask = pin(product,"A"), *rate = pin(product,"B");
        if (!apt::is_a(mask,"MaterialExpressionComponentMask") || !apt::property(mask,"B").flag() ||
            apt::property(mask,"R").flag() || apt::property(mask,"G").flag() || apt::property(mask,"A").flag() ||
            !apt::is_a(rate,"MaterialExpressionScalarParameter")) return 0;
        auto* view = pin(mask,"Input");
        if (!apt::is_a(view,"MaterialExpressionScreenPosition") || apt::property(view,"ScreenAlign").flag()) return 0;
        const float k = inputs.value(rate,"ScalarParameterValues","DefaultValue").as<float>(PropKind::Float);
        return std::isfinite(k) && k > 0 ? k : 0;
    }

    Program compile(MaterialBlend blend) {
        auto* base = inputs.base;
        if (diffuse::remove_surface(base)) {
            p.emission = p.color = p.constant(0.f);
            p.trace = " unlit black surface replacement";
            return std::move(p);
        }
        if (!apt::is_a(base,"Material")) { p.color_error = true; p.error = "missing master"; return p; }
        // An unlit black occluder has no texture to bake. A still taken at
        // one depth turns it into a full-screen veil at every distance.
        // Exclude this exact ramp until the blended pass can read clip Z.
        if (blend == MaterialBlend::Translucent && !inputs.pin(base,"DiffuseColor") &&
            !inputs.pin(base,"EmissiveColor") && apt::property(base,"LightingModel").as<uint8_t>(PropKind::Byte) == 2) {
            auto* opacity = inputs.pin(base,"Opacity");
            if (apt::is_a(opacity,"MaterialExpressionLinearInterpolate")) {
                auto* a = inputs.pin(opacity,"A");
                auto* b = inputs.pin(opacity,"B");
                if (apt::is_a(a,"MaterialExpressionConstant") && number(a,"R") == 0 &&
                    apt::is_a(b,"MaterialExpressionConstant") && number(b,"R") == 1 &&
                    clip_ramp(inputs.pin(opacity,"Alpha"))) {
                    p.color = p.emission = p.alpha = p.constant(0.f);
                    p.trace = " excluded unlit clip-Z opacity ramp";
                    return std::move(p);
                }
            }
        }
        // A pin is transactional. Only its trace survives a failed walk or
        // a separate, runtime emissive branch.
        auto root = [&](const char* name, bool& failed) {
            if (!inputs.pin(base,name)) return -1;
            trace << ' ' << name << ':';
            auto saved = p;
            auto saved_registers = registers;
            std::string error;
            try {
                if (settings.moving_emission && blend == MaterialBlend::Opaque && std::strcmp(name,"EmissiveColor")==0) {
                    auto* lerp = inputs.pin(base,name);
                    if (const float rate = emission_fade(lerp)) {
                        const int colour = pin(lerp,"A");
                        p.depth_fade = rate;
                        return colour;
                    }
                }
                return pin(base,name);
            } catch (const std::runtime_error& ex) {
                error = std::string(name)+"="+ex.what()+" ";
                trace << " diagnostic=" << error;
            }
            p = std::move(saved);
            registers = std::move(saved_registers);
            failed = true;
            p.error += error;
            return -1;
        };
        if (blend == MaterialBlend::Additive) {
            // The frame gets emission * opacity. Both may need the eye.
            live = control_root = true;
            p.coverage = root("Opacity",p.alpha_error);
            control_root = false;
            p.emission = p.color = root("EmissiveColor",p.color_error);
            if (p.color >= 0 && p.coverage >= 0) p.color = p.emit({Op::Multiply,p.color,p.select(p.coverage,1)});
            const auto lighting = apt::property(base,"LightingModel");
            p.sheen = inputs.pin(base,"DiffuseColor") && (!lighting.data || lighting.as<uint8_t>(PropKind::Byte) != 2);
            p.trace = trace.str();
            return std::move(p);
        }
        p.masked = blend == MaterialBlend::Masked;
        p.clip = number(base,"OpacityMaskClipValue",.5f);
        if (p.masked || blend == MaterialBlend::Translucent) {
            control_root = true;
            p.alpha = root(p.masked ? "OpacityMask" : "Opacity",p.alpha_error);
            control_root = false;
        }
        p.color = root("DiffuseColor",p.color_error);
        if (settings.load && settings.highlight && p.color >= 0 && !p.color_error) shine();
        if (p.color < 0 && !p.color_error) {
            p.emission = root("EmissiveColor",p.color_error);
            p.color = p.emission;
            // An unlit translucent surface without a colour output contributes only
            // fog and opacity. The neutral white used for lit masks would paint it.
            if (p.color < 0 && !p.color_error && p.alpha >= 0 && blend == MaterialBlend::Translucent &&
                (settings.unlit_opacity || apt::is_a(base, "DecalMaterial")) &&
                apt::property(base, "LightingModel").as<uint8_t>(PropKind::Byte) == 2)
                p.color = p.emission = p.constant(0.f);
        } else if (inputs.pin(base,"EmissiveColor")) {
            auto plain = p;
            auto plain_registers = registers;
            bool failed = false;
            const int id = root("EmissiveColor",failed);
            if (id >= 0 && !p.emitter && !(p.code[id].streams & view_input) && (settings.keep_dark || (!black(id) &&
                (p.code[id].op != Op::Constant || std::max({p.code[id].value[0],p.code[id].value[1],p.code[id].value[2]}) > 0)))) {
                p.glow = id;
                // These describe the base colour only.
                p.controls = std::move(plain.controls);
                p.rgb_inputs = std::move(plain.rgb_inputs);
                p.reflection = plain.reflection;
                p.fresnel = plain.fresnel;
            } else {
                p = std::move(plain);
                registers = std::move(plain_registers);
            }
            trace << " separate-emission";
        }
        if (p.alpha >= 0) {
            const unsigned dependencies=p.code[p.alpha].streams;
            if (dependencies & view_input) trace << " coverage=view";
            else if (dependencies & vertex_input) trace << (p.emitter ? " coverage=emitter" : " coverage=vertex");
            else if (dependencies) trace << " coverage=texture";
            else trace << " coverage=scalar";
        }
        p.trace = trace.str();
        return std::move(p);
    }
};

inline Streams vertex_uv(const RenderMesh& mesh, unsigned i) {
    const auto& v = mesh.vertices.at(i);
    Streams result{};
    result[0] = {v.u,v.v};
    result[1] = {v.u2,v.v2};
    for (int k = 2; k < 4; ++k)
        if (mesh.num_tex_coords > unsigned(k)) result[k] = mesh.uv(i,k);
    for (int k = 1; k < 4; ++k)
        result[k] = result[stream(k,mesh.num_tex_coords)];
    return result;
}

// Rasterize in the non-overlapping lightmap chart, or in a window of it: `origin` and `size`. Other UVs are attributes,
// never substituted for each other. Extend chart edges into the padding. With `overlap` the pieces of a mesh may lie on
// each other in the chart, and the first one gives the texel.
inline std::vector<Streams> chart(const RenderMesh& mesh, unsigned first, unsigned count,
                                  int channel, int w, int h, std::vector<Vec>* colors = nullptr,
                                  UV origin = {0,0}, UV size = {1,1}, bool window = false, bool overlap = false,
                                  bool top_left = false) {
    if (channel < 0 || channel >= 4 || w <= 0 || h <= 0 ||
        w > std::numeric_limits<int>::max()/h || count%3 ||
        first > mesh.indices.size() || count > mesh.indices.size()-first) return {};
    const size_t end = size_t(first)+count;
    for (size_t j=first; j<end; ++j) {
        const auto i = mesh.indices[j];
        if (i >= mesh.vertices.size() || (mesh.num_tex_coords >= 3 && i >= mesh.more_uvs[0].size()) ||
            (mesh.num_tex_coords >= 4 && i >= mesh.more_uvs[1].size()) ||
            (colors && i >= mesh.vertex_colors.size())) return {};
        const auto uv = vertex_uv(mesh,i);
        for (int k=0;k<2;++k) {
            const float x = (uv[channel][k]-origin[k])/size[k];
            if (!std::isfinite(x) || (!window && (x < -1e-4f || x > 1.f+1e-4f))) return {};
        }
    }
    std::vector<Streams> table(w*h);
    if (colors) colors->resize(w*h);
    std::vector<int> queue;
    std::vector<bool> filled(w*h);
    for (size_t j = first; j < end; j += 3) {
        const auto a = vertex_uv(mesh,mesh.indices.at(j));
        const auto b = vertex_uv(mesh,mesh.indices.at(j+1));
        const auto c = vertex_uv(mesh,mesh.indices.at(j+2));
        auto u = a[channel], v = b[channel], t = c[channel];
        for (auto* corner : {&u,&v,&t}) for (int k=0;k<2;++k) (*corner)[k] = ((*corner)[k]-origin[k])/size[k];
        float dx = v[0]-u[0], dy = v[1]-u[1], ex = t[0]-u[0], ey = t[1]-u[1];
        float det = dx*ey-dy*ex;
        if (std::abs(det) < 1e-12f) continue;
        int left = std::max(0,int(w*std::min({u[0],v[0],t[0]})));
        int top = std::max(0,int(h*std::min({u[1],v[1],t[1]})));
        int right = std::min(w-1,int(w*std::max({u[0],v[0],t[0]})));
        int bottom = std::min(h-1,int(h*std::max({u[1],v[1],t[1]})));
        for (int y=top; y<=bottom; ++y) for (int x=left; x<=right; ++x) {
            float s=(x+.5f)/w-u[0], r=(y+.5f)/h-u[1];
            float f=(s*ey-r*ex)/det, g=(dx*r-dy*s)/det;
            if (f < -1e-6f || g < -1e-6f || f+g > 1.f+1e-6f) continue;
            // Two islands can meet exactly on a texel centre at the higher
            // resolution. Rasterize that edge once, even with opposite windings.
            // Conflicting samples in triangle interiors still reject the chart.
            if (top_left) {
                const auto owns = [det](float x, float y) {
                    if (det < 0) x = -x, y = -y;
                    return y < 0 || (y == 0 && x > 0);
                };
                if ((g <= 1e-6f && !owns(dx,dy)) || (f <= 1e-6f && !owns(-ex,-ey)) ||
                    (1-f-g <= 1e-6f && !owns(ex-dx,ey-dy))) continue;
            }
            int id=y*w+x;
            if ((window || overlap) && filled[id]) continue;  // on the edge of two pieces that touch in the chart
            auto assign = [&](float& dest, float value, float tolerance = 1e-4f) {
                if (!std::isfinite(value) || (filled[id] && std::abs(dest-value)>tolerance)) return false;
                dest=value;
                return true;
            };
            if (colors) {
                for (int k=0;k<4;++k) {
                    auto component = [&](int corner) {
                        auto packed = mesh.vertex_colors.at(mesh.indices.at(j+corner));
                        return float((packed >> (k==3 ? 24 : 16-8*k)) & 255)/255;
                    };
                    if (!assign((*colors)[id][k],(1-f-g)*component(0)+f*component(1)+g*component(2)))
                        return {};
                }
            }
            for (int k=0;k<4;++k) for (int d=0;d<2;++d)
                if (!assign(table[id][k][d],(1-f-g)*a[k][d]+f*b[k][d]+g*c[k][d],1e-4f)) return {};
            if (!filled[id]) queue.push_back(id);
            filled[id]=true;
        }
    }
    if (queue.empty()) return {};
    for (size_t j=0;j<queue.size();++j) {
        int i=queue[j];
        auto fill = [&](int to) {
            if (filled[to]) return;
            filled[to]=true;
            table[to]=table[i];
            if (colors) (*colors)[to]=(*colors)[i];
            queue.push_back(to);
        };
        if (i%w) fill(i-1);
        if (i%w+1<w) fill(i+1);
        if (i>=w) fill(i-w);
        if (i+w<w*h) fill(i+w);
    }
    return table;
}

// The mask of a cutout for the test at one half that the console does. It must be a straight line: the smaller
// mips, the texture filter and the blend of two mips all take means, and a mean of a bent mask falls on the
// other side of the test. A thin wire then breaks into dots or disappears with distance.
inline float cutout_alpha(float mask, float clip) {
    return .5f + (mask - clip) * .5f / std::max(clip, 1 - clip);
}

inline void pack_alpha(TextureData& t, std::vector<float> coverage) {
    for (auto& m : t.mips) {
        int w=m.width, h=m.height;
        std::vector<uint8_t> data(m.data.size()*2);
        for (int y=0;y<h;y+=4) for (int x=0;x<w;x+=4) {
            int offset=(y/4*(w/4)+x/4)*16;
            uint8_t bytes[16];
            for (int j=0;j<16;++j)
                bytes[j]=uint8_t(std::lround(255*coverage[(y+j/4)*w+x+j%4]));
            encode_bc3_alpha(bytes,data.data()+offset);
            std::memcpy(data.data()+offset+8,m.data.data()+offset/2,8);
        }
        m.data.swap(data);
        m.bulk_count=m.bulk_size=int(m.data.size());
        for (int y=0;y<h;y+=2) for (int x=0;x<w;x+=2) {
            int i=y*w+x;
            coverage[(y/2)*(w/2)+x/2] = (coverage[i]+coverage[i+1]+coverage[i+w]+coverage[i+w+1])*.25f;
        }
    }
    t.format=TextureFormat::DXT5;
}

// What a texture coordinate is made of: one line per component, so that a
// product, an offset, a swap or a rebuilt pair keeps its real rate.
struct Line { int channel = -1; float u = 0, v = 0, offset = 0; };
using Lines = std::array<Line,2>;

inline std::optional<Lines> lines(const Program& p, int id) {
    const auto& n = p.code[id];
    if (n.op == Op::Constant) return Lines{Line{-1,0,0,n.value[0]},Line{-1,0,0,n.value[1]}};
    if (n.op == Op::Coord) return Lines{Line{n.a,n.value[0],0,n.value[2]},Line{n.a,0,n.value[1],n.value[3]}};
    if (n.op == Op::Mask) {
        const auto a = lines(p,n.a);
        if (!a || (n.b != 1 && n.b != 2 && n.b != 3)) return {};
        return n.b == 3 ? *a : Lines{(*a)[n.b-1],(*a)[n.b-1]};
    }
    if (n.op != Op::Multiply && n.op != Op::Add && n.op != Op::Subtract && n.op != Op::Append) return {};
    const auto a = lines(p,n.a), b = lines(p,n.b);
    if (!a || !b) return {};
    if (n.op == Op::Append)
        return p.code[n.a].width == 1 && p.code[n.b].width == 1 ? std::optional(Lines{(*a)[0],(*b)[0]}) : std::nullopt;
    Lines out;
    for (int k=0;k<2;++k) {
        auto x=(*a)[k], y=(*b)[k];
        if (n.op == Op::Multiply) {
            if (x.channel >= 0) std::swap(x,y);
            if (x.channel >= 0) return {};
            out[k]={y.channel,y.u*x.offset,y.v*x.offset,y.offset*x.offset};
        } else {
            if (x.channel >= 0 && y.channel >= 0 && x.channel != y.channel) return {};
            const float s = n.op == Op::Add ? 1.f : -1.f;
            out[k]={std::max(x.channel,y.channel),x.u+s*y.u,x.v+s*y.v,x.offset+s*y.offset};
        }
    }
    return out;
}

// The channels of each sample that the graph reads, and whether a coordinate
// is used for anything but sampling.
struct Reads { std::vector<int> bits; std::vector<bool> node; bool coordinate = false; };
inline Reads reads(const Program& p) {
    Reads out{std::vector<int>(p.code.size()),std::vector<bool>(p.code.size())};
    auto& seen = out.node;
    std::vector<std::pair<int,int>> stack;
    for (int id : {p.color,p.alpha,p.glow}) if (id >= 0) stack.push_back({id,id == p.alpha ? 1 : 7});
    while (!stack.empty()) {
        const auto [id,bits] = stack.back();
        stack.pop_back();
        const auto& n = p.code[id];
        if (n.op == Op::Sample) { out.bits[id] |= bits; seen[id] = true; continue; }
        if (n.op == Op::Coord) out.coordinate = true;
        if (seen[id]) continue;
        seen[id] = true;
        if (n.op == Op::Mask) { stack.push_back({n.a,n.b}); continue; }
        if (n.op == Op::Constant || n.op == Op::Coord || n.op == Op::Cube || n.op == Op::Fresnel ||
            n.op == Op::Vertex || n.op == Op::View) continue;
        stack.push_back({n.a,15});
        if (n.op == Op::Invert || n.op == Op::Abs || n.op == Op::Frac || n.op == Op::Ceil || n.op == Op::Sine) continue;
        stack.push_back({n.b,15});
        if (n.op == Op::Lerp || n.op == Op::Clamp) stack.push_back({n.c,15});
    }
    return out;
}

// True when moving along one axis of a texture changes nothing the graph reads.
inline bool constant_along(const ads::Plane& t, int axis, int bits) {
    const int length = axis ? t.h : t.w, rows = axis ? t.w : t.h;
    for (int k=0;k<4;++k) if (bits & (1<<k)) for (int r=0;r<rows;++r) {
        auto at = [&](int i) { return axis ? t.at(r,i,k) : t.at(i,r,k); };
        float mean=0, off=0;
        for (int i=0;i<length;++i) mean+=at(i)/length;
        for (int i=0;i<length;++i) off+=std::abs(at(i)-mean)/length;
        if (off > .02f) return false;
    }
    return true;
}

// One image repeats at one rate. Keep the slowest layer of the graph exact and
// let the others make a whole number of turns in it, at most 6% off.
inline float common_rate(const std::vector<float>& rates) {
    if (rates.empty()) return 1;
    const float slow = *std::min_element(rates.begin(),rates.end());
    float best = slow, least = INFINITY;
    for (int turns=1;turns<=4;++turns) {
        const float rate = slow/turns;
        float error = 0;
        for (float r : rates) error=std::max(error,std::abs(std::max(1.f,std::round(r/rate))*rate/r-1));
        if (error < least-1e-4f) { least=error; best=rate; }
        if (error <= .06f) break;
    }
    return best;
}

struct Period { Program program; UV rate{1,1}; };

// How many times the image doubles so that a layer slower than one unit fits.
inline int doublings(float rate) {
    return std::clamp(int(std::lround(std::log2(std::max(1.f,1.f/rate)))),0,8);
}

// Rewrite the samples of one UV channel to share a period. Nothing is returned
// for a graph that the plain bake already repeats exactly, or cannot be split.
inline std::optional<Period> period(const Program& p, const std::vector<ads::Plane>& images) {
    const auto used = reads(p);
    if (used.coordinate) return {};
    std::map<int,Lines> layers;
    std::array<std::vector<float>,2> rates;
    bool whole = true;
    for (size_t i=0;i<p.code.size();++i) {
        const auto& n = p.code[i];
        if (n.op != Op::Sample || !used.bits[i]) continue;
        auto l = lines(p,n.a);
        if (!l || n.clamp_u || n.clamp_v || (*l)[0].v || (*l)[1].u) return {};
        for (int k=0;k<2;++k) {
            const float r = std::abs(k ? (*l)[1].v : (*l)[0].u);
            if (!std::isfinite(r) || !std::isfinite((*l)[k].offset)) return {};
            whole &= r == std::round(r);
            if (!r) continue;
            if (constant_along(images.at(n.b),k,used.bits[i])) (*l)[k]={(*l)[k].channel,0,0,.5f};
            else rates[k].push_back(r);
        }
        layers.emplace(int(i),*l);
    }
    if ((whole && !p.fades) || layers.empty()) return {};  // one unit holds all of it; a fine pattern needs less
    Period out;
    for (int k=0;k<2;++k) out.rate[k]=common_rate(rates[k]);
    auto& q = out.program;
    q = p;
    q.code.clear();
    std::vector<int> moved(p.code.size());
    for (size_t i=0;i<p.code.size();++i) {
        auto n = p.code[i];
        if (const auto it = layers.find(int(i)); it != layers.end()) {
            float turn[2];
            for (int k=0;k<2;++k) {
                const float r = k ? it->second[1].v : it->second[0].u;
                turn[k] = r ? std::copysign(std::max(1.f,std::round(std::abs(r)/out.rate[k]))*out.rate[k],r) : 0;
            }
            const int channel = std::max({0,it->second[0].channel,it->second[1].channel});
            n.a = q.emit({Op::Coord,channel,0,0,{turn[0],turn[1],it->second[0].offset,it->second[1].offset}});
        } else if (n.op != Op::Coord && n.op != Op::Constant && n.op != Op::Cube && n.op != Op::Fresnel &&
                   n.op != Op::Vertex && n.op != Op::View) {
            n.a=moved[n.a];
            if (n.op != Op::Mask && n.op != Op::Sample) { n.b=moved[n.b]; n.c=moved[n.c]; }
        }
        moved[i] = q.emit(n);
    }
    for (int* id : {&q.color,&q.alpha,&q.glow,&q.emission}) if (*id >= 0) *id=moved[*id];
    return out;
}

// A solid texture contributes colour but has no frequency. Remove its coordinate
// dependency before choosing which pattern to keep. Compare every decoded channel,
// including alpha. Even a single different texel keeps the sample live.
inline Program fold_solid_samples(const Program& p, const std::vector<ads::Plane>& images) {
    Program q = p;
    q.code.clear();
    for (auto n : p.code) {
        if (n.op == Op::Sample) {
            const auto& t = images.at(n.b);
            if (std::equal(t.pixels.begin()+4,t.pixels.end(),t.pixels.begin()))
                n = {Op::Constant,0,0,0,{t.at(0,0,0),t.at(0,0,1),t.at(0,0,2),t.at(0,0,3)},4};
        }
        q.emit(n);
    }
    return q;
}

// Integrate a discarded atlas layer on the section before chart padding.
// Sample triangle interiors on a barycentric lattice, weighting by UV area.
// A sub-texel triangle still contributes its centroid.
inline Vec section_mean(const ads::Plane& image, const Lines& lines, const RenderMesh& mesh,
                        unsigned first, unsigned count, bool clamp_u, bool clamp_v) {
    std::array<double,4> sum{};
    double total = 0;
    auto point = [&](size_t j) {
        const auto uv = vertex_uv(mesh,mesh.indices.at(j));
        UV result{};
        for (int k=0;k<2;++k) {
            const auto& l = lines[k];
            const auto xy = l.channel < 0 ? UV{} : uv[stream(l.channel,coordinate_count(&mesh))];
            result[k] = l.u*xy[0]+l.v*xy[1]+l.offset;
        }
        return result;
    };
    for (size_t j=first;j+2<size_t(first)+count;j+=3) {
        auto a=point(j), b=point(j+1), c=point(j+2);
        for (int k=0;k<2;++k) { b[k]-=a[k]; c[k]-=a[k]; }
        const double area = std::abs(double(b[0])*c[1]-double(b[1])*c[0]);
        if (!(area > 0) || !std::isfinite(area)) continue;
        const double side = std::ceil(std::sqrt(area*image.w*image.h));
        const int n = side > 256 ? 256 : int(side);
        const double weight = area/(n*n);
        for (int y=0;y<n;++y) for (int x=0;x<n-y;++x) {
            for (int t=1;t<=1+(x+y+1<n);++t) {
                const float f=(x+t/3.f)/n, g=(y+t/3.f)/n;
                const float u=a[0]+f*b[0]+g*c[0], v=a[1]+f*b[1]+g*c[1];
                for (int k=0;k<4;++k) sum[k]+=weight*image.sample(u,v,k,clamp_u,clamp_v);
            }
        }
        total+=area;
    }
    Vec result{};
    if (total) for (int k=0;k<4;++k) result[k]=float(sum[k]/total);
    else if (count) {
        const auto uv=point(first);
        for (int k=0;k<4;++k) result[k]=image.sample(uv[0],uv[1],k,clamp_u,clamp_v);
    }
    return result;
}

// Replace some layers by their mean colour. Loses their pattern, keeps their
// tint: the renderer has one colour texture and one UV for it.
template<class Drop>
Program flatten(const Program& p, const std::vector<ads::Plane>& images, Drop drop,
                const RenderMesh* section = nullptr, unsigned first = 0, unsigned count = 0) {
    Program q = p;
    q.code.clear();
    std::vector<Vec> mean;
    for (const auto& t : images) {
        std::array<double,4> sum{};
        for (int y=0;y<t.h;++y) for (int x=0;x<t.w;++x) for (int k=0;k<4;++k) sum[k]+=t.at(x,y,k);
        auto& m = mean.emplace_back();
        for (int k=0;k<4;++k) m[k]=float(sum[k]/t.w/t.h);
    }
    for (auto n : p.code) {
        if (n.op == Op::Sample) {
            const auto l = lines(p,n.a);
            if (l && drop(*l))
                n={Op::Constant,0,0,0,section ? section_mean(images.at(n.b),*l,*section,first,count,
                                                              n.clamp_u,n.clamp_v) : mean.at(n.b),4};
        }
        q.emit(n);
    }
    return q;
}

// The UV that carries the detail of a surface: the coverage decides if there is
// one, then the channel with the most texture repeats over the section.
inline int detail_channel(const Program& p, const RenderMesh& mesh, unsigned first, unsigned count, int channels,
                          const std::vector<ads::Plane>* images = nullptr, int width = 0, int height = 0) {
    std::array<float,4> area{}, rate{};
    for (size_t j=first;j+2<size_t(first)+count && j+2<mesh.indices.size();j+=3) {
        const auto a=vertex_uv(mesh,mesh.indices[j]), b=vertex_uv(mesh,mesh.indices[j+1]), c=vertex_uv(mesh,mesh.indices[j+2]);
        for (int k=0;k<4;++k)
            area[k]+=std::abs((b[k][0]-a[k][0])*(c[k][1]-a[k][1])-(b[k][1]-a[k][1])*(c[k][0]-a[k][0]));
    }
    const auto used = reads(p);
    unsigned covered = p.alpha >= 0 ? p.code[p.alpha].streams & 15 : 0;
    for (size_t i=0;i<p.code.size();++i) {
        const auto& n = p.code[i];
        if (n.op != Op::Sample || !used.bits[i]) continue;
        const auto l = lines(p,n.a);
        if (!l || (*l)[0].channel < 0) continue;
        const int k = stream((*l)[0].channel,channels);
        rate[k]=std::max(rate[k],std::abs((*l)[0].u*(*l)[1].v));
    }
    int best=-1;
    for (int k=0;k<4;++k) {
        if (!rate[k] || (covered && !(covered & (1u<<k)))) continue;
        if (best < 0 || area[k]*rate[k] > area[best]*rate[best]) best=k;
    }
    if (covered & (covered-1)) return -1;
    // Once a repeat fits in one output texel, frequency stops predicting
    // detail. Compare each single-UV approximation with the full graph on
    // the same surface points. Preserve the existing choice for coverage,
    // for the chapter cooker and for well-resolved layers.
    if (!images || covered || best < 0 || rate[best] < width*height || p.color < 0 || p.glow >= 0)
        return best;
    double lowest = std::numeric_limits<double>::infinity();
    std::vector<Vec> ref, sample;
    for (int k=0;k<channels && k<4;++k) {
        if (!rate[k]) continue;
        const auto candidate = flatten(p,*images,[&](const Lines& l) {
            return l[0].channel >= 0 && stream(l[0].channel,channels) != k;
        },&mesh,first,count);
        double error = 0;
        for (size_t j=first;j+2<size_t(first)+count;j+=3) {
            const auto* t = &mesh.indices.at(j);
            const auto& a=mesh.vertices.at(t[0]).pos;
            const auto& b=mesh.vertices.at(t[1]).pos;
            const auto& c=mesh.vertices.at(t[2]).pos;
            const float e[3]={b.x-a.x,b.y-a.y,b.z-a.z}, f[3]={c.x-a.x,c.y-a.y,c.z-a.z};
            const double weight=std::hypot(e[1]*f[2]-e[2]*f[1],e[2]*f[0]-e[0]*f[2],e[0]*f[1]-e[1]*f[0]);
            const auto u=vertex_uv(mesh,t[0]), v=vertex_uv(mesh,t[1]), w=vertex_uv(mesh,t[2]);
            // Odd lattice size avoids locking the probes to a power-of-two tile.
            constexpr int side = 7;
            for (int y=0;y<side;++y) for (int x=0;x<side-y;++x) {
                const float r=(x+1.f/3)/side, s=(y+1.f/3)/side;
                Streams uv{};
                for (int i=0;i<4;++i) for (int d=0;d<2;++d)
                    uv[i][d]=(1-r-s)*u[i][d]+r*v[i][d]+s*w[i][d];
                if (!p.evaluate(uv,*images,ref) || !candidate.evaluate(uv,*images,sample)) return -1;
                for (int d=0;d<3;++d) error+=weight*std::abs(ref[p.color][d]-sample[candidate.color][d]);
            }
        }
        if (error < lowest) { lowest=error; best=k; }
    }
    return best;
}

struct Result {
    const char* averaged = nullptr;  // which layers were replaced by their mean
    int chart_request = 0;  // original side if UV overlap forced a smaller chart
    MaterialCoordinates uv;
    TextureData image;
    std::optional<float> opacity;
    float emission = 0;  // add to the irradiance of the surface
    Vec solid{};
    Vec peak{};          // the largest value of each channel
    float gain = 1;      // the image holds the colour divided by it, see Headroom
    float tint = 1;      // linear multiplier beyond the packed gain byte
    float over = 0;      // the share of the texels that still goes over one, and stops there
    bool valid = false;
};

inline unsigned streams(const Program& p, int count) {
    unsigned used = 0;
    for (auto id : {p.color,p.alpha,p.glow}) if (id >= 0) used |= p.code[id].streams;
    unsigned bound = used & (vertex_input | view_input);
    for (int i=0;i<4;++i) if (used & (1u<<i)) bound |= 1u<<stream(i,count);
    return bound;
}

// A directional backdrop can combine reflected light and a window pattern
// in the same UV set. Keep the pattern out of the lit reflection table.
inline bool directional_windows(const Program& p) {
    return p.complete() && p.alpha < 0 && p.color >= 0 && p.glow >= 0 &&
           !p.film && !p.mirror && !p.timed && !p.rolls && !p.fades && !p.emitter && !p.runner &&
           p.code[p.color].streams == 1u && p.code[p.glow].streams == 1u &&
           std::any_of(p.cubes.begin(),p.cubes.end(),
                       [](const auto& read) { return read.second != natural_axes; });
}

// A scalar texture mask times a constant colour is a separate light.
// If the diffuse graph mixes UV sets, fitting one emission into its atlas
// also lights the dark texels. Keep the mask on its own UV and add it
// after the diffuse pass. Only accept a direct, single-channel sample.
inline bool masked_light(const Program& p) {
    if (!p.complete() || p.alpha >= 0 || p.color < 0 || p.glow < 0 || p.film || p.mirror ||
        p.timed || p.rolls || p.fades || p.emitter || p.runner) return false;
    const auto& mul = p.code[p.glow];
    if (mul.op != Op::Multiply) return false;
    int mask = mul.a, colour = mul.b;
    if (p.code[mask].op == Op::Constant) std::swap(mask, colour);
    const auto& channel = p.code[mask];
    const auto& tint = p.code[colour];
    if (tint.op != Op::Constant || tint.width != 3 || channel.op != Op::Mask || channel.width != 1) return false;
    const auto& sample = p.code[channel.a];
    if (sample.op != Op::Sample || p.code[sample.a].op != Op::Coord) return false;
    const unsigned uv = p.code[p.color].streams;
    return (uv & sample.streams) && (uv & ~sample.streams) && !(uv & (vertex_input | view_input));
}

// A colour painted on the mesh needs no UV chart. Only move a linear RGB
// product to the vertices: an arbitrary function of interpolated colours
// need not agree with the interpolation of that function.
inline std::optional<Vec> vertex_emission(const Program& p) {
    if (!p.complete() || p.emitter || p.color < 0 || p.color != p.emission || p.alpha >= 0 ||
        p.glow >= 0 || !p.textures.empty() || !p.cubes.empty() || streams(p,4) != vertex_input) return {};
    const auto& product = p.code[p.color];
    if (product.op != Op::Multiply) return {};
    auto rgb = [&](int i) -> const Node& {
        const auto& n = p.code[i];
        return n.op == Op::Mask && n.b == 7 ? p.code[n.a] : n;
    };
    const auto& a = rgb(product.a);
    const auto& b = rgb(product.b);
    const auto* scale = a.op == Op::Vertex ? &b : b.op == Op::Vertex ? &a : nullptr;
    if (!scale || scale->op != Op::Constant || scale->width == 2) return {};
    for (int k = 0; k < 3; ++k)
        if (!(scale->value[k] >= 0 && scale->value[k] <= 65504)) return {};
    return scale->value;
}

// Haze cards multiply the frame by a graph of the pixel depth alone. Reduce
// it to 1 + slope * max(depth - start, 0), or nothing if it is anything else.
struct DepthGain { float slope, start; };
inline std::optional<DepthGain> depth_gain(const Program& p) {
    if (!p.complete() || p.color < 0 || p.alpha >= 0 || p.glow >= 0 || !p.textures.empty() ||
        p.code[p.color].streams != view_input) return {};
    std::vector<Vec> reg;
    auto at = [&](float depth) {
        p.evaluate({},{},reg,-1,scalar(1),depth);
        const auto& c=reg[p.color];
        return c[0]==c[1] && c[1]==c[2] ? c[0] : NAN;
    };
    const float slope=(at(65536)-at(32768))/32768;
    if (!(slope > 0)) return {};
    const DepthGain gain{slope,32768-(at(32768)-1)/slope};
    if (gain.start < 0) return {};
    for (float w=16; w<=65536; w*=1.1f) {
        const float expected=1+slope*std::max(w-gain.start,0.f);
        if (!(std::abs(at(w)-expected) <= 1e-3f*expected)) return {};
    }
    return gain;
}

// The renderer draws base * (light + emission). Fit D*light + E to it: exact
// under a middling light, and everywhere when E has the hue of D.
// `least` is an emission that another look of the same surface needs: they share the light map.
inline float fit_emission(std::vector<float>& base, const std::vector<float>& glow, bool shaded, float least = 0,
                          float light = .5f, bool exact = false) {
    constexpr float most = 8;
    float d=0, e=0, peak=0;
    for (size_t i=0;i<base.size();++i) {
        d+=base[i]; e+=glow[i];
        peak=std::max(peak,base[i]*light+glow[i]);
    }
    d/=base.size(); e/=base.size();
    float amount=0;
    if (shaded) {
        // Keep the base bright enough for BC1, and at most one.
        amount=std::min(e/std::max(d,1e-3f),(d*light+e)/.1f-light);
        amount=std::ceil(std::clamp(std::max(amount,peak-light),0.f,most)*16)/16;
        amount=exact ? least : std::max(amount,least);  // the pictures of a film share it
    }
    for (size_t i=0;i<base.size();++i)
        base[i]=shaded ? (base[i]*light+glow[i])/(light+amount) : base[i]+glow[i];
    return amount;
}

// An image stops at one, and a colour with its highlight goes over. The gain of the material, in the hundredths of
// SceneMaterial::diffuse_gain(), takes the rest back. It multiplies linear light, or on a vertex-lit surface the encoded
// colour (material_tint and vertex_exposure_ in render.cpp).
enum class Headroom { None, Linear, Encoded };
inline float headroom_scale(float gain, Headroom to) { return to == Headroom::Encoded ? std::pow(gain,2.2f) : gain; }
// The linear colour of the image whose shown colour, with the gain, is x. The code of an image is not a power near black,
// so the encoded gain divides the code itself.
inline float under_gain(float x, float gain, Headroom to) {
    if (to != Headroom::Encoded) return std::min(x/gain,1.f);
    const float code = x > 1 ? std::pow(x,1/2.2f) : vita::xbox_linear_to_gamma_fast(x);
    return vita::xbox_gamma_to_linear_fast(code/gain);
}
inline float headroom_gain(const std::vector<float>& rgb, Headroom to) {
    const float top = rgb.empty() || to == Headroom::None ? 0.f : *std::max_element(rgb.begin(),rgb.end());
    if (top <= 1.02f) return 1.f;
    const float gain = to == Headroom::Encoded ? std::pow(top,1/2.2f) : top;
    return std::ceil(std::min(gain,2.55f)*100.f-.01f)/100.f;
}

// Some places of a baked picture with the program that made it, to ask what they show under another light or angle.
struct Probe {
    static constexpr int side = 8;
    Program program;
    std::vector<ads::Plane> images;
    std::vector<Streams> places;
    std::vector<Vec> vertex;
};

// One surface fades where the eye is about to touch it, another one far away. The picture of both is the one that covers
// most, close by or from across a room. `compile` takes the distance.
template<class Compile>
Program fullest(Compile compile) {
    auto far_ = compile(1000.f);
    if (!far_.distant || !far_.complete() || far_.alpha < 0) return far_;
    auto near_ = compile(10.f);
    TextureData grey;
    grey.format = TextureFormat::A8R8G8B8;
    grey.width = grey.height = 4;
    grey.mips.resize(1);
    grey.mips[0].width = grey.mips[0].height = 4;
    grey.mips[0].data.assign(4*4*4,128);
    const std::vector<ads::Plane> images(far_.textures.size(),ads::Plane(grey));
    const auto cover = [&](const Program& p) {
        std::vector<Vec> reg;
        Streams uv;
        uv.fill({.5f,.5f});
        if (streams(p,4) & view_input || !p.evaluate(uv,images,reg)) return 0.f;
        return std::clamp(reg[p.alpha][0],0.f,1.f);
    };
    return cover(near_) > cover(far_) ? near_ : far_;
}

// The parts of a section that share no vertex, each as a mesh of its own.
inline std::vector<RenderMesh> pieces(const RenderMesh& mesh, unsigned first, unsigned count) {
    std::map<uint32_t,uint32_t> up;
    auto top = [&](uint32_t i) {
        while (up.try_emplace(i,i).first->second != i) i=up[i];
        return i;
    };
    for (size_t j=first;j+2<size_t(first)+count;j+=3)
        for (int k=1;k<3;++k) up[top(mesh.indices.at(j+k))]=top(mesh.indices.at(j));
    std::map<uint32_t,std::vector<uint32_t>> parts;
    for (size_t j=first;j+2<size_t(first)+count;j+=3) {
        auto& p = parts[top(mesh.indices[j])];
        p.insert(p.end(),{mesh.indices[j],mesh.indices[j+1],mesh.indices[j+2]});
    }
    std::vector<RenderMesh> out;
    for (auto& [at,indices] : parts) {
        auto& m = out.emplace_back();
        m.vertices=mesh.vertices;
        m.more_uvs=mesh.more_uvs;
        m.num_tex_coords=mesh.num_tex_coords;
        m.indices.assign(indices.begin(),indices.end());
    }
    return out;
}

// Several waves that run through each other at their own speeds cover next to nothing at one instant, and much a moment later.
// Their picture takes the mean coverage. One layer that slides (a line of text) has a true picture at time 0 and keeps it.
template<class Compile>
void add_moments(Program& p, Compile compile) {
    if (!p.complete() || p.alpha < 0 || p.masked) return;
    constexpr int count = 32;
    std::vector<Program> moments;
    for (int i=1;i<count;++i) {
        moments.push_back(compile(.618034f*i));  // spreads slow and fast layers over their whole way
        const auto& q = moments.back();
        if (!q.complete() || q.alpha < 0 || q.textures != p.textures) return;
        if (i > 1) continue;
        auto coverage = q;
        coverage.color = coverage.glow = coverage.emission = -1;
        const auto live = reads(coverage);
        std::set<std::array<float,2>> speeds;
        for (size_t j=0;j<q.code.size();++j)
            if (q.code[j].op == Op::Sample && live.bits[j])
                if (const auto it = q.pans.find(q.code[j].a); it != q.pans.end()) speeds.insert(it->second);
        if (speeds.size() < 2) return;
    }
    p.moments = std::move(moments);
}

// A colour mask can span a panel on its own UV while the same panel occupies
// only a fraction of the light chart. Give that area at least the number of
// texels read from the mask, up to the largest page used by period() below.
// Both areas are twice the triangle area, so rotation of a chart costs nothing.
inline int colour_mask_side(const Program& p, const RenderMesh& mesh, unsigned first, unsigned count,
                            int side, const std::vector<ads::Plane>& sources) {
    const auto live = reads(p);
    for (size_t i = 0; i < p.code.size(); ++i) {
        const auto& mix = p.code[i];
        if (!live.node[i] || mix.op != Op::Lerp || p.code[mix.a].streams || p.code[mix.b].streams) continue;
        const auto& mask = p.code[mix.c];
        const auto& sample = mask.op == Op::Mask ? p.code[mask.a] : mask;
        if (sample.op != Op::Sample) continue;
        const auto uv = lines(p, sample.a);
        if (!uv || (*uv)[0].channel < 0 || (*uv)[0].channel != (*uv)[1].channel) continue;
        const int from = stream((*uv)[0].channel, mesh.num_tex_coords);
        if (from >= 4 || from == mesh.lightmap_channel) continue;
        const auto& image = sources.at(sample.b);
        const float texels = float(image.w) * image.h * std::abs((*uv)[0].u * (*uv)[1].v - (*uv)[0].v * (*uv)[1].u);
        for (size_t j = first; j < size_t(first) + count && side < 1024; j += 3) {
            const auto a = vertex_uv(mesh, mesh.indices[j]), b = vertex_uv(mesh, mesh.indices[j+1]),
                       c = vertex_uv(mesh, mesh.indices[j+2]);
            const auto area = [&](int k) {
                return std::abs((b[k][0]-a[k][0])*(c[k][1]-a[k][1]) - (c[k][0]-a[k][0])*(b[k][1]-a[k][1]));
            };
            const float chart_area = area(mesh.lightmap_channel);
            if (chart_area < 1e-12f) continue;
            const float need = area(from) * texels;
            while (side < 1024 && chart_area * side * side < need) side *= 2;
        }
    }
    return side;
}

template<class Load>
Result bake(const Program& source, Load load, int limit, const RenderMesh* mesh = nullptr,
            unsigned first = 0, unsigned count = 0, Vec factor = scalar(1), bool vertex_lit = false,
            bool shaded = true, float least_emission = 0, float light = .5f, std::vector<float>* linear = nullptr,
            Headroom headroom = Headroom::None, bool exact_emission = false, Probe* probe = nullptr,
            int chart_channel = -1, bool hardware_srgb = false, bool preserve_detail = false) {
    Result out;
    Program p = source;
    if (!p.complete() || (p.color < 0 && p.alpha < 0)) return out;
    // The vertex-lit shader multiplies encoded texture colour. Keep linear
    // tint out of that path, even when the graph reduces to a single colour.
    if (vertex_lit || p.glow >= 0) factor=scalar(1);
    const int channels = coordinate_count(mesh);
    // With one coordinate all layers lie on it, and a sum of two channels is a multiple of it.
    if (channels == 1) for (auto& n : p.code) if (n.op == Op::Coord) n.a = 0;
    unsigned used = streams(p,channels);
    if (used & view_input) return out;
    const bool vertex = used & vertex_input;
    if (vertex && (!mesh || p.emitter || mesh->vertex_colors.size()!=mesh->vertices.size())) return out;
    bool mixed = vertex || (used & (used-1)) != 0;
    for (int i=0;i<4;++i) if (used & (1u<<i)) out.uv.channel = i;
    std::vector<Vec> colors;
    std::vector<Streams> table;
    int side = limit;  // of a picture in a chart
    std::vector<std::vector<Streams>> sheets;  // the chart of each sheet of a mesh whose sheets lie on each other
    // A second pass on the same vertices can require the chart of the first pass,
    // even if its own graph only reads one of the source UV channels.
    if (chart_channel >= 0) {
        if (!mesh || chart_channel >= channels || chart_channel >= 4) return out;
        table = chart(*mesh,first,count,chart_channel,limit,limit,vertex ? &colors : nullptr);
        if (table.empty()) return out;
        out.uv.channel = chart_channel;
        mixed = true;
    } else if (mixed && mesh && mesh->lightmap_channel >= 0 && mesh->lightmap_channel < 4 &&
        unsigned(mesh->lightmap_channel) < mesh->num_tex_coords && limit >= 4 && !(limit&(limit-1))) {
        out.uv.channel = mesh->lightmap_channel;
        // A promotion can put a texel centre where two UV islands overlap.
        // Keep the largest unambiguous chart before averaging a layer.
        for (;;) {
            table = chart(*mesh,first,count,out.uv.channel,side,side,vertex ? &colors : nullptr);
            if (!table.empty() || vertex || (side != 512 && side != 256)) break;
            side /= 2;
        }
    }
    if (mixed && table.empty() && vertex) return out;
    std::vector<ads::Plane> sources;
    int w=4,h=4;
    for (auto* tex : p.textures) {
        // A film and its overlays bake into a single stream. Keep their
        // existing transfer function separate from static PC texture samples.
        sources.emplace_back(load(tex), p.film ? ads::Plane::Source::Movie : ads::Plane::Source::Pc);
        w=std::max(w,sources.back().w);
        h=std::max(h,sources.back().h);
    }
    // A repeating detail layer needs its own UV when the lightmap would
    // compress many repeats into a single page.
    if (preserve_detail && !table.empty() && !vertex && chart_channel < 0 && p.alpha < 0) {
        const int detail = detail_channel(p,*mesh,first,count,channels,preserve_detail ? &sources : nullptr,w,h);
        if (detail >= 0 && detail != out.uv.channel) {
            // Keep a valid chart if the other layer is not affine and
            // therefore cannot be sampled independently.
            const auto reduced = flatten(p,sources,[&](const Lines& l) {
                return l[0].channel >= 0 && stream(l[0].channel,channels) != detail;
            });
            const auto remaining = streams(reduced,channels);
            if (!(remaining & (remaining-1))) table.clear();
        }
    }
    if (!table.empty() && chart_channel < 0 && !vertex && !vertex_lit && p.alpha < 0) {
        const int larger = colour_mask_side(p, *mesh, first, count, side, sources);
        if (larger > side) {
            auto detail = chart(*mesh,first,count,out.uv.channel,larger,larger,nullptr,
                                {0,0},{1,1},false,false,true);
            if (!detail.empty()) {
                table = std::move(detail);
                side = larger;
            }
        }
    }
    if (!table.empty() && side < limit) out.chart_request = limit;
    if (mixed && table.empty() && p.alpha < 0 && p.glow < 0) {
        auto simple = fold_solid_samples(p,sources);
        const auto remaining = streams(simple,channels);
        if (remaining && !(remaining & (remaining-1))) {
            p = std::move(simple);
            used = remaining;
            mixed = false;
            for (int i=0;i<4;++i) if (used & (1u<<i)) out.uv.channel = i;
        }
    }
    if (mixed && table.empty()) {
        const int keep = detail_channel(p,*mesh,first,count,channels,preserve_detail ? &sources : nullptr,w,h);
        if (keep < 0) {
            // The coverage needs more than one UV: a sheet of water has its outline on one and its pattern on another. A mesh
            // of several sheets lays each over the whole chart. They share the outline, and take the pattern of the first.
            const unsigned covered = mesh && p.alpha >= 0 ? p.code[p.alpha].streams & 15 : 0;
            side = std::min(256,limit*2);
            for (int k=0; k<4 && table.empty(); ++k)
                if (covered & (1u<<k)) {
                    table = chart(*mesh,first,count,k,side,side,nullptr,{0,0},{1,1},false,true);
                    out.uv.channel = k;
                }
            if (table.empty()) return out;
            for (const auto& piece : pieces(*mesh,first,count)) {
                sheets.push_back(chart(piece,0,unsigned(piece.indices.size()),out.uv.channel,side,side,nullptr,{0,0},{1,1},false,true));
                if (sheets.back().empty()) sheets.pop_back();
            }
            out.averaged = "sheets-of-one-chart";
        } else {
            p = flatten(p,sources,[&](const Lines& l) {
                return l[0].channel >= 0 && stream(l[0].channel,channels) != keep;
            }, preserve_detail ? mesh : nullptr,first,count);
            used = streams(p,channels);
            if (used & (used-1)) return out;
            mixed = false;
            out.averaged = "second-UV";
            out.uv.channel = keep;
        }
    }
    // A pattern that fades with distance is fine and repeats often. Its opacity sets the repeat of the
    // image, and a stain over many repeats keeps its mean.
    if (p.fades && !mixed && p.alpha >= 0) {
        auto opacity = p;
        opacity.color = opacity.glow = -1;
        const auto used_by = reads(opacity);
        float u = 0, v = 0;
        for (size_t i=0;i<p.code.size();++i)
            if (p.code[i].op == Op::Sample && used_by.bits[i])
                if (const auto l = lines(p,p.code[i].a)) u=std::max(u,std::abs((*l)[0].u)), v=std::max(v,std::abs((*l)[1].v));
        bool slow = false;
        auto q = flatten(p,sources,[&](const Lines& l) {
            const bool drop = std::abs(l[0].u) < u/4 && std::abs(l[1].v) < v/4;
            slow |= drop;
            return drop;
        });
        if (slow) { p = std::move(q); out.averaged = "slow-layer"; }
    }
    // A layer that is slow both ways needs an image up to 64 times larger, and the bricks or grain
    // under it lose their texels. It is a soft stain: keep its mean, unless it is all there is.
    if (const auto whole = mixed || p.alpha >= 0 ? std::nullopt : period(p,sources);
        whole && doublings(whole->rate[0])+doublings(whole->rate[1]) > 3) {
        auto slow = [](const Lines& l) {
            const float u = std::abs(l[0].u), v = std::abs(l[1].v);
            return u > 0 && u < 1 && v > 0 && v < 1;
        };
        const auto used_by = reads(p);
        bool detail = false;
        for (size_t i=0;i<p.code.size();++i)
            if (p.code[i].op == Op::Sample && used_by.bits[i])
                if (const auto l = lines(p,p.code[i].a)) detail |= !slow(*l);
        if (detail) {
            p = flatten(p,sources,slow);
            if (!out.averaged) out.averaged = "slow-layer";
        }
    }
    // Preserve native tiling for a common coordinate, including non-unit
    // and anisotropic scales. Different layers are evaluated independently.
    UV scale{};
    bool simple=true, seen_coord=false, clamped_u=false, clamped_v=false;
    auto coord = [&](int id) { return id>=0 && p.code[id].op==Op::Coord; };
    for (const auto& n : p.code)
        if (n.op == Op::Coord && (!std::isfinite(n.value[0]) || !std::isfinite(n.value[1]))) return {};
    const auto live = reads(p);
    for (size_t i=0;i<p.code.size();++i) {
        // A layer that no output reads has no say in how the image repeats.
        const auto& n = p.code[i];
        if (!live.node[i]) continue;
        if (n.op == Op::Sample) {
            clamped_u |= n.clamp_u;
            clamped_v |= n.clamp_v;
            if (!coord(n.a)) { simple=false; continue; }
            const auto& c = p.code[n.a].value;
            const UV s{c[0],c[1]};
            if (c[2] || c[3] || (seen_coord && scale!=s)) simple=false;
            scale=s;
            seen_coord=true;
        }
    }
    if (live.coordinate) simple=false;
    if ((clamped_u && scale[0] != 1.f) || (clamped_v && scale[1] != 1.f)) simple=false;
    if (simple && seen_coord && !mixed && scale[0] && scale[1]) {
        out.uv.u=scale[0]; out.uv.v=scale[1];
    }
    const auto shared = mixed || simple ? std::nullopt : period(p,sources);
    if (shared) p = shared->program;
    if (shared) {
        // The same texels per repeat as a plain bake, within the largest page.
        auto grow = [](int size, float rate) {
            return std::max(size,std::min(1024,size << doublings(rate)));
        };
        out.uv.u=shared->rate[0]; out.uv.v=shared->rate[1];
        w=grow(w,out.uv.u); h=grow(h,out.uv.v);
    }
    if (mixed || (used && sources.empty())) w=h=side;
    if (w<4 || h<4 || (w&(w-1)) || (h&(h-1)) ||
        w > std::numeric_limits<int>::max()/3/h) return out;
    const bool pack = p.alpha >= 0 && (p.masked || p.code[p.alpha].streams);
    std::vector<Vec> reg;
    std::vector<float> rgb(w*h*3), alpha(pack ? w*h : 0), glow(p.glow >= 0 ? w*h*3 : 0);
    if (p.glow >= 0 && !preserve_detail) headroom=Headroom::None;
    // A linear, non-runner material has a floating-point base tint as well
    // as the gain byte. Keep its full range until we know the actual peak.
    const bool linear_tint = preserve_detail && headroom == Headroom::Linear && !vertex_lit && p.glow < 0 && used;
    const float over = linear_tint ? std::numeric_limits<float>::max() :
                       headroom == Headroom::None ? 1.f : headroom_scale(2.55f,headroom);  // the most that the gain of a material holds
    if (probe) {
        *probe = {p,sources,{},{}};
        for (int j=0;j<Probe::side*Probe::side;++j) {
            const int x=(2*(j%Probe::side)+1)*w/(2*Probe::side), y=(2*(j/Probe::side)+1)*h/(2*Probe::side);
            Streams uv;
            if (mixed) uv=table[y*w+x];
            else uv.fill({(x+.5f)/w/out.uv.u,(y+.5f)/h/out.uv.v});
            probe->places.push_back(uv);
            probe->vertex.push_back(vertex ? colors[y*w+x] : scalar(1));
        }
    }
    if (linear) linear->resize(rgb.size());  // the colour before the factor, the limit at one and BC1
    for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
        int i=y*w+x;
        Streams uv;
        if (mixed) uv=table[i];
        else uv.fill({(x+.5f)/w/out.uv.u,(y+.5f)/h/out.uv.v});
        if (!p.evaluate(uv,sources,reg,-1,vertex ? colors[i] : scalar(1))) return {};
        auto color=p.color>=0 ? reg[p.color] : scalar(1);
        float most=0;
        for (int k=0;k<3;++k) {
            if (!std::isfinite(color[k])) return {};
            out.solid[k]=std::max(0.f,color[k]);
            out.peak[k]=std::max(out.peak[k],color[k]);
            if (linear) (*linear)[i*3+k]=out.solid[k];
            // Preserve a separable uniform multiplier in the renderer's
            // linear tint, so values above one survive BC1 quantization.
            rgb[i*3+k]=factor[k] > 0 ? std::clamp(color[k]/factor[k],0.f,over) : 0.f;
            if (factor[k] > 0) most=std::max(most,color[k]/factor[k]);
            if (p.glow >= 0) {
                const float e=reg[p.glow][k];
                if (!std::isfinite(e)) return {};
                glow[i*3+k]=std::max(0.f,e);
            }
        }
        if (!linear_tint && most > over*1.02f) out.over+=1.f/(w*h);
        if (p.alpha >= 0) {
            float a=reg[p.alpha][0];
            if (!std::isfinite(a)) return {};
            a=std::clamp(a,0.f,1.f);
            if (!sheets.empty()) {
                // Together the sheets must cover what they cover with a picture each: the mean of all of them, at all moments,
                // under the mean angle of what the eye sees of a surface (the mean cosine over its visible area is pi/4).
                a=0;
                for (const auto& sheet : sheets)
                    for (size_t m=0;m<=p.moments.size();++m) {
                        const auto& q = m ? p.moments[m-1] : p;
                        if (!q.evaluate(sheet[i],sources,reg,.785398f) || !std::isfinite(reg[q.alpha][0])) return {};
                        a+=std::clamp(reg[q.alpha][0],0.f,1.f);
                    }
                a/=float(sheets.size()*(p.moments.size()+1));
            }
            if (p.masked && p.clip>0 && p.clip<1)
                a=cutout_alpha(a,p.clip);
            if (pack) alpha[i]=a;
            else out.opacity=a;
        }
    }
    if (p.glow >= 0) {
        out.emission=fit_emission(rgb,glow,shaded,least_emission,light,exact_emission);
        std::copy_n(rgb.begin(),3,out.solid.begin());
        if (headroom == Headroom::None) for (auto& c : rgb) c=std::min(c,1.f);
    }
    if (headroom != Headroom::None) {
        if (linear_tint) {
            const float peak = *std::max_element(rgb.begin(),rgb.end());
            if (peak > 2.55f) {
                out.tint = peak;
                for (auto& c : rgb) c /= peak;
            }
        }
        out.gain=headroom_gain(rgb,headroom);
        if (out.gain > 1) for (auto& c : rgb) c=under_gain(c,out.gain,headroom);
    }
    if (used || pack || vertex_lit) {
        out.image=encode_linear_bc1("Graph",std::move(rgb),w,h,
                                    hardware_srgb ? linear_to_srgb : vita::xbox_linear_to_gamma);
        if (pack) pack_alpha(out.image,std::move(alpha));
    }
    out.valid=true;
    return out;
}

// The length in the world of one unit of a UV channel, on the middle triangle.
inline float uv_length(const RenderMesh& mesh, unsigned first, unsigned count, int channel) {
    std::vector<float> all;
    for (unsigned j=first;j+2<first+count;j+=3) {
        const auto *t = &mesh.indices.at(j);
        const auto& a=mesh.vertices.at(t[0]).pos;
        const auto& b=mesh.vertices.at(t[1]).pos;
        const auto& c=mesh.vertices.at(t[2]).pos;
        const float e[3]={b.x-a.x,b.y-a.y,b.z-a.z}, f[3]={c.x-a.x,c.y-a.y,c.z-a.z};
        const float area=std::hypot(e[1]*f[2]-e[2]*f[1],e[2]*f[0]-e[0]*f[2],e[0]*f[1]-e[1]*f[0]);
        const auto p=mesh.uv(t[0],channel), q=mesh.uv(t[1],channel), r=mesh.uv(t[2],channel);
        const float uv=std::abs((q[0]-p[0])*(r[1]-p[1])-(r[0]-p[0])*(q[1]-p[1]));
        if (uv > 0) all.push_back(std::sqrt(area/uv));
    }
    if (all.empty()) return 0;
    std::nth_element(all.begin(),all.begin()+all.size()/2,all.end());
    return all[all.size()/2];
}

// The screen of the console is 960 pixels wide, for 90 degrees.
constexpr float kPixelAtOneUnit = 2.f/960;

// The PC changes a pattern with the distance to the eye. The console picks a mip by that same distance, so
// each mip takes the look that the PC has where its texels are as large as the pixels. `again` bakes a program
// like `out` was baked, and `length` is that of one turn of the image.
template<class Again>
void fade_mips(Object* material, MaterialBlend blend, float length, Result& out, Again again) {
    if (!out.valid || out.image.mips.empty() || !(length > 0)) return;
    // Rounded to a power of two, so that surfaces with nearly the same length share one image.
    const float texel = std::exp2(std::round(std::log2(length)))/out.image.mips[0].width;
    for (size_t i=1;i<out.image.mips.size();++i) {
        Settings settings;
        settings.depth = std::ldexp(texel,int(i))/kPixelAtOneUnit;
        const Result r = again(Compiler(material,settings).compile(blend));
        if (!r.valid || r.uv.u != out.uv.u || r.uv.v != out.uv.v || r.image.format != out.image.format ||
            r.image.mips.size() != out.image.mips.size()) throw std::runtime_error("a fade changes its image");
        out.image.mips[i] = r.image.mips[i];
    }
}

// Both scene cookers evaluate the same program at the UV density of this section.
template<class Load>
Result bake_section(const MaterialInfo& info, const Program& p, Load load, int cap,
                    const RenderMesh* mesh, unsigned first, unsigned count, Vec factor, bool encoded,
                    bool shaded, Headroom headroom, float least_emission = 0, float surface_light = .5f,
                    bool hardware_srgb = false, bool preserve_detail = false) {
    const auto run = [&](const graph::Program& program) {
        return graph::bake(program,[&](Object* tex) { return load(tex,cap); },
                           cap,mesh,first,count,factor,encoded,shaded,
                           least_emission,surface_light,nullptr,headroom,p.film != nullptr,nullptr,-1,hardware_srgb,preserve_detail);
    };
    auto out = run(p);
    if (p.fades && mesh && out.valid)
        graph::fade_mips(info.material,info.blend,graph::uv_length(*mesh,first,count,out.uv.channel)/out.uv.u,out,run);
    return out;
}

inline bool direct_runner(const MaterialInfo& info, const Program& p, const RenderMesh* mesh) {
    // The runner path already draws a plain texture, or a grey times it.
    if (info.has_loi_strength && p.color >= 0 && p.glow < 0) {
        const auto old = graph::coordinates(info,mesh);
        auto plain = [&](int id) {
            if (p.code[id].op == graph::Op::Mask && p.code[id].b == 7) id = p.code[id].a;
            const auto& n = p.code[id];
            if (n.op != graph::Op::Sample || p.textures[n.b] != info.texture) return false;
            const auto& uv = p.code[n.a];
            return uv.op == graph::Op::Coord && (mesh ? uv.a : 0) == old.channel && uv.value[0] == old.u && uv.value[1] == old.v;
        };
        const auto& root = p.code[p.color];
        if (plain(p.color)) return true;
        if (root.op == graph::Op::Multiply && me_runner_lighting(info).gain != 1.f &&
            (plain(root.a) || plain(root.b))) return true;
    }
    return false;
}

inline bool same_sample(const MaterialInfo& info, const Program& p, const RenderMesh* mesh, int id) {
    const unsigned channels = graph::coordinate_count(mesh);
    const auto old = graph::coordinates(info,mesh);
    if (p.code[id].op == graph::Op::Mask && p.code[id].b == 7) id = p.code[id].a;
    const auto& n = p.code[id];
    if (n.op != graph::Op::Sample || p.textures[n.b] != info.texture) return false;
    const auto& uv = p.code[n.a];
    return uv.op == graph::Op::Coord && unsigned(old.channel) < channels &&
           old.channel == graph::stream(uv.a,channels) &&
           old.u == uv.value[0] && old.v == uv.value[1];
}

inline void describe_image(vita::SceneMaterial& mat, const Result& out, std::string& rule) {
    char light[48];
    if (out.gain > 1) {
        mat.flags = (mat.flags & ~0xff0000u) | uint32_t(out.gain*100+.5f)<<16;
        std::snprintf(light,sizeof light," gain=%.2f",out.gain);
        rule += light;
    }
    if (out.over > 0) {
        std::snprintf(light,sizeof light," over-one=%.3f",out.over);
        rule += light;
    }
    const bool bc3 = out.image.format == TextureFormat::DXT5;
    rule += bc3 ? " BC3" : " BC1";
}

} // namespace amr::me::graph
