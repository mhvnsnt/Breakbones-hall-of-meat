// Policy for the static scene's one-texture material representation. Do not
// change the UE3 material resolver shared by characters and other consumers.
#pragma once

#include "core/material.h"
#include "core/props.h"
#include "core/texture.h"
#include "vita/scene_file.h"

namespace amr::host {
namespace scene_material_detail {

inline const Property* prop(const Object* o, const char* name) {
    return o && o->cls && o->props ? o->cls->find_prop(names().make(name)) : nullptr;
}

inline int byte(const Object* o, const char* name) {
    const auto* p = prop(o, name);
    return p && p->pk == PropKind::Byte ? o->props[p->offset] : -1;
}

inline const Object* object_value(const Property* p, const uint8_t* data) {
    const Object* result = nullptr;
    if (p && p->pk == PropKind::Object) std::memcpy(&result, data + p->offset, sizeof result);
    return result;
}

enum class Input { Unknown, Disconnected, Constant, Expression };

inline Input material_input(const Object* material, const char* name) {
    const auto* p = prop(material, name);
    const auto* type = p && p->pk == PropKind::Struct ? prop_struct_type(p) : nullptr;
    if (!type) return Input::Unknown;
    const auto* expr = type->find_prop(names().make("Expression"));
    const auto* constant = type->find_prop(names().make("UseConstant"));
    if (!expr || expr->pk != PropKind::Object || !constant || constant->pk != PropKind::Bool)
        return Input::Unknown;
    const auto* value = material->props + p->offset;
    if (bool_get(constant, value + constant->offset)) return Input::Constant;
    return object_value(expr, value) ? Input::Expression : Input::Disconnected;
}

} // namespace scene_material_detail

struct SceneBlend {
    MaterialBlend mode;
    bool draw;
};

enum class SceneTextureAlpha { Unavailable, Opaque, NonOpaque };

inline SceneTextureAlpha scene_texture_alpha(const TextureData& texture) {
    if (texture.mips.empty()) return SceneTextureAlpha::Unavailable;
    std::vector<uint8_t> rgba;
    for (const auto& mip : texture.mips) {
        if (!decode_texture_mip(mip, texture.format, &rgba, nullptr))
            return SceneTextureAlpha::Unavailable;
        for (size_t i = 3; i < rgba.size(); i += 4)
            if (rgba[i] != 255) return SceneTextureAlpha::NonOpaque;
    }
    return SceneTextureAlpha::Opaque;
}

template<class ReadAlpha>
SceneBlend classify_scene_blend(const MaterialInfo& info, ReadAlpha read_alpha) {
    using namespace scene_material_detail;
    if (info.blend != MaterialBlend::Translucent) return {info.blend, true};

    // Find the actual Material, not the instance that supplied the texture.
    constexpr int kUe3BlendTranslucent = 2;
    constexpr int kUe3LightingUnlit = 2;
    const auto base_class = names().make("Material");
    const Object* base = info.material;
    for (int depth = 0; base && depth < 16; ++depth) {
        if (base->cls && base->cls->name == base_class) {
            if (byte(base, "BlendMode") != kUe3BlendTranslucent ||
                byte(base, "LightingModel") != kUe3LightingUnlit ||
                material_input(base, "Opacity") != Input::Expression ||
                material_input(base, "DiffuseColor") != Input::Disconnected ||
                material_input(base, "EmissiveColor") != Input::Disconnected) break;

            // An opacity-only effect (e.g. a volumetric light card) has no
            // diffuse to draw. Our RGB-only sample is not its UE3 opacity
            // graph, and alpha=1 would replace the background. Use the
            // existing attenuated additive pass, or omit it if the sample
            // is unavailable rather than add a flat fallback quad.
            const auto alpha = read_alpha();
            if (alpha == SceneTextureAlpha::NonOpaque) break;
            return {MaterialBlend::Additive, alpha == SceneTextureAlpha::Opaque};
        }
        base = object_value(prop(base, "Parent"), base->props);
    }
    return {info.blend, true};
}

inline uint32_t scene_material_flags(MaterialBlend blend, bool two_sided) {
    uint32_t flags = two_sided ? vita::kMaterialTwoSided : 0u;
    switch (blend) {
        case MaterialBlend::Opaque: return flags;
        case MaterialBlend::Masked: return flags | vita::kMaterialMasked;
        case MaterialBlend::Translucent: return flags | vita::kMaterialTranslucent;
        case MaterialBlend::Additive: return flags | vita::kMaterialAdditive;
        case MaterialBlend::Modulate: return flags | vita::kMaterialModulate;
    }
    return flags;
}
} // namespace amr::host
