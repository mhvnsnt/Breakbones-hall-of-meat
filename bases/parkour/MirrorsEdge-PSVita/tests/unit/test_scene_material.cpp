#include "test.h"
#include "host/scene_material.h"

using namespace amr;

TEST(scene_material_opacity_only_rgb_uses_additive_without_changing_other_draws) {
    Class material_class, instance_class;
    material_class.name = names().make("Material");
    instance_class.name = names().make("MaterialInstanceConstant");
    ScriptStruct input;
    input.kind = ObjKind::ScriptStruct;
    Property expression, constant, diffuse, emissive, opacity, lighting, blend, parent;
    auto add = [](Struct& type, Property& p, const char* name, PropKind kind, int offset,
                  int size, Object* ref = nullptr) {
        p.name = names().make(name);
        p.pk = kind;
        p.offset = offset;
        p.elem_size = size;
        p.ref = ref;
        p.bool_mask = kind == PropKind::Bool ? 1 : 0;
        type.own_props.push_back(&p);
    };
    constexpr int ptr = sizeof(Object*);
    constexpr int input_size = ptr + 4;
    add(input, expression, "Expression", PropKind::Object, 0, ptr);
    add(input, constant, "UseConstant", PropKind::Bool, ptr, 4);
    add(material_class, diffuse, "DiffuseColor", PropKind::Struct, 0, input_size, &input);
    add(material_class, emissive, "EmissiveColor", PropKind::Struct, input_size, input_size, &input);
    add(material_class, opacity, "Opacity", PropKind::Struct, 2 * input_size, input_size, &input);
    add(material_class, lighting, "LightingModel", PropKind::Byte, 3 * input_size, 1);
    add(material_class, blend, "BlendMode", PropKind::Byte, 3 * input_size + 1, 1);
    add(instance_class, parent, "Parent", PropKind::Object, 0, ptr);

    uint8_t material_data[3 * input_size + 2]{}, instance_data[ptr]{};
    Object material, instance, node;
    material.cls = &material_class;
    material.props = material_data;
    material.props[lighting.offset] = material.props[blend.offset] = 2;
    instance.cls = &instance_class;
    instance.props = instance_data;
    auto set_ref = [](uint8_t* data, Object* ref) { std::memcpy(data, &ref, sizeof ref); };
    set_ref(instance.props, &material);
    set_ref(material.props + opacity.offset, &node);

    MaterialInfo info;
    info.material = &instance;
    info.blend = MaterialBlend::Translucent;
    info.two_sided = true;

    using Alpha = host::SceneTextureAlpha;
    TextureData vtex;
    vtex.format = TextureFormat::DXT1;
    vtex.mips.resize(2);
    for (auto& mip : vtex.mips) {
        mip.width = mip.height = 4;
        mip.data = {1, 0, 0, 0, 255, 255, 255, 255}; // c0 > c1: opaque, even at index 3
    }
    CHECK(host::scene_texture_alpha(vtex) == Alpha::Opaque);
    auto classify = [&](Alpha alpha) { return host::classify_scene_blend(info, [=] { return alpha; }); };
    const auto fixed = classify(Alpha::Opaque);
    CHECK(fixed.draw);
    CHECK_EQ(host::scene_material_flags(fixed.mode, info.two_sided),
             vita::kMaterialAdditive | vita::kMaterialTwoSided);
    CHECK(!classify(Alpha::Unavailable).draw);

    vtex.mips.back().data[0] = 0; // c0 == c1: index 3 now has alpha zero
    CHECK(host::scene_texture_alpha(vtex) == Alpha::NonOpaque);
    CHECK(classify(Alpha::NonOpaque).mode == MaterialBlend::Translucent);
    set_ref(material.props + diffuse.offset, &node);
    CHECK(classify(Alpha::Opaque).mode == MaterialBlend::Translucent); // real surface colour
    set_ref(material.props + diffuse.offset, nullptr);
    bool_set(&constant, material.props + emissive.offset + constant.offset, true);
    CHECK(classify(Alpha::Opaque).mode == MaterialBlend::Translucent); // even constant emissive
    bool_set(&constant, material.props + emissive.offset + constant.offset, false);
    material.props[lighting.offset] = 0;
    CHECK(classify(Alpha::Opaque).mode == MaterialBlend::Translucent); // lit translucent
    material.props[lighting.offset] = 2;
    set_ref(material.props + opacity.offset, nullptr);
    CHECK(classify(Alpha::Opaque).mode == MaterialBlend::Translucent); // no opacity graph
    set_ref(material.props + opacity.offset, &node);
    for (auto mode : {MaterialBlend::Opaque, MaterialBlend::Masked,
                      MaterialBlend::Additive, MaterialBlend::Modulate}) {
        info.blend = mode;
        CHECK(classify(Alpha::Unavailable).draw);
        CHECK(classify(Alpha::Opaque).mode == mode);
    }
}
