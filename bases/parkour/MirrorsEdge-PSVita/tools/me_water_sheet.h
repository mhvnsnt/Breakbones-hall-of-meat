#pragma once
#include "core/cache_hash.h"
#include "me_diffuse_material.h"
#include "vita/water_sheet.h"
#include <fstream>

namespace amr::me::water {
// GUID of the material resource, not a map, actor, instance name or slot.
inline bool matches(const diffuse::Inputs& inputs) {
    auto* base = inputs.base;
    if (!base || !base->package || base->export_index < 0 ||
        apt::property(base, "ReferencedTextures").array().num != 5) return false;
    constexpr uint8_t id[] = {0xa0,0xdc,0x9e,0x8c,0x4b,0x49,0x12,0x4d,0xa7,0xbf,0x6a,0xb9,0xe0,0x59,0x6a,0x18};
    std::vector<uint8_t> data;
    if (!base->package->read_native_export(base->export_index, data))
        throw std::runtime_error("unreadable material resource");
    return std::search(data.begin(), data.end(), std::begin(id), std::end(id)) != data.end();
}

inline void check_shaders(const std::string& path) {
    std::ifstream cache(path, std::ios::binary);
    const auto check = [&](int offset, int length, const char* sha) {
        std::vector<char> code(length);
        if (!cache.seekg(offset).read(code.data(), length)) throw std::runtime_error("missing SM3 shader");
        Sha256 hash;
        hash.update(code.data(), code.size());
        if (sha256_hex(hash.digest()) != sha) throw std::runtime_error("unexpected SM3 water shader");
    };
    check(1117632,1644,"3e11e824e9f07e7ff07be7c833ee62c29fc36d6ddf519e15eddc7ef1980ecc09");
    check(64254286,1336,"c68fbabf6887ebb8313c045edd94a8f618b58321a5d7615661b93a1519055232");
    check(64224339,1152,"baf2215eb139ed6bbd11fef10aa00aa08eb0b9d221b201f1c51bcebf8b41a852");
}

template<class Store>
vita::WaterSheet lower(const diffuse::Inputs& inputs, Store store) {
    vita::WaterSheet out;
    using diffuse::Inputs;
    auto* emission = Inputs::pin(inputs.base, "EmissiveColor");
    auto* pair = Inputs::pin(Inputs::pin(emission, "A"), "B");
    auto* opacity = Inputs::pin(inputs.base, "Opacity");
    auto* mask = Inputs::pin(opacity, "B");
    auto* product = Inputs::pin(mask, "B");
    auto* mix = Inputs::pin(product, "A");
    auto* layers = Inputs::pin(product, "B");
    if (!inputs.color(Inputs::pin(emission, "B"), out.color) ||
        inputs.value(Inputs::pin(opacity, "A"), "ScalarParameterValues", "DefaultValue").as<float>(PropKind::Float) != 1)
        throw std::runtime_error("unexpected water parameters");
    Object* samples[] = {Inputs::pin(pair,"A"), Inputs::pin(pair,"B"), Inputs::pin(mask,"A"),
                         Inputs::pin(Inputs::pin(mix,"A"), "A"), Inputs::pin(layers,"B"),
                         Inputs::pin(Inputs::pin(layers,"A"), "A")};
    const auto refs = apt::property(inputs.base, "ReferencedTextures");
    for (size_t i = 0; i < 6; ++i) {
        const size_t unit = i ? i-1 : 0;
        auto* sample = samples[i];
        auto* pan = Inputs::pin(sample,"Coordinates");
        auto* uv = Inputs::pin(pan,"Coordinate");
        auto* tex = apt::property(sample,"Texture").object();
        if (!tex || tex != refs.element(int(unit)).object() || !apt::is_a(pan,"MaterialExpressionPanner") ||
            Inputs::pin(pan,"Time") || apt::property(uv,"CoordinateIndex").as<int32_t>(PropKind::Int) != int(i != 4))
            throw std::runtime_error("unexpected water sampler " + std::to_string(i));
        const auto number = [](Object* node, const char* key, float fallback = 0.f) {
            return apt::property(node,key).as<float>(PropKind::Float, fallback);
        };
        out.pan[i] = {number(uv,"UTiling",1),number(uv,"VTiling",1),number(pan,"SpeedX"),number(pan,"SpeedY")};
        if (i != 1) out.image[unit] = store(tex);
    }
    return out;
}
} // namespace amr::me::water
