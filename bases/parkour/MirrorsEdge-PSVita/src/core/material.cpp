// Material resolution. See material.h for the rule and docs/SCENE.md for the
// measured share on the first level.
#include "core/material.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <set>
#include <string>
#include <unordered_set>
#include <vector>

#include "core/names.h"
#include "core/linker.h"
#include "core/props.h"
#include "core/texture.h"

namespace amr {
namespace {

bool class_named(const Object* o, const char* name) {
    if (!o || !o->cls) return false;
    const Name want = names().make(name);
    for (const Class* c = o->cls; c; c = c->super_class())
        if (c->name == want) return true;
    return false;
}

Property* find_prop(Object* o, const char* name) {
    if (!o || !o->cls) return nullptr;
    return o->cls->find_prop(names().make(name));
}

bool has_prop(Object* o, const char* name) { return find_prop(o, name) != nullptr; }

bool get_bool(Object* o, const char* name, bool def) {
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Bool || !o->props) return def;
    return bool_get(p, o->props + p->offset);
}

int get_byte(Object* o, const char* name, int def) {
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Byte || !o->props || p->size() < 1) return def;
    return int(o->props[p->offset]);
}

Object* get_object(Object* o, const char* name) {
    Property* p = find_prop(o, name);
    if (!p || p->pk != PropKind::Object || !o->props) return nullptr;
    Object* v = nullptr;
    std::memcpy(&v, o->props + p->offset, sizeof v);
    return v;
}

std::string name_of(const Name& n) { return names().str(n); }

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s;
}

bool diffuse_name(const std::string& name) {
    const std::string low = lower(name);
    const bool diffuse = low.find("diffuse") != std::string::npos ||
                         low.find("basecolor") != std::string::npos ||
                         low.find("albedo") != std::string::npos;
    const bool other = low.find("normal") != std::string::npos ||
                       low.find("specular") != std::string::npos ||
                       low.find("mask") != std::string::npos;
    return diffuse && !other;
}

bool skip_texture_name(const std::string& name) {
    const std::string low = lower(name);
    static const char* const kSkip[] = {"normal", "specular", "mask", "opacity", "emissive",
                                        "tint",   "height",   "cube", "falloff",  "detail"};
    for (const char* s : kSkip)
        if (low.find(s) != std::string::npos) return true;
    return false;
}

bool pc_non_color(const std::string& name) {
    const auto at = name.rfind('_');
    if (at == std::string::npos) return false;
    const auto suffix = lower(name.substr(at + 1));
    return suffix == "n" || suffix == "s" || suffix == "m";
}

// Ranks a diffuse candidate: an exact "DiffuseMap" beats "TilingDiffuseMap".
int diffuse_rank(const std::string& name) {
    const std::string low = lower(name);
    if (low == "diffusemap" || low == "diffuse") return 4;
    if (low.find("diffuse") == 0) return 3;
    if (low.find("diffuse") != std::string::npos) return 2;
    if (low.find("basecolor") != std::string::npos) return 1;
    return 0;
}

Object* texture_of_expression(Object* expression) {
    if (!expression) return nullptr;
    if (has_prop(expression, "Texture")) return get_object(expression, "Texture");
    return nullptr;
}

bool texture_is_2d(const Object* texture) {
    if (!texture) return false;
    if (class_named(texture, "TextureCube")) return false;
    if (class_named(texture, "LightMapTexture2D")) return false;
    return class_named(texture, "Texture2D");
}

std::string expression_parameter(Object* expression) {
    Property* p = find_prop(expression, "ParameterName");
    if (!p || p->pk != PropKind::Name || !expression->props) return std::string();
    Name n;
    std::memcpy(&n, expression->props + p->offset, sizeof n);
    return name_of(n);
}

struct Candidate {
    Object* texture = nullptr;
    Object* sample = nullptr;
    std::string parameter;
    std::string class_name;
};

std::vector<Candidate> material_candidates(Object* material) {
    std::vector<Candidate> out;
    Property* expr = find_prop(material, "Expressions");
    if (!expr || expr->pk != PropKind::Array || !material->props) return out;
    ScriptArray* a = reinterpret_cast<ScriptArray*>(material->props + expr->offset);
    if (!a || !a->data || a->num <= 0) return out;
    Object* const* items = reinterpret_cast<Object* const*>(a->data);
    for (int32_t i = 0; i < a->num; ++i) {
        Object* e = items[i];
        if (!e) continue;
        const bool sample = class_named(e, "MaterialExpressionTextureSampleParameter2D") ||
                            class_named(e, "MaterialExpressionTextureSample");
        if (!sample) continue;
        Object* texture = texture_of_expression(e);
        if (!texture_is_2d(texture)) continue;
        Candidate c;
        c.texture = texture;
        c.sample = e;
        c.parameter = expression_parameter(e);
        c.class_name = e->cls ? name_of(e->cls->name) : std::string();
        out.push_back(c);
    }
    return out;
}

Object* parent_of(Object* material);

// PC Runner Vision is driven by the actor and named parameters, not the
// material's display name. The closest MIC's vector override wins.
void collect_loi(Object* material, MaterialInfo& info) {
    if (!material->props) return;
    const auto read_color = [&](const uint8_t* src, const Property* p) {
        if (info.has_loi_color || !p || p->pk != PropKind::Struct || p->elem_size < 12) return;
        float rgb[3];
        std::memcpy(rgb, src + p->offset, sizeof rgb);
        for (float c : rgb) if (!std::isfinite(c) || c < 0) return;
        std::memcpy(info.loi_color, rgb, sizeof rgb);
        info.has_loi_color = true;
    };
    auto* vp = find_prop(material, "VectorParameterValues");
    auto* inner = vp && vp->pk == PropKind::Array ? prop_inner(vp) : nullptr;
    auto* type = inner ? prop_struct_type(inner) : nullptr;
    if (type && inner->elem_size > 0) {
        const auto* name = type->find_prop(names().make("ParameterName"));
        const auto* color = type->find_prop(names().make("ParameterValue"));
        const auto& values = *reinterpret_cast<const ScriptArray*>(material->props + vp->offset);
        if (name && name->pk == PropKind::Name && values.data) {
            for (int i = 0; i < values.num; ++i) {
                const auto* row = static_cast<const uint8_t*>(values.data) + size_t(i) * inner->elem_size;
                Name n;
                std::memcpy(&n, row + name->offset, sizeof n);
                if (n == names().make("LOI_Color")) read_color(row, color);
            }
        }
    }
    const auto* ep = find_prop(material, "Expressions");
    if (!ep || ep->pk != PropKind::Array) return;
    const auto& expressions = *reinterpret_cast<const ScriptArray*>(material->props + ep->offset);
    for (int i = 0; expressions.data && i < expressions.num; ++i) {
        auto* e = static_cast<Object* const*>(expressions.data)[i];
        if (!e || !e->props) continue;
        const auto param = lower(expression_parameter(e));
        if (param == "loi_strength" && class_named(e, "MaterialExpressionScalarParameter"))
            info.has_loi_strength = true;
        if (param == "loi_color" && class_named(e, "MaterialExpressionVectorParameter"))
            read_color(e->props, find_prop(e, "DefaultValue"));
    }
}

// One scalar parameter value from an instance, walking the parent chain.
bool scalar_parameter(Object* material, const char* name, float* out) {
    const Name want = names().make(name);
    for (Object* m = material; m; ) {
        if (!m->props) break;
        Property* p = find_prop(m, "ScalarParameterValues");
        Property* inner = p ? prop_inner(p) : nullptr;
        Struct* ss = inner ? prop_struct_type(inner) : nullptr;
        const int32_t stride = inner ? prop_element_stride(inner) : 0;
        if (p && p->pk == PropKind::Array && ss && stride > 0) {
            ScriptArray* a = reinterpret_cast<ScriptArray*>(m->props + p->offset);
            Property* np = nullptr;
            Property* vp = nullptr;
            for (Property* q : ss->all_props) {
                if (q->name == names().make("ParameterName")) np = q;
                else if (q->name == names().make("ParameterValue")) vp = q;
            }
            if (a && a->data && np && vp) {
                for (int32_t i = 0; i < a->num; ++i) {
                    const uint8_t* e = static_cast<const uint8_t*>(a->data) +
                                       size_t(i) * size_t(stride);
                    Name n;
                    std::memcpy(&n, e + np->offset, sizeof n);
                    if (n == want) {
                        float v = 1.0f;
                        std::memcpy(&v, e + vp->offset, sizeof v);
                        if (std::isfinite(v) && v > 0.0f && v <= 4096.0f) {
                            *out = v;
                            return true;
                        }
                    }
                }
            }
        }
        m = parent_of(m);
    }
    return false;
}

// The cooked per-axis tiling for the coordinate set that supplied `parameter`.
void apply_uv_scale(Object* instance, const std::string& parameter, MaterialInfo* info) {
    const std::string low = lower(parameter);
    const bool tiling = low.find("tiling") != std::string::npos;
    float u = 1.0f, v = 1.0f;
    const char* name_u = tiling ? "TilingTexCoord" : "BasicTexCoord";
    const char* name_v = tiling ? "TilingTexCoordV" : "BasicTexCoordV";
    if (!scalar_parameter(instance, name_u, &u)) u = 1.0f;
    v = u;
    scalar_parameter(instance, name_v, &v);
    info->uv_scale[0] = u;
    info->uv_scale[1] = v;
}

// Looks for a specific named 2D texture parameter override on one material instance.
bool named_texture_parameter(Object* material, const std::string& want_param, Object** texture) {
    if (want_param.empty()) return false;
    Property* p = find_prop(material, "TextureParameterValues");
    if (!p || p->pk != PropKind::Array || !material->props) return false;
    Property* inner = prop_inner(p);
    Struct* ss = inner ? prop_struct_type(inner) : nullptr;
    const int32_t stride = inner ? prop_element_stride(inner) : 0;
    if (!ss || stride <= 0) return false;
    ScriptArray* a = reinterpret_cast<ScriptArray*>(material->props + p->offset);
    if (!a || !a->data || a->num <= 0) return false;
    Property* name_prop = nullptr;
    Property* value_prop = nullptr;
    for (Property* q : ss->all_props) {
        if (q->name == names().make("ParameterName")) name_prop = q;
        else if (q->name == names().make("ParameterValue")) value_prop = q;
    }
    if (!name_prop || !value_prop) return false;
    const Name want = names().make(want_param);
    for (int32_t i = 0; i < a->num; ++i) {
        const uint8_t* e = static_cast<const uint8_t*>(a->data) + size_t(i) * size_t(stride);
        Name n;
        std::memcpy(&n, e + name_prop->offset, sizeof n);
        if (n != want) continue;
        Object* tex = nullptr;
        std::memcpy(&tex, e + value_prop->offset, sizeof tex);
        if (!texture_is_2d(tex)) continue;
        *texture = tex;
        return true;
    }
    return false;
}

// Looks for a diffuse texture parameter on one material instance.
bool texture_parameter_value(Object* material, Object** texture, std::string* parameter) {
    Property* p = find_prop(material, "TextureParameterValues");
    if (!p || p->pk != PropKind::Array || !material->props) return false;
    Property* inner = prop_inner(p);
    Struct* ss = inner ? prop_struct_type(inner) : nullptr;
    const int32_t stride = inner ? prop_element_stride(inner) : 0;
    if (!ss || stride <= 0) return false;
    ScriptArray* a = reinterpret_cast<ScriptArray*>(material->props + p->offset);
    if (!a || !a->data || a->num <= 0) return false;
    Property* name_prop = nullptr;
    Property* value_prop = nullptr;
    for (Property* q : ss->all_props) {
        if (q->name == names().make("ParameterName")) name_prop = q;
        else if (q->name == names().make("ParameterValue")) value_prop = q;
    }
    if (!name_prop || !value_prop) return false;
    int best = -1;
    int best_rank = 0;
    Object* best_texture = nullptr;
    std::string best_name;
    for (int32_t i = 0; i < a->num; ++i) {
        const uint8_t* e = static_cast<const uint8_t*>(a->data) + size_t(i) * size_t(stride);
        Name n;
        std::memcpy(&n, e + name_prop->offset, sizeof n);
        const std::string pname = name_of(n);
        if (!diffuse_name(pname)) continue;
        Object* tex = nullptr;
        std::memcpy(&tex, e + value_prop->offset, sizeof tex);
        if (!texture_is_2d(tex)) continue;
        const int rank = diffuse_rank(pname);
        if (best < 0 || rank > best_rank) {
            best = i;
            best_rank = rank;
            best_texture = tex;
            best_name = pname;
        }
    }
    if (best < 0) return false;
    *texture = best_texture;
    *parameter = best_name;
    return true;
}

Object* parent_of(Object* material) { return get_object(material, "Parent"); }

template<class T>
T pc_value(Object* obj, const char* key, PropKind kind, T fallback) {
    const auto* p = find_prop(obj, key);
    if (!p || !obj->props || p->pk != kind || p->elem_size != int(sizeof(T))) return fallback;
    T result;
    std::memcpy(&result, obj->props + p->offset, sizeof result);
    return result;
}

// FExpressionInput in the 536/43 script package stores Mask/R/G/B/A as
// integers, not packed bool properties. A scalar pin takes the first output.
Object* pc_input(Object* node, const char* port, int* channel = nullptr) {
    auto* p = find_prop(node, port);
    auto* type = p && p->pk == PropKind::Struct ? prop_struct_type(p) : nullptr;
    auto* ref = type ? type->find_prop(names().make("Expression")) : nullptr;
    if (!ref || ref->pk != PropKind::Object || !node->props) return nullptr;
    const auto* data = node->props + p->offset;
    Object* expression = nullptr;
    std::memcpy(&expression, data + ref->offset, sizeof expression);
    if (channel) {
        auto bit = [&](const char* key) {
            const auto* field = type->find_prop(names().make(key));
            int value = 0;
            if (field && field->pk == PropKind::Int)
                std::memcpy(&value, data + field->offset, sizeof value);
            return value != 0;
        };
        *channel = !bit("Mask") || bit("MaskR") ? 0 : bit("MaskG") ? 1 : bit("MaskB") ? 2 : 3;
    }
    return expression;
}

std::optional<MaterialCoordinates> pc_sample_coordinates(Object* sample) {
    auto* uv = pc_input(sample, "Coordinates");
    if (!uv) return MaterialCoordinates{};
    if (!class_named(uv, "MaterialExpressionTextureCoordinate")) return std::nullopt;
    const int channel = pc_value(uv, "CoordinateIndex", PropKind::Int, 0);
    const float u = pc_value(uv, "UTiling", PropKind::Float, 1.f);
    const float v = pc_value(uv, "VTiling", PropKind::Float, 1.f);
    if (channel < 0 || channel > 2 || !std::isfinite(u) || !std::isfinite(v)) return std::nullopt;
    return MaterialCoordinates{channel, u, v};
}

bool pc_coordinates(Object* sample, MaterialInfo& info) {
    if (!pc_input(sample, "Coordinates")) return true;
    const auto uv = pc_sample_coordinates(sample);
    if (!uv) return false;
    info.uv_channel = uv->channel;
    info.uv_scale[0] = uv->u;
    info.uv_scale[1] = uv->v;
    return true;
}

// The same texture can feed normal, detail and colour expressions. Follow
// only the colour tree, stop at texture inputs and require all uses of the
// chosen diffuse to agree. Preserve the existing fallback for complex UVs.
std::optional<MaterialCoordinates> pc_diffuse_coordinates(Object* base, Object* texture) {
    std::vector<Object*> stack{pc_input(base, "DiffuseColor")};
    std::unordered_set<Object*> seen;
    std::optional<MaterialCoordinates> result;
    while (!stack.empty()) {
        auto* node = stack.back();
        stack.pop_back();
        if (!node || !node->cls || !node->props || !seen.insert(node).second) continue;
        if (class_named(node, "MaterialExpressionTextureSample")) {
            if (texture_of_expression(node) != texture) continue;
            const auto uv = pc_sample_coordinates(node);
            if (!uv || (result && (uv->channel != result->channel ||
                                    uv->u != result->u || uv->v != result->v))) return std::nullopt;
            result = uv;
            continue;
        }
        for (auto* p : node->cls->all_props) {
            if (p->pk != PropKind::Struct) continue;
            auto* type = prop_struct_type(p);
            auto* ref = type ? type->find_prop(names().make("Expression")) : nullptr;
            if (!ref || ref->pk != PropKind::Object) continue;
            for (int32_t i = 0; i < p->array_dim; ++i) {
                Object* child = nullptr;
                std::memcpy(&child, node->props + p->offset + i * prop_element_stride(p) + ref->offset, sizeof child);
                if (child) stack.push_back(child);
            }
        }
    }
    return result;
}

void pc_cutout(Object* material, MaterialInfo& info) {
    if (!info.texture) return;
    int channel = 0;
    if (info.blend == MaterialBlend::Masked) {
        auto* sample = pc_input(material, "OpacityMask", &channel);
        auto* mask = texture_of_expression(sample);
        if (!texture_is_2d(mask) || !pc_coordinates(sample, info)) return;
        info.opacity_texture = mask;
        info.opacity_channel = channel;
        info.opacity_clip = pc_value(material, "OpacityMaskClipValue", PropKind::Float, .5f);
        return;
    }
    if (info.blend != MaterialBlend::Translucent) return;
    // The wire mesh is NOT BLEND_Masked on PC. Its paired colour/opacity
    // lerps share two UVs and one depth fade. Use the near pair for the
    // static GXM cutout; never promote ordinary glass or a single alpha fade.
    auto* opacity = pc_input(material, "Opacity");
    auto* color = pc_input(pc_input(material, "DiffuseColor"), "B");
    if (!class_named(opacity, "MaterialExpressionLinearInterpolate") ||
        !class_named(color, "MaterialExpressionLinearInterpolate") ||
        !pc_input(opacity, "Alpha") || pc_input(opacity, "Alpha") != pc_input(color, "Alpha")) return;
    int far_channel = 0;
    auto* near = pc_input(opacity, "A", &channel);
    auto* far = pc_input(opacity, "B", &far_channel);
    auto* mask = texture_of_expression(near);
    if (!texture_is_2d(mask) || mask == info.texture || mask != texture_of_expression(far) ||
        channel != far_channel) return;
    for (auto* port : {"A", "B"}) {
        auto* diffuse = pc_input(color, port);
        if (texture_of_expression(diffuse) != info.texture ||
            pc_input(diffuse, "Coordinates") != pc_input(pc_input(opacity, port), "Coordinates")) return;
    }
    if (!pc_coordinates(near, info)) return;
    info.opacity_texture = mask;
    info.opacity_channel = channel;
    info.blend = MaterialBlend::Masked;
    info.two_sided = true;
    info.rule = "paired opacity/diffuse lerps (near cutout)";
}

std::string normalized_name(const std::string& s) {
    std::string r;
    for (char c : lower(s))
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) r.push_back(c);
    return r;
}

// Last-resort diffuse texture for a Material with no expression graph: the
// cooked package still carries the intended diffuse as <stem>_DM. The suffix
// test keeps normal/specular maps out.
Object* fallback_texture(Linker& lk, Object* material) {
    if (!material || !material->package) return nullptr;
    std::string stem = names().str(material->name);
    const std::string low = lower(stem);
    const size_t mat = low.find("_mat");
    const size_t inst = low.find("_inst");
    size_t cut = std::string::npos;
    if (mat != std::string::npos) cut = mat;
    if (inst != std::string::npos) cut = std::min(cut, inst);
    if (cut != std::string::npos) stem = stem.substr(0, cut);
    const std::string want = normalized_name(stem);
    if (want.size() < 5) return nullptr;
    const Package& pkg = *material->package;
    std::string best;
    for (size_t i = 0; i < pkg.exports().size(); ++i) {
        if (pkg.class_name_of_export(i) != "Texture2D") continue;
        const std::string name = names().str(pkg.exports()[i].name);
        const std::string n = normalized_name(name);
        if (n.size() <= want.size()) continue;
        if (n.compare(0, want.size(), want) != 0) continue;
        const bool diffuse = n.size() >= 2 && (n.compare(n.size() - 2, 2, "dm") == 0 ||
                                                (n.size() >= 3 &&
                                                 n.compare(n.size() - 3, 3, "dma") == 0));
        if (!diffuse) continue;
        if (n.find("normal") != std::string::npos || n.find("specular") != std::string::npos)
            continue;
        if (best.empty() || name.size() < best.size()) best = name;
    }
    if (best.empty()) return nullptr;
    // The same texture name can exist in several packages (Terrain.Textures,
    // KidsDrawings, ...); the material wants the export in its own package.
    const Name wanted = names().make(best);
    for (Object* o : lk.objects()) {
        if (!o || o->package != material->package) continue;
        if (o->name != wanted || !class_named(o, "Texture2D")) continue;
        return o;
    }
    return nullptr;
}

void inherit_flags(Object* material, MaterialInfo* info) {
    if (!material) return;
    if (get_bool(material, "TwoSided", false)) info->two_sided = true;
    const int blend = get_byte(material, "BlendMode", 0);
    if (blend == 1 || get_bool(material, "bIsMasked", false)) {
        if (info->blend == MaterialBlend::Opaque) info->blend = MaterialBlend::Masked;
    } else if (blend == 2 || blend == 6) {
        if (info->blend == MaterialBlend::Opaque || info->blend == MaterialBlend::Masked)
            info->blend = MaterialBlend::Translucent;
    } else if (blend == 3) {
        // Additive wins over a translucent parent; the light shafts use it.
        if (info->blend != MaterialBlend::Modulate) info->blend = MaterialBlend::Additive;
    } else if (blend == 4) {
        info->blend = MaterialBlend::Modulate;
    } else if (blend == 5) {
        // BLEND_SoftMasked: masked geometry with a soft cutout.
        if (info->blend == MaterialBlend::Opaque) info->blend = MaterialBlend::Masked;
    }
}

bool is_material_class(const Object* o) {
    return class_named(o, "Material") || class_named(o, "MaterialInstanceConstant") ||
           class_named(o, "MaterialInstance");
}

}  // namespace

const char* material_blend_name(MaterialBlend b) {
    switch (b) {
    case MaterialBlend::Opaque: return "opaque";
    case MaterialBlend::Masked: return "masked";
    case MaterialBlend::Translucent: return "translucent";
    case MaterialBlend::Additive: return "additive";
    case MaterialBlend::Modulate: return "modulate";
    }
    return "opaque";
}

bool is_level_texture(const Object* texture) {
    return texture && texture->package && texture->export_index >= 0 &&
           class_named(texture, "Texture2D") && !class_named(texture, "LightMapTexture2D");
}

bool is_material_object(const Object* object) { return is_material_class(object); }

std::optional<float> me_constant_opacity(Object* material) {
    for (int depth = 0; material && depth < 16; ++depth, material = parent_of(material)) {
        if (!class_named(material, "Material")) continue;
        if (get_byte(material, "BlendMode", 0) != int(MaterialBlend::Translucent)) break;
        auto* literal = pc_input(material, "Opacity");
        if (!class_named(literal, "MaterialExpressionConstant")) break;
        // Zero is a valid inherited CDO value. A missing field must never
        // turn an unresolved material into an invisible one.
        const float value = pc_value(literal, "R", PropKind::Float, NAN);
        if (std::isfinite(value)) return std::clamp(value, 0.f, 1.f);
        break;
    }
    return std::nullopt;
}

MeRunnerLighting me_runner_lighting(const MaterialInfo& info) {
    MeRunnerLighting light;
    if (!info.has_loi_strength || !info.has_loi_color) return light;
    auto* material = info.material;
    for (int i = 0; material && i < 16 && !class_named(material, "Material"); ++i)
        material = parent_of(material);
    auto* diffuse = pc_input(material, "DiffuseColor");
    if (!diffuse) return light;
    auto strength = [](Object* node) {
        return class_named(node, "MaterialExpressionScalarParameter") &&
               lower(expression_parameter(node)) == "loi_strength";
    };
    // Match D * LOI_Strength * constant in any order. Keep the actual
    // DiffuseColor pin as a leaf, including when D is also a product.
    auto emission = [&](auto&& visit, Object* n, int depth) -> unsigned {
        if (!n || depth > 2) return 0;
        if (n == diffuse) return 1;
        if (strength(n)) return 2;
        if (class_named(n, "MaterialExpressionConstant")) {
            light.emission = pc_value(n, "R", PropKind::Float, 0.f);
            return 4;
        }
        if (!class_named(n, "MaterialExpressionMultiply")) return 0;
        const auto a = visit(visit, pc_input(n, "A"), depth + 1);
        const auto b = visit(visit, pc_input(n, "B"), depth + 1);
        return a && b && !(a & b) ? a | b : 0;
    };
    if (emission(emission, pc_input(material, "EmissiveColor"), 0) != 7)
        light.emission = 0.f;

    // D = lerp(A, A * LOI_Color, LOI_Strength). For complex A the colour
    // approximation stays at unit gain. A simple scalar times the selected
    // texture can be folded into uTint before both lighting terms.
    auto* a = pc_input(diffuse, "A");
    auto* b = pc_input(diffuse, "B");
    if (!class_named(diffuse, "MaterialExpressionLinearInterpolate") ||
        !strength(pc_input(diffuse, "Alpha")) || !class_named(b, "MaterialExpressionMultiply") ||
        !class_named(a, "MaterialExpressionMultiply")) return light;
    auto* color = pc_input(b, "A");
    auto* base = pc_input(b, "B");
    if (color == a) std::swap(color, base);
    if (base != a || !class_named(color, "MaterialExpressionVectorParameter") ||
        lower(expression_parameter(color)) != "loi_color") return light;
    auto* scalar = pc_input(a, "A");
    auto* sample = pc_input(a, "B");
    if (class_named(sample, "MaterialExpressionConstant")) std::swap(scalar, sample);
    if (class_named(scalar, "MaterialExpressionConstant") && info.texture &&
        texture_of_expression(sample) == info.texture)
        light.gain = pc_value(scalar, "R", PropKind::Float, 1.f);
    return light;
}

MeLoiGlow me_loi_glow(const MaterialInfo& info) {
    if (!info.has_loi_strength || !info.texture) return {};
    auto* material = info.material;
    for (int i = 0; material && i < 16 && !class_named(material, "Material"); ++i)
        material = parent_of(material);
    // A sum of products of one sample, constants and the strength once. Anything else is not this light.
    struct Term {
        int strengths = 0;
        Object* sample = nullptr;
        float colour[3] = {1, 1, 1};
    };
    const auto read = [](auto&& self, Object* n, int depth) -> std::optional<Term> {
        if (!n || depth > 12) return std::nullopt;
        Term t;
        if (class_named(n, "MaterialExpressionConstant")) {
            std::fill_n(t.colour, 3, pc_value(n, "R", PropKind::Float, 0.f));
            return t;
        }
        if (class_named(n, "MaterialExpressionConstant3Vector")) {
            const char* const channel[] = {"R", "G", "B"};
            for (int k = 0; k < 3; ++k) t.colour[k] = pc_value(n, channel[k], PropKind::Float, 0.f);
            return t;
        }
        if (class_named(n, "MaterialExpressionScalarParameter") && lower(expression_parameter(n)) == "loi_strength") {
            t.strengths = 1;
            return t;
        }
        if (class_named(n, "MaterialExpressionConstantClamp")) {
            // The strength is between 0 and 1 already.
            if (pc_value(n, "Min", PropKind::Float, 0.f) != 0.f || pc_value(n, "Max", PropKind::Float, 1.f) != 1.f)
                return std::nullopt;
            const auto in = self(self, pc_input(n, "Input"), depth + 1);
            return in && in->strengths == 1 && !in->sample ? in : std::nullopt;
        }
        if (class_named(n, "MaterialExpressionTextureSample")) {
            t.sample = n;
            return t;
        }
        const bool add = class_named(n, "MaterialExpressionAdd");
        if (!add && !class_named(n, "MaterialExpressionMultiply")) return std::nullopt;
        const auto a = self(self, pc_input(n, "A"), depth + 1), b = self(self, pc_input(n, "B"), depth + 1);
        if (!a || !b) return std::nullopt;
        if (add) {
            if (a->strengths != b->strengths || texture_of_expression(a->sample) != texture_of_expression(b->sample))
                return std::nullopt;
            t = *a;
            for (int k = 0; k < 3; ++k) t.colour[k] += b->colour[k];
            return t;
        }
        if (a->sample && b->sample) return std::nullopt;
        t.sample = a->sample ? a->sample : b->sample;
        t.strengths = a->strengths + b->strengths;
        for (int k = 0; k < 3; ++k) t.colour[k] = a->colour[k] * b->colour[k];
        return t;
    };
    const auto light = read(read, pc_input(material, "EmissiveColor"), 0);
    if (!light || light->strengths != 1 || !light->sample) return {};
    auto* texture = texture_of_expression(light->sample);
    const auto uv = pc_sample_coordinates(light->sample);
    const auto paint = pc_diffuse_coordinates(material, info.texture);
    if (!texture_is_2d(texture) || !uv || !paint || uv->channel != paint->channel || uv->u != paint->u ||
        uv->v != paint->v) return {};
    MeLoiGlow glow{texture};
    std::copy_n(light->colour, 3, glow.colour);
    return glow;
}

namespace {
// The value of a static switch for this material: the nearest instance that overrides it, or the default of
// the graph. An instance keeps its switches behind its properties, as name, value, override, GUID.
bool static_switch(Object* material, Object* node) {
    const auto* guid = find_prop(node, "ExpressionGUID");
    for (int i = 0; guid && material && i < 16 && !class_named(material, "Material"); ++i, material = parent_of(material)) {
        const auto* pkg = material->package;
        if (!pkg || material->export_index < 0) continue;
        const auto& ex = pkg->exports()[size_t(material->export_index)];
        if (ex.serial_size <= 0 || ex.serial_offset < 0) continue;
        std::vector<uint8_t> body(size_t(ex.serial_size));
        if (!pkg->read_range(uint64_t(ex.serial_offset), body.data(), body.size())) continue;
        const auto* id = node->props + guid->offset;
        const auto at = std::search(body.begin(), body.end(), id, id + 16);
        if (at == body.end() || at - body.begin() < 8) continue;
        int32_t word[2];  // value, override
        std::memcpy(word, &*(at - 8), sizeof word);
        if (word[1] == 1 && (word[0] == 0 || word[0] == 1)) return word[0] != 0;
    }
    return get_bool(node, "DefaultValue", false);
}
}  // namespace

MeLoiTint me_loi_tint(const MaterialInfo& info) {
    MeLoiTint tint;
    if (!info.has_loi_strength || !info.has_loi_color) return tint;
    auto* material = info.material;
    for (int i = 0; material && i < 16 && !class_named(material, "Material"); ++i)
        material = parent_of(material);
    auto* diffuse = pc_input(material, "DiffuseColor");
    if (!class_named(diffuse, "MaterialExpressionLinearInterpolate")) return tint;
    auto* alpha = pc_input(diffuse, "Alpha");
    for (int i = 0; i < 4 && class_named(alpha, "MaterialExpressionStaticSwitchParameter"); ++i)
        alpha = pc_input(alpha, static_switch(info.material, alpha) ? "A" : "B");
    if (!class_named(alpha, "MaterialExpressionScalarParameter") ||
        lower(expression_parameter(alpha)) != "loi_strength") return tint;
    auto* paint = pc_input(diffuse, "A");
    auto* red = pc_input(diffuse, "B");
    if (!paint || !class_named(red, "MaterialExpressionMultiply")) return tint;
    auto* a = pc_input(red, "A");
    auto* b = pc_input(red, "B");
    if (b != paint) std::swap(a, b);
    if (b != paint || !class_named(a, "MaterialExpressionVectorParameter") ||
        lower(expression_parameter(a)) != "loi_color") return tint;
    tint.on = true;
    std::copy_n(info.loi_color, 3, tint.colour);
    return tint;
}

namespace {
constexpr float kLuminance[3] = {.3f, .59f, .11f};  // the default of MaterialExpressionDesaturation

// What the pin EmissiveColor gives for a paint of 1, no gloss, and a normal of the height z. Nothing for a node that is not here.
struct SecondLightGraph {
    using Vec = std::array<float, 3>;
    std::set<std::string> paint;  // the samples that also colour the surface
    float z = 0;
    Vec sky{};
    static std::string key(Object* sample) {
        auto name = lower(expression_parameter(sample));
        return name.empty() || name == "none" ? "at " + (texture_of_expression(sample) ? texture_of_expression(sample)->path() : "") : name;
    }
    static bool sample(Object* n) { return class_named(n, "MaterialExpressionTextureSample") ||
                                           class_named(n, "MaterialExpressionTextureSampleParameter2D") ||
                                           class_named(n, "MaterialExpressionTextureSampleParameterNormal"); }
    void find_paint(Object* n, int depth = 0) {
        if (!n || depth > 24) return;
        if (sample(n)) { paint.insert(key(n)); return; }
        for (const char* pin : {"A", "B", "Alpha", "Input", "Base"}) find_paint(pc_input(n, pin), depth + 1);
    }
    std::optional<Vec> at(Object* n, int depth = 0) const {
        if (!n || depth > 24) return std::nullopt;
        const auto is = [&](const char* name) { return class_named(n, (std::string("MaterialExpression") + name).c_str()); };
        const auto number = [&](const char* name, float usual) { return pc_value(n, name, PropKind::Float, usual); };
        const auto all = [](float v) { return Vec{v, v, v}; };
        if (is("Constant")) return all(number("R", 0.f));
        if (is("Constant3Vector")) return Vec{number("R", 0.f), number("G", 0.f), number("B", 0.f)};
        if (is("ScalarParameter")) return all(number("DefaultValue", 0.f));
        if (is("CameraVector")) return Vec{0, 0, 1};
        if (is("Transform")) return sample(pc_input(n, "Input")) ? std::optional<Vec>(Vec{std::sqrt(std::max(0.f, 1-z*z)), 0, z}) : std::nullopt;
        if (sample(n)) return key(n) == "southern hemisphere" ? sky : all(paint.count(key(n)) ? 1.f : 0.f);
        if (is("ConstantClamp") || is("Desaturation")) {
            auto v = at(pc_input(n, "Input"), depth + 1);
            if (!v) return v;
            if (is("ConstantClamp")) {
                for (float& x : *v) x = std::clamp(x, number("Min", 0.f), std::max(number("Min", 0.f), number("Max", 1.f)));
                return v;
            }
            const auto part = at(pc_input(n, "Percent"), depth + 1);
            if (!part) return std::nullopt;
            const float grey = kLuminance[0]*(*v)[0] + kLuminance[1]*(*v)[1] + kLuminance[2]*(*v)[2];
            for (float& x : *v) x += (*part)[0]*(grey - x);
            return v;
        }
        if (is("Normalize")) {
            auto v = at(pc_input(n, "VectorInput"), depth + 1);
            if (!v) return v;
            const float size = std::sqrt((*v)[0]*(*v)[0] + (*v)[1]*(*v)[1] + (*v)[2]*(*v)[2]);
            for (float& x : *v) x /= std::max(size, 1e-6f);
            return v;
        }
        if (is("Power")) {
            auto v = at(pc_input(n, "Base"), depth + 1);
            const float power = pc_input(n, "Exponent") ? at(pc_input(n, "Exponent"), depth + 1).value_or(Vec{})[0] : number("ConstExponent", 0.f);
            if (v) for (float& x : *v) x = std::pow(std::max(0.f, x), power);
            return v;
        }
        const bool lerp = is("LinearInterpolate");
        if (!lerp && !is("Add") && !is("Subtract") && !is("Multiply") && !is("DotProduct")) return std::nullopt;
        // An open pin of a Lerp is 0.
        const auto side = [&](const char* pin) { auto* e = pc_input(n, pin); return e || !lerp ? at(e, depth + 1) : std::optional<Vec>(Vec{}); };
        const auto a = side("A"), b = side("B"), part = lerp ? side("Alpha") : std::optional<Vec>(Vec{});
        if (!a || !b || !part) return std::nullopt;
        if (is("DotProduct")) return all((*a)[0]*(*b)[0] + (*a)[1]*(*b)[1] + (*a)[2]*(*b)[2]);
        Vec out;
        for (int k = 0; k < 3; ++k)
            out[k] = lerp ? (*a)[k] + ((*b)[k]-(*a)[k])*(*part)[k] : is("Add") ? (*a)[k]+(*b)[k] : is("Subtract") ? (*a)[k]-(*b)[k] : (*a)[k]*(*b)[k];
        return out;
    }
};
}  // namespace

MeSecondLight me_second_light(Object* material) {
    for (int i = 0; material && i < 16 && !class_named(material, "Material"); ++i) material = parent_of(material);
    auto* emission = material ? pc_input(material, "EmissiveColor") : nullptr;
    if (!emission) return {};
    SecondLightGraph graph;
    graph.find_paint(pc_input(material, "DiffuseColor"));
    const auto read = [&](float z, std::array<float, 3> sky) { graph.z = z; graph.sky = sky; return graph.at(emission); };
    // Straight up, straight down and to the side give the four numbers.
    const std::array<float, 3> sky{.2f, .1f, .05f};
    const auto luminance = [](const std::array<float, 3>& c) { return kLuminance[0]*c[0] + kLuminance[1]*c[1] + kLuminance[2]*c[2]; };
    const auto up = read(1, sky), down = read(-1, sky), side = read(0, sky);
    if (!up || !down || !side) return {};
    MeSecondLight l;
    l.share = luminance(*up)/luminance(sky);
    l.up = 1 - ((*up)[0]-(*up)[2])/((sky[0]-sky[2])*l.share);
    l.down = 1 - ((*down)[0]-(*down)[2])/(sky[0]-sky[2]);
    l.edge = luminance(*side)/(luminance(*up) + luminance(*down));
    // Other heights and colours must give what the formula gives: a graph that is different has no second light here.
    for (const float z : {-.9f, -.5f, -.3f, -.1f, .05f, .25f, .45f, .8f})
        for (const auto& c : {std::array<float, 3>{.216f, .216f, .216f}, {.05f, .15f, .25f}, {.3f, .02f, .1f}}) {
            const auto got = read(z, c);
            if (!got) return {};
            const float grey = luminance(c), low = std::clamp(l.edge - z, 0.f, 1.f), high = l.share*std::clamp(l.edge + z, 0.f, 1.f);
            for (int k = 0; k < 3; ++k) {
                const float want = low*(c[k] + l.down*(grey-c[k])) + high*(c[k] + l.up*(grey-c[k]));
                // Not a number, from an emission that is black, is no light either.
                if (!(std::fabs(std::clamp(want, 0.f, .95f) - std::clamp((*got)[k], 0.f, .95f)) <= 1e-4f)) return {};
            }
        }
    return l;
}

bool me_roof_inputs(const MaterialInfo& info, Object*& dirt, Object*& mask) {
    auto* enabled = pc_input(info.material, "DiffuseColor");
    auto* lerp = pc_input(enabled, "A");
    auto* alpha = pc_input(lerp, "Alpha");
    auto* inverse = pc_input(alpha, "B");
    int a = 0, g = 0;
    auto* base = pc_input(lerp, "A");
    auto* sand = pc_input(lerp, "B");
    auto* coverage = pc_input(inverse, "Input", &g);
    if (!class_named(enabled, "MaterialExpressionStaticSwitchParameter") ||
        !get_bool(enabled, "DefaultValue", false) ||
        !class_named(lerp, "MaterialExpressionLinearInterpolate") ||
        !class_named(alpha, "MaterialExpressionMultiply") ||
        !class_named(inverse, "MaterialExpressionOneMinus") ||
        pc_input(alpha, "A", &a) != sand || a != 3 || g != 1 ||
        texture_of_expression(base) != info.texture) return false;
    auto* selector = pc_input(pc_input(base, "Coordinates"), "B");
    if (!class_named(selector, "MaterialExpressionStaticSwitchParameter") ||
        get_bool(selector, "DefaultValue", true) ||
        pc_value(pc_input(selector, "B"), "CoordinateIndex", PropKind::Int, -1) != 1) return false;
    auto tiled = [&](Object* sample, float factor) {
        auto* uv = pc_input(sample, "Coordinates");
        return class_named(uv, "MaterialExpressionMultiply") && pc_input(uv, "B") == selector &&
               pc_value(pc_input(uv, "A"), "DefaultValue", PropKind::Float, 0.f) == factor;
    };
    dirt = texture_of_expression(sand);
    mask = texture_of_expression(coverage);
    return texture_is_2d(dirt) && texture_is_2d(mask) && tiled(base, 1) && tiled(sand, 2) && tiled(coverage, .125f);
}

MaterialInfo resolve_material(Linker& lk, Object* material) {
    MaterialInfo info;
    info.material = material;
    info.unresolved = true;
    if (!material) {
        info.name = "None";
        return info;
    }
    info.name = name_of(material->name);
    info.class_name = material->cls ? name_of(material->cls->name) : std::string();

    const bool pc = lk.profile() == GameProfile::MirrorsEdge;
    Object* master = nullptr;
    // Flags can live on the parent Material while the MIC only carries the
    // texture override, so collect them over the whole chain first.
    {
        Object* walk = material;
        for (int depth = 0; walk && depth < 16; ++depth) {
            inherit_flags(walk, &info);
            if (pc) {
                collect_loi(walk, info);
                if (class_named(walk, "Material")) master = walk;
            }
            walk = parent_of(walk);
        }
    }
    // Walk the instance chain for a texture parameter override, then look at
    // the Material expression graph at the end of the chain.
    Object* current = material;
    for (int depth = 0; current && depth < 16; ++depth) {
        if (class_named(current, "MaterialInstanceConstant") ||
            class_named(current, "MaterialInstance")) {
            Object* texture = nullptr;
            std::string parameter;
            if (texture_parameter_value(current, &texture, &parameter) &&
                texture_is_2d(texture)) {
                info.texture = texture;
                info.texture_name = name_of(texture->name);
                info.rule = "parameter " + parameter;
                info.unresolved = false;
                apply_uv_scale(current, parameter, &info);
                // A texture override replaces the sampler's resource. Its
                // coordinate input still belongs to the master expression.
                if (master) {
                    const auto key = lower(parameter);
                    for (const auto& candidate : material_candidates(master)) {
                        if (lower(candidate.parameter) != key) continue;
                        pc_coordinates(candidate.sample, info);
                        break;
                    }
                }
                return info;
            }
            current = parent_of(current);
            continue;
        }
        if (class_named(current, "Material")) {
            const std::vector<Candidate> candidates = material_candidates(current);
            // Diffuse-named samples first.
            const Candidate* best = nullptr;
            int best_rank = 0;
            for (const Candidate& c : candidates) {
                if (!diffuse_name(c.parameter)) continue;
                const int rank = diffuse_rank(c.parameter);
                if (!best || rank > best_rank) {
                    best = &c;
                    best_rank = rank;
                }
            }
            // PC graphs often list a normal sample before the unlabelled
            // diffuse. Only rank samples actually referenced by this graph.
            if (pc && !best) {
                for (const auto& c : candidates) {
                    const auto name = lower(name_of(c.texture->name));
                    const auto at = name.rfind('_');
                    if (at == std::string::npos || skip_texture_name(c.parameter)) continue;
                    const auto suffix = name.substr(at + 1);
                    if (suffix == "d" || suffix == "da" || suffix == "diffuse") {
                        best = &c;
                        break;
                    }
                }
            }
            if (!best) {
                for (const Candidate& c : candidates) {
                    if (pc && pc_non_color(name_of(c.texture->name))) continue;
                    const std::string both = c.parameter + " " + name_of(c.texture->name);
                    if (!skip_texture_name(both)) {
                        best = &c;
                        break;
                    }
                }
            }
            if (pc && !best) {
                // A colour sample can have "Details" in its asset stem.
                // Require the material's own stem, not a shared DirtMask_C.
                auto stem = lower(name_of(current->name));
                if (stem.compare(0, 2, "m_") == 0) {
                    const auto color = "t_" + stem.substr(2) + "_c";
                    for (const auto& c : candidates) {
                        if (lower(name_of(c.texture->name)) != color) continue;
                        best = &c;
                        pc_coordinates(c.sample, info);
                        break;
                    }
                }
            }
            if (!best && !candidates.empty() && !pc) best = &candidates.front();
            if (best) {
                // If the base Material's selected diffuse expression is a
                // named parameter (for example Mirror's Edge billboards use
                // `AdTexture`, whose master default is a Dr. Dave placeholder),
                // honour the closest MaterialInstanceConstant override for that
                // exact parameter name before falling back to the base default.
                if (!best->parameter.empty() && material != current) {
                    Object* override_tex = nullptr;
                    Object* walk = material;
                    for (int d = 0; walk && walk != current && d < 16; walk = parent_of(walk), ++d) {
                        if ((class_named(walk, "MaterialInstanceConstant") ||
                             class_named(walk, "MaterialInstance")) &&
                            named_texture_parameter(walk, best->parameter, &override_tex)) {
                            info.texture = override_tex;
                            info.texture_name = name_of(override_tex->name);
                            info.rule = "parameter " + best->parameter;
                            info.unresolved = false;
                            apply_uv_scale(walk, best->parameter, &info);
                            if (pc) {
                                pc_coordinates(best->sample, info);
                                pc_cutout(current, info);
                            }
                            return info;
                        }
                    }
                }
                // An arbitrary unlabelled fallback can belong to a different
                // graph branch (e.g. a detail layer unavailable on this mesh).
                if (pc && !best->parameter.empty()) pc_coordinates(best->sample, info);
                info.texture = best->texture;
                info.texture_name = name_of(best->texture->name);
                info.rule = best->parameter.empty() ? "first texture sample"
                                                    : "expression " + best->parameter;
                info.unresolved = false;
            } else if (Object* fallback = fallback_texture(lk, material)) {
                info.texture = fallback;
                info.texture_name = name_of(fallback->name);
                info.rule = "name fallback " + info.texture_name;
                info.unresolved = false;
            } else {
                info.rule = "no texture expression";
            }
            if (pc) {
                pc_cutout(current, info);
                // The alpha and colour sample share one UV in the cutout
                // shader. Never override the mask coordinates here.
                if (best && best->parameter.empty() && !info.opacity_texture && !info.uv_channel)
                    info.diffuse_uv = pc_diffuse_coordinates(current, info.texture);
            }
            return info;
        }
        current = parent_of(current);
    }
    info.rule = "no material parent";
    return info;
}

}  // namespace amr
