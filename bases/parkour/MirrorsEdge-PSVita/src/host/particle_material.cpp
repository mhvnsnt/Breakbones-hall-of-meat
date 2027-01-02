#include "particle_material.h"

#include <algorithm>
#include <unordered_set>

#include "core/material.h"
#include "particle_source.h"

namespace amr::apt {

bool material_resource_refs(Reader r, std::vector<int32_t>* refs) {
    // At package version 690 there is one resource before the legacy shader
    // model data. The resource stores errors, the expression dependency map,
    // maximum dependency length, GUID, UV count, then object references.
    const int32_t errors = r.i32();
    if (errors < 0 || size_t(errors) > r.remaining() / 4) return false;
    for (int32_t i = 0; i < errors && r.ok(); ++i) r.fstring();
    const int32_t dependencies = r.i32();
    if (dependencies < 0 || size_t(dependencies) > r.remaining() / 8) return false;
    r.skip(size_t(dependencies) * 8);
    r.skip(4 + 16 + 4);
    const int32_t textures = r.i32();
    if (!r.ok() || textures < 0 || size_t(textures) > r.remaining() / 4) return false;
    std::vector<int32_t> result;
    result.reserve(size_t(textures));
    for (int32_t i = 0; i < textures; ++i) result.push_back(r.i32());
    // Five archive booleans follow the array in v690. They catch a misaligned
    // resource prefix before its references are accepted.
    for (int i = 0; i < 5; ++i)
        if (r.u32() > 1) return false;
    if (!r.ok()) return false;
    *refs = std::move(result);
    return true;
}

namespace {

// A material has a plain NetIndex followed by its property tags. A
// streaming reader can include look-ahead bytes past None, so loaded() is
// not the native tail offset.
bool find_native_tail(const Package& pkg, Reader& r) {
    r.i32();
    const Name structure = names().make("StructProperty");
    const Name byte = names().make("ByteProperty");
    const Name boolean = names().make("BoolProperty");
    while (r.ok()) {
        const Name name = pkg.read_name(r);
        if (!r.ok() || name.none()) return r.ok();
        const Name type = pkg.read_name(r);
        const int32_t size = r.i32();
        r.i32(); // Static array index.
        if (type == structure || type == byte) pkg.read_name(r);
        if (type == boolean) r.u8();
        if (!r.ok() || size < 0 || r.pos() > r.loaded() ||
            size_t(size) > r.loaded() - r.pos()) return false;
        r.skip(size_t(size));
    }
    return false;
}

bool source_refs(Object* root, std::vector<int32_t>* refs) {
    if (!root->package || root->export_index < 0 || (root->flags & RF_HasStack)) return false;
    const auto& pkg = *root->package;
    Reader body = pkg.export_reader(size_t(root->export_index));
    if (!find_native_tail(pkg, body)) return false;
    if (body.loaded() == body.size()) return material_resource_refs(body, refs);
    const auto& exp = pkg.exports()[size_t(root->export_index)];
    std::vector<uint8_t> tail(body.remaining());
    if (!pkg.read_range(uint64_t(exp.serial_offset) + body.pos(), tail.data(), tail.size()))
        return false;
    return material_resource_refs(Reader(tail.data(), tail.size()), refs);
}

} // namespace

ParticleMaterial resolve_particle_material(Linker& linker, Object* material) {
    ParticleMaterial result;
    result.parent = property(material, "Parent").object();
    auto add = [&](Object* texture) {
        if (is_level_texture(texture) &&
            std::find(result.textures.begin(), result.textures.end(), texture) ==
                result.textures.end())
            result.textures.push_back(texture);
    };
    std::unordered_set<uint64_t> seen_params;
    std::unordered_set<Object*> seen_materials;
    for (Object* m = material; m && seen_materials.insert(m).second;
         m = property(m, "Parent").object()) {
        if (is_a(m, "Material")) {
            result.root = m;
            break;
        }
        const Value params = property(m, "TextureParameterValues");
        for (int32_t i = 0; i < params.array().num; ++i) {
            const Value param = params.element(i);
            const Name name = param.field("ParameterName").as<Name>(PropKind::Name);
            Object* value = param.field("ParameterValue").object();
            if (m == material) result.overrides.emplace_back(names().str(name), value);
            if (seen_params.insert(name_key(name)).second) add(value);
        }
    }
    const size_t overrides = result.textures.size();
    Object* root = result.root;
    if (!root || !root->props) {
        result.status = overrides ? "MIC texture override; base material unavailable"
                                  : "base material unavailable";
        return result;
    }

    result.blend = property(root, "BlendMode").as<uint8_t>(PropKind::Byte, 0xff);
    result.lighting = property(root, "LightingModel").as<uint8_t>(PropKind::Byte, 0xff);
    result.two_sided = property(root, "TwoSided").flag();
    result.distortion = property(root, "bUsesDistortion").flag() ||
                        property(root, "bUseOneLayerDistortion").flag();

    const Value expressions = property(root, "Expressions");
    auto expression_textures = [&](bool sub_uv) {
        for (int32_t i = 0; i < expressions.array().num; ++i) {
            Object* expression = expressions.element(i).object();
            if (!is_a(expression, "MaterialExpressionTextureSample")) continue;
            const bool sub = is_a(expression, "MaterialExpressionTextureSampleParameterSubUV") ||
                             is_a(expression, "MaterialExpressionParticleSubUV");
            if (sub != sub_uv) continue;
            result.sub_uv |= sub;
            const Name parameter = property(expression, "ParameterName").as<Name>(PropKind::Name);
            if (parameter.none() || !seen_params.count(name_key(parameter)))
                add(property(expression, "Texture").object());
        }
    };
    expression_textures(true);
    const size_t after_sub_uv = result.textures.size();

    std::vector<int32_t> refs;
    result.resource_read = source_refs(root, &refs);
    const MaterialInfo generic = resolve_material(linker, material);
    if (!generic.unresolved && generic.rule.find("name fallback") != 0) add(generic.texture);
    const size_t after_generic = result.textures.size();
    for (const int32_t ref : refs) {
        Object* texture = linker.resolve(root->package, ref);
        if (root == material) result.resource_textures.push_back(texture);
        add(texture);
    }
    expression_textures(false);
    if (overrides) result.status = "MIC texture override";
    else if (after_sub_uv) result.status = "SubUV expression";
    else if (after_generic) result.status = "texture expression";
    else if (!result.textures.empty()) result.status = "native resource texture reference";
    else if (result.resource_read && refs.empty()) result.status = "resource has no texture references";
    else if (result.resource_read) result.status = "resource has no linked 2D texture";
    else result.status = "unreadable material resource and no linked texture expression";
    // The W1 memory pickup lists its specular lookup before its sprite mask.
    // Sampling the lookup over the whole quad makes a bright rectangle.
    // Preserve the serialized order in resource_textures for the source audit.
    if (material == root && material->path() == "Memories.MemoryGlow_Mat" &&
        !after_generic && result.textures.size() == 2 &&
        result.textures[0]->path() == "OakTreeGeared.RainbowSpecular" &&
        result.textures[1]->path() == "Memories.MemoryGlow_Tex") {
        std::swap(result.textures[0], result.textures[1]);
        result.status = "memory pickup glow mask";
    }
    return result;
}

} // namespace amr::apt
