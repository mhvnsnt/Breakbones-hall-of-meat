#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <set>

#include "test.h"
#include "core/instance.h"
#include "../../tools/me_diffuse_material.h"
#include "../../tools/me_beam_material.h"
#include "../../tools/me_material_states.h"
#include "../../tools/me_screens.h"
#include "../../tools/me_ad_material.h"
#include "../../tools/me_decal_cook.h"
#include "../../tools/me_surface_effect.h"
#include "../../tools/me_lightmaps.h"
#include "../../tools/me_particle_material.h"
#include "vita/scene_file.h"
#include "vita/scene_materials.h"

namespace {
using namespace amr;
using namespace amr::me;
using namespace amr::me::graph;
namespace fs = std::filesystem;

// A graph result has already been encoded with the scene storage curve.
ads::Plane cooked_plane(const graph::Result& result) {
    return ads::Plane(result.image, ads::Plane::Source::CookedGraph);
}

TEST(me_material_pc_sampler_decodes_rgb_taps_before_filtering) {
    TextureData t;
    t.srgb = true;
    t.format = TextureFormat::A8R8G8B8;
    auto& m = t.mips.emplace_back();
    m.width = 2;
    m.height = 1;
    m.data = {10,10,10,10, 128,128,128,128};
    const ads::Plane source(t), cooked(t, ads::Plane::Source::CookedGraph);
    CHECK_NEAR(source.at(0,0,0), .00303526984f, 1.e-8f);
    CHECK_NEAR(source.at(1,0,1), .2158605001f, 1.e-7f);
    CHECK_NEAR(source.sample(.5f,.5f,2), .109447885f, 1.e-7f);
    CHECK_NEAR(source.sample(.5f,.5f,3), 69.f/255, 1.e-7f);
    CHECK_EQ(cooked.at(1,0,0), vita::xbox_gamma_to_linear_fast(128.f/255));
    const ads::Plane frame(t, ads::Plane::Source::Movie);
    CHECK_EQ(frame.at(1,0,0), std::pow(128.f/255,2.2f));
    CHECK_EQ(frame.at(1,0,3), 128.f/255);
    t.srgb = false;
    const ads::Plane data(t);
    for (unsigned i = 0; i < 256; ++i) {
        CHECK_EQ(data.linear[i], float(i)/255);
        CHECK_EQ(source.linear[i], atlas_sample(uint8_t(i)));
    }
}

// Minimal reflected UObjects exercise the real pin reader and compiler
// without linking a retail package. Property storage is owned by the fixture.
struct Expression : Object {
    Class type;
    ScriptStruct edge;
    Property expression;
    std::deque<Property> fields;
    std::array<uint8_t,64> storage{};
    explicit Expression(const char* type_name) {
        cls=&type;
        type.name=names().make(type_name);
        props=storage.data();
        edge.kind=ObjKind::ScriptStruct;
        expression.name=names().make("Expression");
        expression.pk=PropKind::Object;
        expression.elem_size=sizeof(Object*);
        edge.own_props.push_back(&expression);
    }
    template<class T>
    void field(const char* key, PropKind pk, T value) {
        auto& prop=fields.emplace_back();
        prop.name=names().make(key);
        prop.pk=pk;
        prop.offset=props_size;
        prop.elem_size=sizeof(T);
        if (pk==PropKind::Bool) prop.bool_mask=1;
        props_size+=prop.elem_size;
        if (size_t(props_size)>storage.size()) throw std::logic_error("oversized fixture");
        std::memcpy(props+prop.offset,&value,sizeof(T));
        if (pk==PropKind::Struct) prop.ref=&edge;
        type.own_props.push_back(&prop);
    }
    void pin(const char* key, Object* value) { field(key,PropKind::Struct,value); }
};

TEST(me_material_emission_fades_with_clip_z) {
    Expression base("Material"), diffuse("MaterialExpressionTextureCoordinate"), screen("MaterialExpressionScreenPosition"),
        z("MaterialExpressionComponentMask"), scale("MaterialExpressionScalarParameter"), times("MaterialExpressionMultiply"),
        clamp("MaterialExpressionConstantClamp"), blend("MaterialExpressionLinearInterpolate"), dark("MaterialExpressionConstant");
    base.pin("DiffuseColor", &diffuse);
    base.pin("EmissiveColor", &blend);
    blend.pin("A", &diffuse);
    blend.pin("B", &dark);
    blend.pin("Alpha", &clamp);
    clamp.pin("Input", &times);
    times.pin("A", &z);
    times.pin("B", &scale);
    z.pin("Input", &screen);
    z.field("B", PropKind::Bool, 1);
    scale.field("DefaultValue", PropKind::Float, .0001f);
    Settings settings;
    settings.moving_emission = true;
    CHECK(Compiler(&base).compile(MaterialBlend::Opaque).glow < 0);
    const auto p = Compiler(&base,settings).compile(MaterialBlend::Opaque);
    CHECK(p.complete());
    CHECK(p.glow >= 0);
    if (p.glow < 0) return;
    CHECK_EQ(p.glow,p.color);
    CHECK_EQ(p.depth_fade,.0001f);
    dark.field("R", PropKind::Float, .2f);
    CHECK(Compiler(&base,settings).compile(MaterialBlend::Opaque).depth_fade == 0);
}

TEST(me_material_emission_survives_scene_slots_and_switches_off_on_unload) {
    using namespace amr::vita;
    auto effect = std::make_shared<SurfaceEffect>();
    auto& e = effect->emission;
    e.rate = .0001f;
    e.texture = 1;
    e.addition = 2;
    e.base = 2;
    e.image = 4;
    e.extra = 3;
    e.mode = DepthEmission::Shared;
    SceneData scene;
    scene.textures = {"base", "mask", "add"};
    auto& m = scene.materials.emplace_back();
    m.texture_index = 0;
    m.flags = kMaterialVertexLight;
    m.name = surface_name("tunnel", effect);
    CHECK(read_surface(m.name, m.surface, false, false));
    CHECK(m.name == "tunnel");
    CHECK(m.depth_emission());
    if (!m.depth_emission()) return;
    SceneTables tables;
    tables.publish(scene, {"mask","add","base"}, {7,8,9});
    CHECK(tables.materials()[0].depth_emission());
    const auto& live = tables.materials()[0].surface->emission;
    CHECK_EQ(live.texture, 7);
    CHECK_EQ(live.addition, 8);
    CHECK_EQ(m.surface->emission.texture, 1);
    CHECK_EQ(m.surface->emission.addition, 2);
    CHECK_EQ(live.rate, e.rate);
    CHECK_NEAR(live.shade(.25f,.5f,0,10,.5f),2.5f,1.e-6f);
    CHECK_NEAR(live.shade(.25f,.5f,.5f,5010,.5f),1.75f,1.e-6f);
    CHECK_NEAR(live.shade(.25f,.5f,.5f,11010,.5f),.5f,1.e-6f);
    e.mode = DepthEmission::Product;
    CHECK_NEAR(e.shade(.25f,.5f,.5f,10),1.25f,1.e-6f);
    e.mode = DepthEmission::Independent;
    CHECK_NEAR(e.shade(.25f,.5f,.5f,10),2.25f,1.e-6f);
    tables.publish_levels(SceneData{},0);
    CHECK(tables.materials().size() == 0);
    for (std::string invalid : {"@emit1:0,nan,1,1,1,0,-1","@emit1:1,1,1,1,1,-1,-1","@emit1:3,1,1,1,1,0,-1",
                                "@emit1:1,1,1,1,1,0,-1!","@emit1:0,1,1,1,1,0"}) {
        CHECK(!read_surface(invalid,m.surface,false,false));
    }
}

TEST(me_material_graph_ceil_and_periodic_sine) {
    for (bool ceil : {true,false}) {
        Expression uv("MaterialExpressionTextureCoordinate"), material("Material");
        Expression wave(ceil ? "MaterialExpressionCeil" : "MaterialExpressionSine");
        wave.pin("Input",&uv);
        wave.field("Period",PropKind::Float,2.f);
        material.pin("DiffuseColor",&wave);
        const auto p=Compiler(&material).compile(MaterialBlend::Opaque);
        CHECK(p.complete());
        if (!p.complete()) continue;
        CHECK_EQ(p.code.at(p.color).width,2);
        CHECK_EQ(streams(p,1),1u);
        CHECK(reads(p).coordinate);
        std::vector<Vec> reg;
        Streams uv_at{};
        uv_at[0]={-.5f,.5f};
        CHECK(p.evaluate(uv_at,{},reg));
        CHECK_NEAR(reg.at(p.color)[0],ceil ? 0.f : -1.f,1e-6);
        CHECK_NEAR(reg.at(p.color)[1],1.f,1e-6);
        uv_at[0]={0,1};
        CHECK(p.evaluate(uv_at,{},reg));
        CHECK_NEAR(reg.at(p.color)[0],0.f,1e-6);
        CHECK_NEAR(reg.at(p.color)[1],ceil ? 1.f : 0.f,1e-6);
    }
}

TEST(me_material_graph_only_the_outdoor_reflection_is_blue) {
    for (const char* cube : {"M_GenericCubemaps.Indoors.CM_GenericIndoors","M_GenericCubemaps.Materials.CM_Chrome_01",""})
        for (int k=0;k<3;++k) CHECK_NEAR(reflected_light(cube)[k],.18f,1e-6f);
    const auto sky=reflected_light("M_GenericCubemaps.Outdoors.CM_GenericOutdoors");
    CHECK(sky[0]>.18f && sky[2]>sky[1] && sky[1]>sky[0]);
}

// The PC adds SpecularColor under each direction of the light map. The image of a surface holds the part of it that is
// typical of a view, and a pattern with other coordinates than the colour gives its mean.
TEST(me_material_graph_highlight_of_the_light_map_is_in_the_image) {
    Expression colour("MaterialExpressionConstant"), bright("MaterialExpressionConstant"), power("MaterialExpressionConstant");
    colour.field("R",PropKind::Float,.1f);
    bright.field("R",PropKind::Float,.5f);
    power.field("R",PropKind::Float,4.f);
    const auto value = [&](bool pictures, bool with_power, uint8_t lighting) {
        Expression material("Material");
        material.pin("DiffuseColor",&colour);
        material.pin("SpecularColor",&bright);
        if (with_power) material.pin("SpecularPower",&power);
        material.field("LightingModel",PropKind::Byte,lighting);
        Settings settings;
        if (pictures) settings.load = [](Object*) -> TextureData { throw std::runtime_error("no picture here"); };
        const auto p = Compiler(&material,settings).compile(MaterialBlend::Opaque);
        CHECK(p.complete());
        std::vector<Vec> reg;
        CHECK(p.evaluate({},{},reg));
        return reg.at(p.color)[0];
    };
    CHECK_NEAR(value(false,true,0),.1f,1e-6f);                       // no pictures, the authored colour alone
    CHECK_NEAR(value(true,true,0),.1f+.5f*highlight(4),1e-6f);
    CHECK_NEAR(value(true,false,0),.1f+.5f*highlight(15),1e-6f);  // the power of a material that names none
    CHECK_NEAR(value(true,true,1),.1f,1e-6f);                         // light without a direction has no highlight
    CHECK(highlight(1) > highlight(4) && highlight(4) > highlight(20) && highlight(64) > 0);
    CHECK(highlight(4) < .6f);
}

// Two window finishes with the same cube. The specular colour and the
// three lobes must see the same direction, even when the colour is nonlinear.
TEST(me_material_graph_fresnel_and_highlight_share_the_view) {
    for (auto powers : {std::pair{7.5f,7.f}, std::pair{8.5f,5.f}}) {
        Expression base("MaterialExpressionConstant"), scale("MaterialExpressionConstant"), exp("MaterialExpressionConstant");
        Expression edge("MaterialExpressionFresnel"), product("MaterialExpressionMultiply"), power("MaterialExpressionPower");
        Expression material("Material");
        base.field("R",PropKind::Float,.1f);
        scale.field("R",PropKind::Float,4.f);
        edge.field("Exponent",PropKind::Float,powers.first);
        exp.field("R",PropKind::Float,powers.second);
        product.pin("A",&scale);
        product.pin("B",&edge);
        power.pin("Base",&product);
        power.pin("Exponent",&exp);
        material.pin("DiffuseColor",&base);
        material.pin("SpecularColor",&power);
        Settings settings;
        settings.load = [](Object*) -> TextureData { throw std::runtime_error("no picture"); };
        const auto p = Compiler(&material,settings).compile(MaterialBlend::Opaque);
        CHECK(p.complete() && p.highlight_node >= 0);
        const auto specular = [&](float facing) { return std::pow(4.f * std::pow(1.f-facing,powers.first),powers.second); };
        // Independent double precision integration over one lobe, rotated
        // three ways. Each cosine is z/sqrt(3) + sqrt(2/3*(1-z*z))*sin(phi).
        const double mean = powers.first == 7.5f ? .19970936 : .02073167;
        std::vector<Vec> reg;
        CHECK(p.evaluate({}, {}, reg));
        CHECK_NEAR(reg.at(p.color)[0], .1 + mean, 1e-6);
        for (float z : {0.f, .125f, .5f, 1.f}) {
            Look eye;
            eye.reflection = {0,std::sqrt(1-z*z),z,0};
            CHECK(p.evaluate({}, {}, reg, z, scalar(1), NAN, &eye));
            CHECK_NEAR(reg.at(p.color)[0], .1f + specular(z)*highlight_in_direction(eye.reflection,15), 1e-5);
        }
    }
}

// A polished floor at a window. The three SM3 directions are orthogonal, so at one of
// them only that lobe contributes. With no eye the baked g21 answer must stay exact.
TEST(me_mirror_highlight_follows_the_eye_and_off_keeps_the_mean) {
    Expression base("MaterialExpressionConstant"), spec("MaterialExpressionConstant"), power("MaterialExpressionConstant");
    base.field("R",PropKind::Float,.1f);
    spec.field("R",PropKind::Float,.5f);
    power.field("R",PropKind::Float,4.f);
    Expression material("Material");
    material.pin("DiffuseColor",&base);
    material.pin("SpecularColor",&spec);
    material.pin("SpecularPower",&power);
    Settings settings;
    settings.load = [](Object*) -> TextureData { throw std::runtime_error("no picture"); };
    auto p = Compiler(&material,settings).compile(MaterialBlend::Opaque);
    std::vector<Vec> reg;
    CHECK(p.evaluate({}, {}, reg));
    CHECK_EQ(reg.at(p.color)[0], .1f + .5f * highlight(4));
    Look eye;
    eye.reflection = {0,.81649658f,.57735027f,0};
    CHECK(p.evaluate({}, {}, reg, eye.reflection[2], scalar(1), NAN, &eye));
    CHECK_NEAR(reg.at(p.color)[0], .6f, 1e-5f);
    eye.reflection = {0,0,1,0};
    CHECK(p.evaluate({}, {}, reg, 1, scalar(1), NAN, &eye));
    CHECK_NEAR(reg.at(p.color)[0], .1f + 1.5f * std::pow(1.f/std::sqrt(3.f),5), 1e-5f);
}

// An image holds at most one. A colour over it keeps its light: the image is darker and the gain of the surface takes
// the rest back, in the hundredths of the scene file.
TEST(me_material_graph_image_over_one_keeps_its_light_in_the_gain) {
    CHECK_EQ(headroom_gain({.2f,1.f,.7f},Headroom::Linear),1.f);
    CHECK_EQ(headroom_gain({.2f,1.5f,.7f},Headroom::Linear),1.5f);
    CHECK_EQ(headroom_gain({.2f,1.5f,.7f},Headroom::None),1.f);
    CHECK_NEAR(headroom_gain({1.204f},Headroom::Linear),1.21f,1e-6f);   // rounded up, so that the brightest texel fits
    CHECK_NEAR(headroom_gain({9.f},Headroom::Linear),2.55f,1e-6f);
    const float vertex = headroom_gain({2.f},Headroom::Encoded);        // the vertex-lit shader multiplies encoded colours
    CHECK(headroom_scale(vertex,Headroom::Encoded) >= 2.f && headroom_scale(vertex-.01f,Headroom::Encoded) < 2.f);
    for (const float x : {.004f,.02f,.1f,.6f,1.f}) {
        CHECK_NEAR(under_gain(x,1.5f,Headroom::Linear)*1.5f,x,1e-6f);
        const float code = vita::xbox_linear_to_gamma_fast(under_gain(x,vertex,Headroom::Encoded));
        CHECK_NEAR(code*vertex,vita::xbox_linear_to_gamma_fast(x),1.f/255);  // the dark tones too, to one step of an image
    }
    Expression bright("MaterialExpressionConstant"), base("Material");
    bright.field("R",PropKind::Float,1.5f);
    base.pin("DiffuseColor",&bright);
    const auto p = Compiler(&base).compile(MaterialBlend::Opaque);
    const auto none = [](Object*) { return TextureData{}; };
    for (const auto headroom : {Headroom::None,Headroom::Linear}) {
        const auto out = bake(p,none,4,nullptr,0,0,scalar(1),true,true,0,.5f,nullptr,headroom);
        CHECK(out.valid && !out.image.mips.empty());
        CHECK_EQ(out.gain,headroom == Headroom::Linear ? 1.5f : 1.f);
    }
    CHECK_EQ(bake(p,none,4,nullptr,0,0,scalar(1.5f),false,true,0,.5f,nullptr,Headroom::Linear).gain,1.f);  // the tint has it already
}

// BC1 has steps of 8 codes in red and blue and of 4 in green. A plain grey lies between two steps and stays grey.
TEST(me_bc1_plain_grey_keeps_its_hue) {
    double worst=0, sum=0;
    for (int grey=0;grey<256;++grey) {
        uint8_t px[16][3];
        std::memset(px,grey,sizeof px);
        TextureMip mip;
        mip.width=mip.height=4;
        mip.data.resize(8);
        encode_bc1_block(px,mip.data.data());
        std::vector<uint8_t> rgba;
        std::string err;
        CHECK(decode_texture_mip(mip,TextureFormat::DXT1,&rgba,&err));
        for (int k=0;k<3;++k) {
            worst=std::max(worst,std::abs(double(rgba[k])-grey));
            sum+=std::abs(double(rgba[k])-grey)/768;
        }
    }
    std::printf("plain grey: worst %.0f, mean %.2f\n",worst,sum);
    CHECK(worst<=2 && sum<1);
}

// A screen shows its pictures in turn, by the sign of a wave of the time. The cook takes the one of the time 0.
TEST(me_material_graph_screen_is_baked_at_the_time_zero) {
    Expression time("MaterialExpressionTime"), speed("MaterialExpressionScalarParameter"), clock("MaterialExpressionMultiply");
    speed.field("DefaultValue",PropKind::Float,3.f);
    speed.field("ParameterName",PropKind::Name,names().make("SpeedMultiplier"));
    clock.pin("A",&time);
    clock.pin("B",&speed);
    Expression first("MaterialExpressionConstant"), second("MaterialExpressionConstant"), zero("MaterialExpressionConstant");
    first.field("R",PropKind::Float,.7f);
    second.field("R",PropKind::Float,.2f);
    for (const bool cosine : {true,false}) {
        Expression wave(cosine ? "MaterialExpressionCosine" : "MaterialExpressionSine"), choice("MaterialExpressionIf");
        wave.pin("Input",&clock);
        wave.field("Period",PropKind::Float,20.f);
        choice.pin("A",&wave);
        choice.pin("B",&zero);
        choice.pin("AGreaterThanB",&first);
        choice.pin("AEqualsB",&first);
        choice.pin("ALessThanB",&second);
        Expression base("Material");
        base.pin("EmissiveColor",&choice);
        Object* all[]={&time,&wave};
        Property one;
        one.kind=ObjKind::Property;
        one.pk=PropKind::Object;
        one.elem_size=sizeof(Object*);
        base.field("Expressions",PropKind::Array,ScriptArray{all,2,2});
        base.fields.back().ref=&one;
        const auto p=Compiler(&base).compile(MaterialBlend::Opaque);
        // Only a graph with a Cosine is a screen: a lamp that blinks by a Sine stays refused.
        CHECK_EQ(p.complete(),cosine);
        if (!cosine) { CHECK(p.error.find("unsupported")!=std::string::npos); continue; }
        const auto out=bake(p,[](Object*) { return TextureData{}; },4);
        CHECK(out.valid);
        CHECK_NEAR(out.solid[0],.7f,1e-5f);

        // A wave over the surface is not one picture.
        Expression place("MaterialExpressionTextureCoordinate");
        Expression ripple("MaterialExpressionCosine"), sea("Material");
        ripple.pin("Input",&place);
        sea.pin("EmissiveColor",&ripple);
        all[1]=&ripple;
        sea.field("Expressions",PropKind::Array,ScriptArray{all,2,2});
        sea.fields.back().ref=&one;
        CHECK(!Compiler(&sea).compile(MaterialBlend::Opaque).complete());
    }
}

TEST(me_material_graph_atomic_pins_cycles_and_limits) {
    Expression literal("MaterialExpressionConstant"), cycle("MaterialExpressionOneMinus");
    cycle.pin("Input",&cycle);
    for (bool bad_alpha : {false,true}) {
        Expression base("Material");
        base.pin("DiffuseColor",bad_alpha ? &literal : &cycle);
        base.pin("Opacity",bad_alpha ? &cycle : &literal);
        auto p=Compiler(&base).compile(MaterialBlend::Translucent);
        CHECK(p.error.find("cyclic graph")!=std::string::npos);
        CHECK(p.alpha_error==bad_alpha && p.color_error!=bad_alpha);
        CHECK((p.color>=0)==bad_alpha && (p.alpha<0)==bad_alpha);
        CHECK_EQ(p.code.size(),1u);
        CHECK(!bake(p,[](Object*) { return TextureData{}; },4).valid);
    }
    Expression masked("Material");
    masked.pin("OpacityMask",&cycle);
    masked.pin("EmissiveColor",&cycle);
    auto mask=Compiler(&masked).compile(MaterialBlend::Masked);
    CHECK(mask.alpha_error && mask.color_error && mask.code.empty());

    // A balanced tree reaches the graph limit without depending on stack size.
    std::deque<Expression> nodes;
    for (int i=0;i<513;++i)
        nodes.emplace_back(i<256 ? "MaterialExpressionAdd" : "MaterialExpressionConstant");
    for (int i=0;i<256;++i) {
        nodes[i].pin("A",&nodes[2*i+1]);
        nodes[i].pin("B",&nodes[2*i+2]);
    }
    Expression large("Material");
    large.pin("DiffuseColor",&nodes.front());
    auto p=Compiler(&large).compile(MaterialBlend::Opaque);
    CHECK(p.color_error && p.error.find("graph limit")!=std::string::npos);
    CHECK(p.code.empty());
}

TEST(me_material_graph_unlit_opacity_decal_has_no_colour_source) {
    Expression opacity("MaterialExpressionConstant"), base("DecalMaterial");
    Class material;
    material.name = names().make("Material");
    base.type.super = &material;
    opacity.field("R", PropKind::Float, .75f);
    base.field("LightingModel", PropKind::Byte, uint8_t(2));
    base.pin("Opacity", &opacity);
    const auto p = Compiler(&base).compile(MaterialBlend::Translucent);
    CHECK(p.complete() && p.alpha >= 0 && p.color >= 0);
    CHECK_EQ(p.code.at(p.alpha).value[0], .75f);
    CHECK_EQ(p.code.at(p.color).value[0], 0.f);
    base.storage[0] = 0;
    CHECK(Compiler(&base).compile(MaterialBlend::Translucent).color < 0);
    base.storage[0] = 2;
    base.pin("EmissiveColor", &opacity);
    const auto lit = Compiler(&base).compile(MaterialBlend::Translucent);
    CHECK_EQ(lit.code.at(lit.color).value[0], .75f);
}

TEST(me_material_graph_separate_emission_and_nested_opacity) {
    Expression sample("MaterialExpressionTextureSample"), inverse("MaterialExpressionOneMinus");
    Expression base("Material"), tint("MaterialExpressionConstant"), add("MaterialExpressionAdd");
    Expression emitter("MaterialExpressionMeshEmitterVertexColor"), fresnel("MaterialExpressionFresnel");
    Object mask;
    inverse.pin("Input",&sample);
    base.pin("Opacity",&inverse);
    base.pin("DiffuseColor",&tint);
    add.pin("A",&emitter);
    add.pin("B",&fresnel);
    base.pin("EmissiveColor",&add);
    Compiler compiler(&base);
    compiler.p.textures.push_back(&mask);
    int uv=compiler.p.emit({Op::Coord,0,0,0,{1,1}});
    compiler.registers[&sample]=compiler.p.emit({Op::Sample,uv,0});
    auto p=compiler.compile(MaterialBlend::Translucent);
    CHECK(p.complete() && p.error.empty() && p.control_only(&mask));
    CHECK(!p.emitter && !p.fresnel && p.trace.find("separate-emission")!=std::string::npos);
    CHECK_EQ(p.code.size(),4u);
    CHECK(!compiler.registers.count(&add) && !compiler.registers.count(&emitter));
    Expression unsupported("MaterialExpressionUnsupported"), probe("Material");
    probe.pin("DiffuseColor",&tint);
    probe.pin("EmissiveColor",&unsupported);
    auto q=Compiler(&probe).compile(MaterialBlend::Opaque);
    CHECK(q.complete() && q.error.empty() && q.trace.find("unsupported")!=std::string::npos);

    // Failed DiffuseColor must not leave a shared texture classified as control-only.
    Expression shared("Material");
    shared.pin("Opacity",&inverse);
    shared.pin("DiffuseColor",&unsupported);
    Compiler failed(&shared);
    failed.p.textures.push_back(&mask);
    int fuv=failed.p.emit({Op::Coord,0,0,0,{1,1}});
    failed.registers[&sample]=failed.p.emit({Op::Sample,fuv,0});
    auto r=failed.compile(MaterialBlend::Translucent);
    CHECK(r.color_error && !r.complete() && !r.control_only(&mask));

    // Missing master must be incomplete and rejected by bake().
    Expression not_mat("MaterialExpressionConstant");
    auto missing=Compiler(&not_mat).compile(MaterialBlend::Opaque);
    CHECK(!missing.complete() && missing.error=="missing master");
    CHECK(!bake(missing,[](Object*) { return TextureData{}; },4).valid);

    // Clamped sample with non-unit tiling must not hoist scale into vertex UVs.
    Program clamped;
    Object dummy_tex;
    clamped.textures.push_back(&dummy_tex);
    int cuv=clamped.emit({Op::Coord,0,0,0,{2.f,1.f}});
    Node snode{Op::Sample,cuv,0};
    snode.clamp_u=true;
    clamped.color=clamped.emit(snode);
    TextureData grad;
    grad.format=TextureFormat::A8R8G8B8;
    auto& gmip=grad.mips.emplace_back();
    gmip.width=gmip.height=4;
    gmip.data.resize(4*4*4,255);
    for (int y=0;y<4;++y) for (int x=0;x<4;++x) {
        uint8_t v = uint8_t(x*85);
        gmip.data[(y*4+x)*4+0]=v;
        gmip.data[(y*4+x)*4+1]=v;
        gmip.data[(y*4+x)*4+2]=v;
    }
    auto cbake=bake(clamped,[&](Object*) { return grad; },4);
    CHECK(cbake.valid && cbake.uv.u==1.f && cbake.uv.v==1.f);
}

TEST(me_material_graph_additive_light_is_emission_times_opacity) {
    // Lamp glass: the frame gets the glow times the opacity, and an unlit colour plays no part.
    Expression base("Material"), glow("MaterialExpressionConstant"), cover("MaterialExpressionConstant");
    Expression dark("MaterialExpressionConstant");
    glow.field("R",PropKind::Float,3.f);
    cover.field("R",PropKind::Float,.5f);
    dark.field("R",PropKind::Float,.1f);
    base.pin("EmissiveColor",&glow);
    base.pin("Opacity",&cover);
    base.pin("DiffuseColor",&dark);
    base.field("LightingModel",PropKind::Byte,uint8_t(2));
    auto p=Compiler(&base).compile(MaterialBlend::Additive);
    CHECK(p.complete() && !p.sheen && p.alpha<0);
    auto out=bake(p,[](Object*) { return TextureData{}; },4);
    CHECK(out.valid);
    CHECK_NEAR(out.solid[0],1.5f,1e-6f);
    CHECK_NEAR(out.peak[0],1.5f,1e-6f);

    // What the eye and the time change stays in an additive graph, and nothing bakes it by mistake.
    Expression near_("MaterialExpressionDepthBiasedAlpha"), slide("MaterialExpressionPanner");
    Expression rim("MaterialExpressionFresnel"), mirror("MaterialExpressionReflectionVector");
    near_.pin("Alpha",&cover);
    near_.pin("Bias",&cover);
    near_.field("BiasScale",PropKind::Float,500.f);
    slide.field("SpeedX",PropKind::Float,.25f);
    rim.field("Exponent",PropKind::Float,2.f);
    std::vector<Vec> reg;
    const Look look{{.6f,0,.8f,0},125,2};
    Streams uv{};
    uv[0]={.1f,.2f};
    struct { Expression* e; float x; } cases[]={{&near_,.25f},{&slide,.6f},{&rim,.25f},{&mirror,.6f}};
    for (auto& c : cases) {
        Expression live("Material");
        live.pin("EmissiveColor",&glow);
        live.pin("Opacity",c.e);
        auto q=Compiler(&live).compile(MaterialBlend::Additive);
        CHECK(q.complete() && (q.code[q.color].streams & view_input));
        CHECK(!bake(q,[](Object*) { return TextureData{}; },4).valid);
        q.evaluate(uv,{},reg,.5f,scalar(1),600,&look);
        CHECK_NEAR(reg[q.coverage][0],c.x,1e-5f);
        CHECK_NEAR(reg[q.color][0],3*c.x,1e-4f);
    }
    // Other blends keep their old reading: a neutral reflection, and no panner.
    Expression solid("Material");
    solid.pin("DiffuseColor",&mirror);
    CHECK(!(Compiler(&solid).compile(MaterialBlend::Opaque).code[0].streams & view_input));
    Expression moving("Material");
    moving.pin("DiffuseColor",&slide);
    CHECK(!Compiler(&moving).compile(MaterialBlend::Opaque).complete());
    // The still picture of a blended surface with a soft edge has the opacity that the surface has away from the edge.
    Expression soft("Material");
    soft.pin("EmissiveColor",&glow);
    soft.pin("Opacity",&near_);
    auto edge=Compiler(&soft).compile(MaterialBlend::Translucent);
    CHECK(edge.complete() && (edge.code[edge.alpha].streams & view_input));
    Settings still;
    still.still=true;
    auto away=Compiler(&soft,still).compile(MaterialBlend::Translucent);
    CHECK(away.complete() && !(streams(away,4) & view_input));
    const auto baked=bake(away,[](Object*) { return TextureData{}; },4);
    CHECK(baked.valid && baked.opacity.has_value());
    CHECK_NEAR(baked.opacity.value_or(0),.5f,1e-6f);
    // Opacity = distance / 2000, or one minus that: each has the picture of the distance where it covers most.
    Expression place("MaterialExpressionScreenPosition"), w("MaterialExpressionComponentMask"), part("MaterialExpressionMultiply");
    Expression small_("MaterialExpressionConstant"), rest("MaterialExpressionOneMinus");
    w.pin("Input",&place);
    w.field("A",PropKind::Bool,uint32_t(1));
    small_.field("R",PropKind::Float,1/2000.f);
    part.pin("A",&small_);
    part.pin("B",&w);
    rest.pin("Input",&part);
    for (auto* e : {&part,&rest}) {
        Expression surface("Material");
        surface.pin("EmissiveColor",&glow);
        surface.pin("Opacity",e);
        const auto p=fullest([&](float away) {
            still.away=away;
            return Compiler(&surface,still).compile(MaterialBlend::Translucent);
        });
        CHECK(p.complete() && p.distant);
        const auto picture=bake(p,[](Object*) { return TextureData{}; },4);
        CHECK(picture.valid);
        CHECK_NEAR(picture.opacity.value_or(0),e == &part ? .5f : .995f,1e-4f);
    }
}

TEST(me_material_graph_glow_is_added_to_the_light) {
    // Frosted office glass: a dark base and an emissive colour above one.
    Expression base("Material"), dark("MaterialExpressionConstant"), glow("MaterialExpressionConstant");
    Expression zero("MaterialExpressionConstant"), unlit("Material"), view("MaterialExpressionScreenPosition");
    dark.field("R",PropKind::Float,.1f);
    glow.field("R",PropKind::Float,1.5f);
    base.pin("DiffuseColor",&dark);
    base.pin("EmissiveColor",&glow);
    auto none=[](Object*) { return TextureData{}; };
    auto p=Compiler(&base).compile(MaterialBlend::Opaque);
    CHECK(p.complete() && p.glow>=0 && p.emission<0);
    auto lit=bake(p,none,4);
    CHECK(lit.valid && lit.solid[0]>0 && lit.solid[0]<=1);
    CHECK_NEAR(lit.solid[0]*(.5f+lit.emission),.1f*.5f+1.5f,1e-4f);
    // Without light there is nothing to add to.
    auto flat=bake(p,none,4,nullptr,0,0,scalar(1),false,false);
    CHECK(flat.valid && flat.emission==0);
    CHECK_NEAR(flat.solid[0],1.6f,1e-5f);
    // A black or view-dependent term leaves the base alone.
    for (auto* e : {&zero,&view}) {
        Expression plain("Material");
        plain.pin("DiffuseColor",&dark);
        plain.pin("EmissiveColor",e);
        auto q=Compiler(&plain).compile(MaterialBlend::Opaque);
        CHECK(q.complete() && q.glow<0);
        auto out=bake(q,none,4);
        CHECK(out.valid && out.emission==0);
        CHECK_NEAR(out.solid[0],.1f,1e-6f);
    }
    // The hue of a glow with the hue of the base is exact under any light.
    std::vector<float> d{.2f,.4f,.1f}, e{.3f,.6f,.15f};
    const float amount=fit_emission(d,e,true);
    for (float light : {0.f,.5f,2.f}) {
        CHECK_NEAR(d[0]*(light+amount),.2f*light+.3f,.02f);
        CHECK_NEAR(d[1]*(light+amount),.4f*light+.6f,.04f);
    }
    // Two looks of a button with one emission: a bright glow, a weak one, and metal that does not
    // glow. All are exact at the light of the place.
    const float bright=fit_emission(d={.7f,0,0,.6f,.6f,.6f},{1.05f,0,0,0,0,0},true,0,.69f);
    std::vector<float> weak{.7f,0,0,.6f,.6f,.6f};
    const float same=fit_emission(weak,{.14f,0,0,0,0,0},true,bright,.69f);
    CHECK_NEAR(same,bright,1e-6f);
    CHECK_NEAR(d[0]*(.69f+bright),.7f*.69f+1.05f,1e-5f);
    CHECK_NEAR(weak[0]*(.69f+bright),.7f*.69f+.14f,1e-5f);
    CHECK_NEAR(weak[3]*(.69f+bright),.6f*.69f,1e-5f);
    CHECK_NEAR(d[3],weak[3],1e-6f);
}

TEST(me_material_graph_atlas_and_vertex_light_agree) {
    // The same baker quantises both kinds of light map, so a code must give
    // the same light whether a surface reads it from an atlas or a vertex.
    CHECK_EQ(me::atlas_sample(0), 0);
    CHECK_NEAR(me::atlas_sample(255), 1, 1.e-6f);
    CHECK_NEAR(me::atlas_sample(188), .5f, .005f);
    CHECK_NEAR(me::atlas_sample(10), 10 / 255.f / 12.92f, 1.e-7f);
    MeLightMap lm;
    lm.directional.resize(1);
    for (auto& plane : lm.scales) for (float& c : plane) c = 1;
    for (unsigned i = 0; i < 256; ++i) {
        for (auto& plane : lm.directional[0]) plane = i * 0x010101u;
        vita::SceneVertex v{};
        me::vertex_light(v, lm, 0);
        uint16_t c;
        std::memcpy(&c, reinterpret_cast<uint8_t*>(&v) + 16, sizeof c);
        CHECK_NEAR(std::pow(half_to_float(c), 2.2f), me::atlas_sample(uint8_t(i)), .01f);
    }
}

TEST(me_material_graph_depth_haze_never_darkens) {
    // I_Light M_additive_dist: Clamp(ScreenPosition.w * 0.001, Min 1).
    Expression screen("MaterialExpressionScreenPosition"), scale("MaterialExpressionConstant");
    Expression one("MaterialExpressionConstant"), times("MaterialExpressionMultiply");
    Expression clamp("MaterialExpressionClamp"), haze("Material");
    scale.field("R",PropKind::Float,.001f);
    one.field("R",PropKind::Float,1.f);
    times.pin("A",&screen);
    times.pin("B",&scale);
    clamp.pin("Input",&times);
    clamp.pin("Min",&one);
    haze.pin("EmissiveColor",&clamp);
    Compiler c(&haze);
    auto whole=c.compile(MaterialBlend::Modulate);
    CHECK(whole.complete() && whole.textures.empty());
    CHECK(!depth_gain(whole));  // x and y differ from w
    auto alpha=whole;
    alpha.color=alpha.emit({Op::Mask,whole.color,8});
    auto gain=depth_gain(alpha);
    CHECK(gain.has_value());
    if (gain) {
        CHECK_NEAR(gain->slope,.001f,1e-6f);
        CHECK_NEAR(gain->start,1000.f,1.f);
    }
    auto capped=alpha;
    capped.color=capped.emit({Op::Min,alpha.color,capped.constant(2)});
    CHECK(!depth_gain(capped));
    auto darker=alpha;
    darker.color=darker.emit({Op::Multiply,alpha.color,darker.constant(.5f)});
    CHECK(!depth_gain(darker));
    vita::SceneMaterial m;
    m.flags=vita::kMaterialModulate;
    CHECK(!m.has_depth_gain());
    m.flags|=vita::SceneMaterial::kBaseTint;
    CHECK(m.has_depth_gain());
    m.texture_index=0;
    CHECK(!m.has_depth_gain());
}

TEST(me_material_graph_if_equal_division_and_append) {
    Expression base("Material"), branch("MaterialExpressionIf"), one("MaterialExpressionConstant");
    one.field("R",PropKind::Float,1.f);
    branch.pin("AGreaterThanB",&one);
    base.pin("DiffuseColor",&branch);
    auto p=Compiler(&base).compile(MaterialBlend::Opaque);
    CHECK(p.complete() && p.color>=0);
    int div=p.emit({Op::Divide,p.constant(1),p.constant(0)});
    int pair=p.emit({Op::Append,p.constant(1),p.constant(2)});
    std::vector<Vec> regs;
    p.evaluate({}, {},regs);
    if (p.color>=0) CHECK_EQ(regs.at(p.color)[0],1.f);
    CHECK_EQ(regs[div][0],0.f);
    CHECK((regs[pair]==Vec{1,2,0,0}));
}

TEST(me_material_graph_sample_addressing_tiling_and_invalid_uv) {
    TextureData t;
    t.format=TextureFormat::A8R8G8B8;
    auto& mip=t.mips.emplace_back();
    mip.width=mip.height=2;
    mip.data={0,0,0,255, 0,0,255,255, 0,255,0,255, 0,255,255,255};
    Program p;
    p.textures.push_back(nullptr);
    int uv=p.emit({Op::Coord,0,0,0,{2,3}});
    int offset=p.emit({Op::Add,uv,p.constant(.25f)});
    p.color=p.emit({Op::Sample,offset,0});
    std::vector<Vec> regs;
    auto& sample=p.code[p.color];
    sample.clamp_u=true;
    Streams coords{};
    coords[0]={1.f,-1.f/12.f};
    p.evaluate(coords,{ads::Plane(t)},regs);
    CHECK_NEAR(regs[p.color][0],1,.0001);
    CHECK_NEAR(regs[p.color][1],.5,.0001);
    sample.clamp_u=false;
    sample.clamp_v=true;
    p.evaluate(coords,{ads::Plane(t)},regs);
    CHECK_NEAR(regs[p.color][0],0,.0001);
    CHECK_NEAR(regs[p.color][1],0,.0001);
    auto load=[&](Object*) { return t; };
    auto out=bake(p,load,4);
    CHECK(out.valid && out.uv.u==1 && out.uv.v==1);
    coords[0][0]=NAN;
    CHECK(!p.evaluate(coords,{ads::Plane(t)},regs));
    CHECK(std::isnan(regs[p.color][0]));
    p.code[p.code[offset].b].value=scalar(INFINITY);
    CHECK(!bake(p,load,4).valid);
    Expression base("Material"), coord("MaterialExpressionTextureCoordinate");
    coord.field("UTiling",PropKind::Float,INFINITY);
    base.pin("DiffuseColor",&coord);
    CHECK(Compiler(&base).compile(MaterialBlend::Opaque).color_error);
}

// The corridor before the lift of Flight: bricks once per UV unit, and a paint
// mask that needs 1/0.19 units for one turn. A bake of one unit lost the paint.
TEST(me_material_graph_slow_mask_is_baked_over_its_own_period) {
    auto image=[](int w, int h, auto texel) {
        TextureData t;
        t.format=TextureFormat::A8R8G8B8;
        auto& mip=t.mips.emplace_back();
        mip.width=w; mip.height=h;
        for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
            const uint8_t v=texel(x,y);
            for (uint8_t c : {v,v,v,uint8_t(255)}) mip.data.push_back(c);
        }
        return t;
    };
    Object bricks, mask, patch;
    // Paint covers the last quarter of the mask, whatever the column.
    auto load=[&](Object* t) {
        if (t == &patch) return image(16,16,[](int x,int y) { return (x<8)!=(y<8) ? 255 : 0; });
        return t == &mask ? image(16,16,[](int,int y) { return y>=12 ? 255 : 0; })
                          : image(16,16,[](int x,int) { return x<8 ? 255 : 128; });
    };
    Program p;
    p.textures={&bricks,&mask};
    const int fine=p.emit({Op::Sample,p.emit({Op::Coord,0,0,0,{1,1}}),0});
    const int slow=p.emit({Op::Sample,p.emit({Op::Coord,0,0,0,{.19f,.19f}}),1});
    p.color=p.emit({Op::Lerp,p.select(fine,7),p.constant(0),p.select(slow,1)});
    const auto out=bake(p,load,16);
    CHECK(out.valid && !out.averaged && out.uv.channel==0);
    // Nothing but the bricks changes across, so that axis stays one unit wide.
    CHECK_NEAR(out.uv.u,1,1e-6);
    CHECK_NEAR(out.uv.v,.19,1e-6);
    CHECK_EQ(out.image.width,16);
    CHECK(out.image.height>=64 && out.image.height<=128);
    const auto plane=cooked_plane(out);
    for (float v : {.3f,1.f,2.5f,3.4f,4.3f,5.f}) {  // away from both edges: BC1 blurs one block
        const float turn=v*.19f;
        const float got=plane.sample(.25f*out.uv.u,v*out.uv.v,0);
        CHECK_NEAR(got,turn>=.75f ? 0 : 1,.05);
    }
    // A stain that is slow both ways would need 64 times the texels: the bricks keep theirs.
    auto stain=p;
    stain.textures={&bricks,&patch};
    for (auto& n : stain.code) if (n.op==Op::Coord && n.value[0]<1) n.value={.1f,.1f};
    const auto soft=bake(stain,load,16);
    CHECK(soft.valid && soft.averaged && std::string(soft.averaged)=="slow-layer");
    CHECK(soft.uv.u==1 && soft.uv.v==1 && soft.image.width==16 && soft.image.height==16);
    CHECK_NEAR(cooked_plane(soft).at(2,8,0),.5,.05);
    // The same graph at rates that divide keeps its size and its one unit.
    for (auto& n : p.code) if (n.op==Op::Coord && n.value[0]<1) n.value={4,4};
    const auto whole=bake(p,load,16);
    CHECK(whole.valid && whole.uv.u==1 && whole.uv.v==1 && whole.image.height==16);
    // No whole ratio: the slow layer is exact, the fast one at most 6% off.
    CHECK_NEAR(common_rate({1,.19f}),.19,1e-6);
    CHECK_NEAR(common_rate({1,.4f}),.2,1e-6);
    CHECK_NEAR(common_rate({.5f,1,2}),.5,1e-6);
}

// The wire mesh of the PC takes a coarser pattern with distance. The mips of the port do the same.
TEST(me_material_graph_fade_over_distance_goes_into_the_mips) {
    Expression depth("MaterialExpressionPixelDepth"), slope("MaterialExpressionConstant"), start("MaterialExpressionConstant");
    Expression product("MaterialExpressionMultiply"), sum("MaterialExpressionAdd"), fade("MaterialExpressionConstantClamp");
    Expression near("MaterialExpressionConstant"), far("MaterialExpressionConstant"), lerp("MaterialExpressionLinearInterpolate");
    slope.field("R",PropKind::Float,.0015f);
    start.field("R",PropKind::Float,-.7f);
    near.field("R",PropKind::Float,.2f);
    far.field("R",PropKind::Float,.6f);
    product.pin("A",&depth); product.pin("B",&slope);
    sum.pin("A",&product); sum.pin("B",&start);
    fade.pin("Input",&sum);
    fade.field("Min",PropKind::Float,0.f);
    fade.field("Max",PropKind::Float,1.f);
    lerp.pin("A",&near); lerp.pin("B",&far); lerp.pin("Alpha",&fade);
    Expression base("Material");
    base.pin("Opacity",&lerp);
    CHECK(Compiler(&base).compile(MaterialBlend::Translucent).alpha_error);
    const auto opacity=[](const Program& p) {
        std::vector<Vec> reg;
        CHECK(p.complete() && p.fades && p.alpha>=0 && p.evaluate({},{},reg));
        return reg.at(p.alpha)[0];
    };
    const auto pc=[](float d) { return .2f+.4f*std::clamp(.0015f*d-.7f,0.f,1.f); };
    for (float d : {0.f,400.f,800.f,2000.f}) {
        Settings settings;
        settings.depth=d;
        CHECK_NEAR(opacity(Compiler(&base,settings).compile(MaterialBlend::Translucent)),pc(d),1e-5);
    }
    // One turn of the image is 64 units long: a texel of the first mip is as large as a pixel at 240 units.
    const auto plain=[](float a) {
        Result r;
        r.valid=true;
        r.image=encode_linear_bc1("fade",std::vector<float>(128*128*3,.5f),128,128);
        pack_alpha(r.image,std::vector<float>(128*128,a));
        return r;
    };
    auto fading=plain(.2f), longer=fading;
    const auto again=[&](const Program& p) { return plain(opacity(p)); };
    fade_mips(&base,MaterialBlend::Translucent,64,fading,again);
    fade_mips(&base,MaterialBlend::Translucent,75,longer,again);
    for (size_t i=0;i<fading.image.mips.size();++i) {
        std::vector<uint8_t> bytes;
        std::string err;
        CHECK(decode_texture_mip(fading.image.mips[i],fading.image.format,&bytes,&err));
        CHECK_NEAR(bytes.at(3)/255.f,i ? pc(240.f*(1<<i)) : .2f,.004);
        CHECK(longer.image.mips[i].data==fading.image.mips[i].data);
    }
    RenderMesh panel;
    panel.num_tex_coords=1;
    for (auto [x,y] : {std::pair{0.f,0.f},{100.f,0.f},{0.f,100.f},{100.f,100.f}}) {
        auto& v=panel.vertices.emplace_back();
        v.pos={x,5,y}; v.u=x/50; v.v=y/50;
    }
    panel.indices={0,1,2,2,1,3};
    CHECK_NEAR(uv_length(panel,0,6,0),50,1e-3);

    // The wire turns 30 times per unit and a stain once: the image is one turn of the wire.
    const auto image=[](auto texel) {
        TextureData t;
        t.format=TextureFormat::A8R8G8B8;
        auto& mip=t.mips.emplace_back();
        mip.width=mip.height=16;
        for (int y=0;y<16;++y) for (int x=0;x<16;++x) for (int k=0;k<4;++k) mip.data.push_back(texel(x,y));
        return t;
    };
    Object wire, stain;
    const auto load=[&](Object* t) {
        return t==&wire ? image([](int x,int) { return uint8_t(x<4 ? 255 : 0); })
                        : image([](int x,int y) { return uint8_t((x<8)!=(y<8) ? 255 : 0); });
    };
    Program q;
    q.fades=true;
    q.textures={&wire,&stain};
    q.alpha=q.select(q.emit({Op::Sample,q.emit({Op::Coord,0,0,0,{30,30}}),0}),1);
    q.color=q.select(q.emit({Op::Sample,q.emit({Op::Coord,0,0,0,{1,1}}),1}),7);
    const auto out=bake(q,load,16);
    CHECK(out.valid && out.averaged && std::string(out.averaged)=="slow-layer");
    CHECK(out.uv.u==30 && out.uv.v==30 && out.image.width==16 && out.image.height==16);
    const auto plane=cooked_plane(out);
    CHECK_NEAR(plane.at(1,8,3),1,.02);
    CHECK_NEAR(plane.at(12,8,3),0,.02);
    CHECK_NEAR(plane.at(1,8,0),.5,.05);
    // With the coarser pattern the image is one turn of that, and two of the wire.
    const int coarse=q.select(q.emit({Op::Sample,q.emit({Op::Coord,0,0,0,{15,15}}),0}),1);
    q.alpha=q.emit({Op::Lerp,q.alpha,coarse,q.constant(0)});
    const auto both=bake(q,load,16);
    CHECK(both.valid && both.uv.u==15 && both.image.width==16);  // nothing changes along v
    const auto two=cooked_plane(both);
    for (int x : {0,1,8,9}) CHECK_NEAR(two.at(x,8,3),x%8<2,.02);
    CHECK_NEAR(two.at(5,8,3),0,.02);
}

TEST(me_material_graph_coordinate_lines_follow_products_and_pairs) {
    Program p;
    const int uv=p.emit({Op::Coord,1,0,0,{2,3}});
    const int pair=p.emit({Op::Append,p.emit({Op::Multiply,p.select(uv,2),p.constant(.5f)}),
                                      p.emit({Op::Add,p.select(uv,1),p.constant(.25f)})});
    const auto l=lines(p,pair);
    CHECK(l && (*l)[0].channel==1 && (*l)[1].channel==1);
    CHECK((*l)[0].u==0 && (*l)[0].v==1.5f && (*l)[1].u==2 && (*l)[1].v==0 && (*l)[1].offset==.25f);
    CHECK(!lines(p,p.emit({Op::Multiply,uv,uv})));
}

// A BSP vertex of the PC has one texture coordinate (count 1 at 0x00be1dfe), and the vertex factory gives the last one to each
// higher channel (0x00f80311 to 0x00f80389). A material that asks for UV1 gets UV0 there, never the light map coordinate.
TEST(me_material_graph_bsp_has_one_texture_coordinate) {
    Object columns, rows, checks;
    const auto load=[&](Object* t) {
        TextureData data;
        data.format=TextureFormat::A8R8G8B8;
        auto& mip=data.mips.emplace_back();
        mip.width=mip.height=16;
        for (int i=0;i<256;++i) {
            const bool left=i%16<8, top=i/16<8;
            const uint8_t v=(t==&rows ? top : t==&columns ? left : left!=top) ? 255 : 0;
            for (uint8_t c : {v,v,v,uint8_t(255)}) mip.data.push_back(c);
        }
        return data;
    };
    // One layer on UV1 repeats on UV0 at its own rate.
    Program one;
    one.textures={&columns};
    one.color=one.select(one.emit({Op::Sample,one.emit({Op::Coord,1,0,0,{2,3}}),0}),7);
    const auto wall=bake(one,load,16);
    CHECK(wall.valid && !wall.averaged);
    CHECK_EQ(wall.uv.channel,0);
    CHECK(wall.uv.u==2 && wall.uv.v==3);
    // Two layers that ask for two channels lie on each other, and none is averaged.
    Program two;
    two.textures={&columns,&rows};
    const int a=two.select(two.emit({Op::Sample,two.emit({Op::Coord,0,0,0,{1,1}}),0}),7);
    const int b=two.select(two.emit({Op::Sample,two.emit({Op::Coord,1,0,0,{1,1}}),1}),7);
    two.color=two.emit({Op::Multiply,a,b});
    const auto both=bake(two,load,16);
    CHECK(both.valid && !both.averaged);
    CHECK_EQ(both.uv.channel,0);
    if (both.valid && !both.image.mips.empty()) {
        const auto plane=cooked_plane(both);
        CHECK_NEAR(plane.at(2,2,0),1,.02);
        CHECK_NEAR(plane.at(13,2,0),0,.02);
        CHECK_NEAR(plane.at(2,13,0),0,.02);
        CHECK_NEAR(plane.at(13,13,0),0,.02);
    }
    // A coordinate made of both channels is a multiple of the one that is there.
    Program sum;
    sum.textures={&checks};
    sum.color=sum.select(sum.emit({Op::Sample,sum.emit({Op::Add,sum.emit({Op::Coord,0,0,0,{1,1}}),sum.emit({Op::Coord,1,0,0,{1,1}})}),0}),7);
    const auto twice=bake(sum,load,16);
    CHECK(twice.valid && !twice.averaged && twice.uv.channel==0);
    CHECK(twice.uv.u==1 && twice.uv.v==1);  // the image holds both turns
    if (twice.valid && !twice.image.mips.empty()) {
        const auto plane=cooked_plane(twice);
        CHECK_NEAR(plane.at(2,2,0),0,.02);
        CHECK_NEAR(plane.at(6,2,0),1,.02);
        CHECK_NEAR(plane.at(10,2,0),0,.02);
        CHECK_NEAR(plane.at(2,6,0),1,.02);
    }

    // The same rule for a picture that no graph bakes. A mesh keeps its own channels.
    MaterialInfo info;
    info.diffuse_uv=MaterialCoordinates{1,.5f,.25f};
    CHECK_EQ(coordinates(info,nullptr).channel,0);
    CHECK(coordinates(info,nullptr).u==.5f && coordinates(info,nullptr).v==.25f);
    RenderMesh mesh;
    mesh.num_tex_coords=2;
    CHECK_EQ(coordinates(info,&mesh).channel,1);
    CHECK_EQ(coordinate_count(nullptr),1);
    CHECK_EQ(coordinate_count(&mesh),2);
}

// A mesh without a chart tiles on UV0 and adds a stain on UV1. The stain becomes its mean, the paint and the tiles stay.
TEST(me_material_graph_second_uv_is_averaged_without_a_chart) {
    Object tiles, stain;
    RenderMesh mesh;
    mesh.num_tex_coords=2;
    mesh.vertices.resize(3);
    mesh.vertices[1].u=mesh.vertices[2].v=2;
    mesh.vertices[1].u2=mesh.vertices[2].v2=1.5f;  // outside of a chart
    mesh.indices={0,1,2};
    auto load=[&](Object* t) {
        TextureData data;
        data.format=TextureFormat::A8R8G8B8;
        auto& mip=data.mips.emplace_back();
        mip.width=mip.height=4;
        for (int i=0;i<16;++i) {
            const uint8_t v=t==&stain ? (i%4<2 ? 0 : 255) : (i<8 ? 255 : 0);
            for (uint8_t c : {v,v,v,uint8_t(255)}) mip.data.push_back(c);
        }
        return data;
    };
    Program p;
    p.textures={&tiles,&stain};
    const int a=p.emit({Op::Sample,p.emit({Op::Coord,0,0,0,{1,1}}),0});
    const int b=p.emit({Op::Sample,p.emit({Op::Coord,1,0,0,{1,1}}),1});
    const int blue=p.emit({Op::Constant,0,0,0,{0,.5f,1,1},3});
    p.color=p.emit({Op::Multiply,blue,p.emit({Op::Multiply,p.select(a,7),p.select(b,7)})});
    const auto out=bake(p,load,4,&mesh,0,3);
    CHECK(out.valid && out.averaged && out.uv.channel==0);
    const auto plane=cooked_plane(out);
    CHECK_NEAR(plane.at(0,0,0),0,.02);
    CHECK_NEAR(plane.at(0,0,1),.25,.05);  // BC1 fit of a block that is half black
    CHECK_NEAR(plane.at(3,0,2),.5,.03);
    CHECK_NEAR(plane.at(0,3,2),0,.02);
    // A uniform mask can have a higher UV rate than the picture. Its frequency
    // must not cause the baker to discard the actual pattern.
    auto high=p;
    high.code[high.code[b].a].value={4,4};
    const auto exact=bake(high,[&](Object* t) {
        auto image=load(t);
        if (t==&stain) image.mips.front().data.assign(64,255);
        return image;
    },4,&mesh,0,3);
    CHECK(exact.valid && !exact.averaged && exact.uv.channel==0);
    const auto pattern=cooked_plane(exact);
    CHECK_NEAR(pattern.at(0,0,2),1,.03);
    CHECK_NEAR(pattern.at(0,3,2),0,.03);
    // A cutout that needs both cannot lose one of them.
    p.masked=true;
    p.alpha=p.emit({Op::Multiply,p.select(a,1),p.select(b,1)});
    CHECK(!bake(p,load,4,&mesh,0,3).valid);
}

// A Runner Vision material keeps its own paint while it is not lit.
TEST(me_material_graph_runner_vision_keeps_the_authored_paint) {
    Expression strength("MaterialExpressionScalarParameter"), paint("MaterialExpressionConstant3Vector");
    Expression base("MaterialExpressionMultiply"), grey("MaterialExpressionConstant"), red("MaterialExpressionConstant");
    Expression lit("MaterialExpressionMultiply"), mix("MaterialExpressionLinearInterpolate");
    Expression glow("MaterialExpressionMultiply"), half("MaterialExpressionMultiply"), material("Material");
    strength.field("ParameterName",PropKind::Name,names().make("LOI_Strength"));
    strength.field("DefaultValue",PropKind::Float,1.f);
    paint.field("G",PropKind::Float,.5f);
    grey.field("R",PropKind::Float,.5f);
    red.field("R",PropKind::Float,1.f);
    base.pin("A",&paint); base.pin("B",&grey);
    lit.pin("A",&base); lit.pin("B",&red);
    mix.pin("A",&base); mix.pin("B",&lit); mix.pin("Alpha",&strength);
    half.pin("A",&mix); half.pin("B",&strength);
    glow.pin("A",&half); glow.pin("B",&grey);
    material.pin("DiffuseColor",&mix);
    material.pin("EmissiveColor",&glow);
    const auto p=Compiler(&material).compile(MaterialBlend::Opaque);
    CHECK(p.complete() && p.color>=0 && p.glow<0);
    const auto out=bake(p,[](Object*) { return TextureData{}; },4);
    CHECK(out.valid);
    CHECK_NEAR(out.solid[0],0,1e-6);
    CHECK_NEAR(out.solid[1],.25,1e-6);
}

// The red of a gun that she can take: the emission of every weapon of the game has this graph.
TEST(me_material_loi_glow_reads_the_red_of_a_weapon) {
    Class texture_type;
    texture_type.name=names().make("Texture2D");
    Object paint, shine;
    paint.cls=shine.cls=&texture_type;
    Expression uv("MaterialExpressionTextureCoordinate"), other("MaterialExpressionTextureCoordinate");
    uv.field("CoordinateIndex",PropKind::Int,2);
    Expression d("MaterialExpressionTextureSample"), s("MaterialExpressionTextureSample");
    d.field("Texture",PropKind::Object,&paint); d.pin("Coordinates",&uv);
    s.field("Texture",PropKind::Object,&shine); s.pin("Coordinates",&uv);
    Expression five("MaterialExpressionConstant"), red("MaterialExpressionConstant3Vector");
    five.field("R",PropKind::Float,5.f);
    red.field("R",PropKind::Float,1.f);
    Expression strength("MaterialExpressionScalarParameter"), clamp("MaterialExpressionConstantClamp");
    strength.field("ParameterName",PropKind::Name,names().make("LOI_Strength"));
    clamp.pin("Input",&strength);
    Expression bright("MaterialExpressionMultiply"), tinted("MaterialExpressionMultiply");
    Expression half("MaterialExpressionMultiply"), glow("MaterialExpressionAdd"), material("Material");
    bright.pin("A",&s); bright.pin("B",&five);
    tinted.pin("A",&bright); tinted.pin("B",&red);
    half.pin("A",&tinted); half.pin("B",&clamp);
    glow.pin("A",&half); glow.pin("B",&half);
    material.pin("DiffuseColor",&d);
    material.pin("EmissiveColor",&glow);
    MaterialInfo info;
    info.material=&material;
    info.texture=&paint;
    CHECK(!me_loi_glow(info).texture);  // no strength parameter, no light
    info.has_loi_strength=true;
    auto light=me_loi_glow(info);
    CHECK(light.texture==&shine);
    CHECK_EQ(light.colour[0],10.f);
    CHECK_EQ(light.colour[1],0.f);
    CHECK_EQ(light.colour[2],0.f);
    // A vertex keeps one coordinate pair, the one of the paint.
    Expression moved("MaterialExpressionTextureSample"), once("MaterialExpressionMultiply"), elsewhere("Material");
    moved.field("Texture",PropKind::Object,&shine); moved.pin("Coordinates",&other);
    once.pin("A",&moved); once.pin("B",&clamp);
    elsewhere.pin("DiffuseColor",&d); elsewhere.pin("EmissiveColor",&once);
    info.material=&elsewhere;
    CHECK(!me_loi_glow(info).texture);
    // A light that is always on is not this one.
    Expression lamp("Material");
    lamp.pin("DiffuseColor",&d); lamp.pin("EmissiveColor",&bright);
    info.material=&lamp;
    CHECK(!me_loi_glow(info).texture);
}

// The lamps of the Flight office are switched off by an instance colour that has no parameter name.
TEST(me_material_graph_instance_colour_without_a_parameter_name) {
    for (const char* key : {"None","Tint"}) {
        const Name name=std::strcmp(key,"None") ? names().make(key) : Name{};
        Expression glow("MaterialExpressionVectorParameter"), base("Material");
        glow.field("ParameterName",PropKind::Name,name);
        glow.field("DefaultValue",PropKind::Struct,std::array<float,4>{.19f,.84f,.05f,1});
        base.pin("EmissiveColor",&glow);

        struct Row { Name name; std::array<float,4> value; } row{name,{0,0,.25f,1}};
        ScriptStruct type;
        Property row_name, row_value, inner;
        type.kind=ObjKind::ScriptStruct;
        row_name.name=names().make("ParameterName");
        row_name.pk=PropKind::Name;
        row_name.elem_size=sizeof(Name);
        row_value.name=names().make("ParameterValue");
        row_value.pk=PropKind::Struct;
        row_value.offset=offsetof(Row,value);
        row_value.elem_size=sizeof row.value;
        type.own_props={&row_name,&row_value};
        inner.kind=ObjKind::Property;
        inner.pk=PropKind::Struct;
        inner.elem_size=sizeof(Row);
        inner.ref=&type;
        Expression instance("MaterialInstance");
        instance.field("Parent",PropKind::Object,static_cast<Object*>(&base));
        instance.field("VectorParameterValues",PropKind::Array,ScriptArray{&row,1,1});
        instance.fields.back().ref=&inner;

        const auto p=Compiler(&instance).compile(MaterialBlend::Opaque);
        if (p.color < 0) { CHECK(false); continue; }
        const auto& c=p.code[p.color].value;
        CHECK_NEAR(c[0],0,1e-6);
        CHECK_NEAR(c[1],0,1e-6);
        CHECK_NEAR(c[2],.25,1e-6);
    }
}

TEST(me_material_graph_glow_without_a_colour_takes_no_light) {
    Expression glow("MaterialExpressionConstant"), paint("MaterialExpressionConstant");
    Expression screen("Material"), lamp("Material"), wall("Material"), nothing("Material");
    screen.pin("EmissiveColor",&glow);
    lamp.pin("EmissiveColor",&glow);
    lamp.pin("DiffuseColor",&paint);
    wall.pin("DiffuseColor",&paint);
    CHECK(diffuse::only_emits(&screen));
    CHECK(!diffuse::only_emits(&lamp) && !diffuse::only_emits(&wall) && !diffuse::only_emits(&nothing));
}

TEST(me_material_graph_names_a_texture_that_is_not_a_colour) {
    auto texture=[](const char* name, uint8_t packing, bool srgb) {
        auto t=std::make_unique<Expression>("Texture2D");
        t->name=names().make(name);
        t->field("CompressionSettings",PropKind::Byte,packing);
        t->field("SRGB",PropKind::Bool,uint32_t(srgb));
        t->fields.back().bool_mask=1;
        return t;
    };
    auto why=[&](const char* name, uint8_t packing, bool srgb) {
        const char* w=diffuse::not_a_colour(texture(name,packing,srgb).get());
        return std::string(w ? w : "colour");
    };
    CHECK(why("T_Wall_01_D",0,true)=="colour");
    CHECK(why("T_CardboardBoxes_02_D_White",0,true)=="colour");
    CHECK(why("T_Painting_02_D_s",0,true)=="colour");
    CHECK(why("T_Painting_02_D_n",0,true)=="colour");
    CHECK(why("T_Wall_D_White_N",0,true)=="normal-map");
    CHECK(why("T_Painting_02_D_n",1,true)=="normal-map");
    CHECK(why("T_Painting_02_D_n",0,false)=="linear-data");
    CHECK(why("T_Wall_01_D",1,true)=="normal-map");
    CHECK(why("T_BarbedWire_01_N",0,true)=="normal-map");
    CHECK(why("T_Data",0,false)=="linear-data");
    // The statues of the Flight plaza were drawn with their occlusion.
    CHECK(why("T_OfficeDoor_01_AO",0,true)=="mask");
    CHECK(why("T_BricksLarge_01_M",0,true)=="mask");
    CHECK(!diffuse::not_a_colour(nullptr));
}

TEST(me_material_graph_solid_vertex_light_and_clipped_coverage) {
    Program p;
    p.color=p.emit({Op::Constant,0,0,0,{-.4f,.25f,.5f},3});
    p.alpha=p.constant(.15f);
    auto load=[](Object*) { return TextureData{}; };
    auto solid=bake(p,load,4);
    CHECK(solid.valid && solid.image.mips.empty() && solid.solid[0]==0);
    auto lit=bake(p,load,4,nullptr,0,0,scalar(.5f),true);
    CHECK(lit.valid && lit.opacity && lit.image.format==TextureFormat::DXT1);
    CHECK(lit.image.srgb && lit.image.width==4 && lit.image.height==4);
    auto plane=cooked_plane(lit);
    CHECK_NEAR(vita::xbox_gamma_to_linear(plane.pixels.at(1)/255.f),.25,.025);
    CHECK_NEAR(*lit.opacity,.15,1e-6);
    p.masked=true;
    p.clip=.3f;
    for (float a : {.15f,.3f,.65f,1.f}) {
        p.code[p.alpha].value=scalar(a);
        auto masked=bake(p,load,4);
        CHECK_NEAR(cooked_plane(masked).at(0,0,3),.5+(a-.3)*.5/.7,.004);  // a straight line through the clip
    }
    auto image=encode_linear_bc1("wide",std::vector<float>(16*8*3,.5f),16,8);
    std::vector<float> alpha(16*8);
    for (int i=0;i<16*8;++i) alpha[i]=i%16<8 ? .2f : .8f;
    pack_alpha(image,alpha);
    CHECK_EQ(image.mips.size(),2u);
    for (auto& m : image.mips) {
        std::vector<uint8_t> bytes;
        std::string err;
        CHECK(decode_texture_mip(m,image.format,&bytes,&err));
        CHECK_NEAR(bytes.at(3)/255.f,.2,.004);
        CHECK_NEAR(bytes.back()/255.f,.8,.004);
    }
}

// The second pass of the encoder can put the endpoints of a nearly plain block far away.
TEST(me_material_graph_p1_display_requires_a_timed_emissive_surface) {
    Expression light("MaterialExpressionConstant3Vector"), display("Material");
    display.pin("EmissiveColor",&light);
    Program p;
    p.timed=p.fresnel=true;
    const auto cap=[&] { return display_limit(&display,MaterialBlend::Opaque,p,128); };
    CHECK_EQ(cap(),256);
    CHECK_EQ(display_limit(&display,MaterialBlend::Opaque,p,256),256);
    CHECK_EQ(display_limit(&display,MaterialBlend::Translucent,p,128),128);
    p.film=&display;
    CHECK_EQ(cap(),128);
    p.film=nullptr;
    p.timed=false;
    CHECK_EQ(cap(),128);
    p.timed=true;
    p.fresnel=false;
    CHECK_EQ(cap(),128);
    p.fresnel=true;
    display.pin("DiffuseColor",&light);
    CHECK_EQ(cap(),128);
}

TEST(me_bc1_nearly_plain_block_keeps_its_colour) {
    uint8_t px[16][3];
    for (int i=0;i<16;++i) for (int k=0;k<3;++k) px[i][k]=uint8_t(k==0 ? 213 : k==1 ? 216 : 218);
    for (int i : {0,5}) { ++px[i][1]; ++px[i][2]; }
    ++px[5][0];
    for (int i : {10,15}) ++px[i][0];
    TextureMip mip;
    mip.width=mip.height=4;
    mip.data.resize(8);
    encode_bc1_block(px,mip.data.data());
    std::vector<uint8_t> rgba;
    std::string error;
    CHECK(decode_texture_mip(mip,TextureFormat::DXT1,&rgba,&error));
    for (int i=0;i<16;++i) for (int k=0;k<3;++k)
        CHECK(std::abs(int(rgba[4*i+k])-int(px[i][k])) <= 8);
}

TEST(me_material_graph_colour_mask_keeps_its_texels_on_a_small_chart_island) {
    Object decal, metal;
    Program p;
    p.textures = {&decal, &metal};
    const int mask = p.select(p.emit({Op::Sample, p.emit({Op::Coord,1,0,0,{1,1}}),0}),1);
    const int base = p.select(p.emit({Op::Sample, p.emit({Op::Coord,0,0,0,{1,1}}),1}),7);
    const int paint = p.emit({Op::Lerp,p.constant(0),p.constant(1),mask});
    p.color = p.emit({Op::Multiply,base,paint});
    const auto load = [&](Object* t) {
        TextureData data;
        data.format = TextureFormat::A8R8G8B8;
        auto& m = data.mips.emplace_back();
        m.width = m.height = 16;
        for (int i = 0; i < 256; ++i) {
            const uint8_t c = t == &metal || (i & 1) ? 255 : 0;
            m.data.insert(m.data.end(), {c,c,c,255});
        }
        return data;
    };
    RenderMesh mesh;
    mesh.num_tex_coords = 2;
    mesh.vertices.resize(3);
    mesh.vertices[1].u2 = mesh.vertices[2].v2 = 1;
    mesh.indices = {0,1,2};
    for (int shrink : {1,2,4,8}) {
        mesh.vertices[1].u = mesh.vertices[2].v = 1.f / shrink;
        const auto image = bake(p,load,16,&mesh,0,3);
        CHECK(image.valid && image.uv.channel == 0);
        CHECK_EQ(image.image.width, 16 * shrink);
        CHECK_EQ(image.image.height, 16 * shrink);
        if (image.image.width != 16 * shrink) continue;
        const ads::Plane plane(image.image);
        for (int x = 0; x < 12; ++x) CHECK_NEAR(plane.at(x,1,0), x & 1, .02);
    }
    // Leave the resolution of opacity and vertex-lit colours alone.
    p.alpha = mask;
    CHECK_EQ(bake(p,load,16,&mesh,0,3).image.width, 16);
    p.alpha = -1;
    CHECK_EQ(bake(p,load,16,&mesh,0,3,scalar(1),true).image.width, 16);
    // A disconnected mask cannot raise the size of the live program.
    p.color = base;
    CHECK_EQ(bake(p,load,16,&mesh,0,3).image.width, 16);
}

TEST(me_material_graph_promoted_chart_keeps_both_layers_at_the_largest_clear_size) {
    Object tiles, stain;
    Program p;
    p.textures = {&tiles, &stain};
    const int a = p.emit({Op::Sample,p.emit({Op::Coord,0,0,0,{1,1}}),0});
    const int b = p.emit({Op::Sample,p.emit({Op::Coord,1,0,0,{1,1}}),1});
    p.color = p.emit({Op::Multiply,p.select(a,7),p.select(b,7)});
    auto load = [](Object*) {
        TextureData image;
        image.format = TextureFormat::A8R8G8B8;
        auto& m = image.mips.emplace_back();
        m.width = m.height = 4;
        for (int i = 0; i < 16; ++i) m.data.insert(m.data.end(), 4, i < 8 ? 255 : 0);
        return image;
    };
    RenderMesh mesh;
    mesh.num_tex_coords = 2;
    mesh.lightmap_channel = 0;
    mesh.vertices.resize(6);
    mesh.indices = {0,1,2,3,4,5};
    mesh.vertices[1].u = mesh.vertices[2].v = 1;
    for (int i = 3; i < 6; ++i) mesh.vertices[i].v2 = .75f;
    // The second triangle overlaps the first near the origin. A texel centre
    // only lands in the overlap at the finer resolutions.
    auto bake_at = [&](int limit, float extent) {
        mesh.vertices[4].u = mesh.vertices[5].v = extent;
        return bake(p,load,limit,&mesh,0,6);
    };
    for (int best : {128,256}) {
        const float extent = .75f/best;
        const auto reference = bake_at(best,extent);
        CHECK(reference.valid && !reference.averaged);
        CHECK_EQ(reference.chart_request,0);
        for (int request = 2*best; request <= 512; request *= 2) {
            const auto out = bake_at(request,extent);
            CHECK(out.valid && !out.averaged && out.uv.channel == 0);
            CHECK_EQ(out.chart_request,request);
            CHECK_EQ(out.image.width,best);
            CHECK_EQ(out.image.height,best);
            CHECK(out.image.mips.at(0).data == reference.image.mips.at(0).data);
        }
    }
    const auto conflict = bake_at(512, .75f/64);
    CHECK_EQ(conflict.chart_request,0);
    CHECK(conflict.valid && conflict.averaged && std::string(conflict.averaged) == "second-UV");
}

TEST(me_material_graph_detail_chart_assigns_a_shared_edge_once) {
    RenderMesh mesh;
    mesh.num_tex_coords = 2;
    mesh.vertices.resize(6);
    mesh.vertices[1].u = mesh.vertices[3].u = mesh.vertices[4].u = 1;
    mesh.vertices[2].v = mesh.vertices[4].v = mesh.vertices[5].v = 1;
    for (int i = 3; i < 6; ++i) mesh.vertices[i].u2 = 1;
    mesh.indices = {0,1,2,3,4,5};
    const auto raster = [&] { return chart(mesh,0,6,0,8,8,nullptr,{0,0},{1,1},false,false,true); };
    const auto rows = raster();
    CHECK_EQ(rows.size(), 64u);
    if (rows.empty()) return;
    CHECK_EQ(rows.front()[1][0], 0);
    CHECK_EQ(rows.back()[1][0], 1);
    std::reverse(mesh.indices.begin(), mesh.indices.end());
    CHECK(raster() == rows);
    mesh.vertices[4].u = mesh.vertices[4].v = 0;
    CHECK(raster().empty());
}

TEST(me_material_graph_chart_rejects_conflicting_attributes) {
    RenderMesh mesh;
    mesh.num_tex_coords=2;
    mesh.vertices.resize(6);
    mesh.vertices[1].u=mesh.vertices[4].u=1;
    mesh.vertices[2].v=mesh.vertices[5].v=1;
    mesh.indices={0,1,2,3,4,5};
    mesh.vertex_colors.assign(6,0xffffffff);
    std::vector<Vec> colors;
    CHECK(!chart(mesh,0,6,0,8,8,&colors).empty());
    mesh.vertex_colors[3]=0;
    CHECK(chart(mesh,0,6,0,8,8,&colors).empty());
    mesh.vertices[3].u2=.5f;
    CHECK(chart(mesh,0,6,0,8,8).empty());
    for (float value : {-1.f,1.1f,INFINITY,NAN}) {
        mesh.vertices[1].u=value;
        CHECK(chart(mesh,0,3,0,8,8).empty());
        CHECK(!chart(mesh,3,3,0,8,8).empty());
    }
}

TEST(me_material_graph_StaticSwitchParameter_child_false_and_inherited_mask) {
    const params::Guid id{10,20,30,40};
    const Name key{23,0};
    auto table = [](std::vector<uint32_t> words) {
        std::vector<uint8_t> data(4*words.size());
        std::memcpy(data.data(),words.data(),data.size());
        return data;
    };
    auto child = table({0,0,0,0,10,20,30,40});
    const auto parent = table({0,0,1,1,10,20,30,40});
    auto select = [&] {
        return params::inherited(2,[&](size_t i) {
            return params::static_entry({key},i ? parent : child,id,key,false,true);
        });
    };
    CHECK_EQ(select(),1);
    child = table({0,0,0,1,10,20,30,40});
    CHECK_EQ(select(),0);
    child = table({0,0,0,1,10,20,30,41});
    CHECK_EQ(select(),1);
    CHECK_EQ(params::static_entry({Name{24,0}},parent,id,key,false,true),-1);
    auto mask = table({0,0,0,1,0,1,1,10,20,30,40});
    CHECK_EQ(params::static_entry({key},mask,id,key,true,true),10);
}

TEST(me_material_graph_pin_masks_lerp_and_desaturation) {
    Program p;
    int v=p.emit({Op::Constant,0,0,0,{.1f,.2f,.3f,.4f},4});
    int r=p.select(v,1), g=p.select(v,2), b=p.select(v,4), a=p.select(v,8);
    int sum=p.emit({Op::Add,r,g});
    int product=p.emit({Op::Multiply,sum,p.constant(2)});
    int mix=p.emit({Op::Lerp,product,b,p.emit({Op::Invert,a})});
    int clamped=p.emit({Op::Clamp,mix,p.constant(0),p.constant(.4f)});
    int gray=p.emit({Op::Desaturate,v,p.constant(1),0,{.3f,.59f,.11f}});
    int dot=p.emit({Op::Dot,p.emit({Op::Append,r,g}),p.select(v,12)});
    std::vector<Vec> regs;
    p.evaluate({}, {},regs);
    CHECK_NEAR(regs[mix][2],.42f,1e-6);
    CHECK_NEAR(regs[clamped][1],.4f,1e-6);
    CHECK_NEAR(regs[gray][0],.181f,1e-6);
    CHECK_EQ(regs[gray][0],regs[gray][2]);
    CHECK_NEAR(regs[dot][0],.11f,1e-6);
}

TEST(me_material_graph_glass_coverage_and_fresnel) {
    Program p;
    auto uv=p.emit({Op::Coord,0,0,0,{1,1}});
    p.textures.push_back(nullptr);
    p.alpha=p.select(p.emit({Op::Sample,uv,0}),1);
    p.color=p.emit({Op::Constant,0,0,0,{.426f,.476f,.488f,1},3});
    auto src=encode_linear_bc1("mask",std::vector<float>(8*8*3,.25f),8,8);
    auto out=bake(p,[&](Object*) { return src; },8);
    CHECK(out.valid && out.image.format==TextureFormat::DXT5);
    std::string err;
    for (auto& m : out.image.mips) {
        std::vector<uint8_t> rgba;
        CHECK(decode_texture_mip(m,out.image.format,&rgba,&err));
        CHECK_NEAR(rgba.at(3)/255.f,ads::Plane(src).at(0,0,0),.005);
        CHECK_NEAR(vita::xbox_gamma_to_linear(rgba[0]/255.f),.426,.05);
    }
    Program glass;
    int f=glass.emit({Op::Fresnel,0,0,0,{3}});
    int l=glass.emit({Op::Lerp,glass.constant(.5f),glass.constant(1),f});
    glass.alpha=glass.emit({Op::Multiply,l,glass.constant(.2f)});
    std::vector<Vec> reg;
    for (float facing : {0.f,1.f,-1.f}) {
        glass.evaluate({}, {},reg,facing);
        CHECK_NEAR(reg[glass.alpha][0],facing==0 ? .2 : facing==1 ? .1 : .15,1e-6);
    }
}

TEST(me_material_graph_independent_streams_and_missing_uv) {
    CHECK_EQ(stream(3,3),2);
    RenderMesh mesh;
    mesh.num_tex_coords=2;
    mesh.vertices.resize(3);
    mesh.vertices[1].u=1;
    mesh.vertices[2].v=1;
    mesh.vertices[2].u2=1;
    mesh.indices={0,1,2};
    Program p;
    int a=p.emit({Op::Coord,0,0,0,{1,1}}), b=p.emit({Op::Coord,1,0,0,{1,1}});
    p.color=p.emit({Op::Multiply,p.select(a,1),p.select(b,1)});
    auto out=bake(p,[](Object*) { return TextureData{}; },32,&mesh,0,3);
    CHECK(out.valid && out.uv.channel==0);
    auto pixels=chart(mesh,0,3,0,32,32);
    CHECK_NEAR(pixels.at(8*32+4)[1][0],8.5/32,1e-6);
    CHECK_NEAR(cooked_plane(out).at(4,8,0),4.5*8.5/1024,.025);
    mesh.vertex_colors={0x00ffffff,0xffffffff,0x00ffffff};
    p.alpha=p.select(p.emit({Op::Vertex}),8);
    auto vertex=bake(p,[](Object*) { return TextureData{}; },32,&mesh,0,3);
    CHECK(vertex.valid && vertex.image.format==TextureFormat::DXT5);
    CHECK_NEAR(cooked_plane(vertex).at(4,8,3),4.5/32,.015);
    p.alpha=p.emit({Op::View});
    CHECK(!bake(p,[](Object*) { return TextureData{}; },32,&mesh,0,3).valid);
}

void load(Linker& lk, const fs::path& dir, const std::vector<std::string>& maps) {
    std::string error;
    auto add = [&](const std::string& file) {
        auto pkg=Package::load_file((dir/(file+".upk")).string(),Package::Mode::kStream,&error);
        if (!pkg) throw std::runtime_error(file+": "+error);
        lk.add_package(std::move(pkg));
    };
    for (auto name : {"Core","Engine","GameFramework","Ts","Tp","TdGame","TdSharedContent","TdSpContent"})
        add(name);
    for (auto& name : maps) add(name);
    InstanceStats st;
    if (!lk.link() || !instantiate_all(lk,&st)) throw std::runtime_error("material fixtures failed to link");
}


TEST(me_material_screen_depth_blocker) {
    Expression base("Material"), screen("MaterialExpressionScreenPosition"), z("MaterialExpressionComponentMask"),
        scale("MaterialExpressionScalarParameter"), times("MaterialExpressionMultiply"), clamp("MaterialExpressionConstantClamp"),
        blend("MaterialExpressionLinearInterpolate"), dark("MaterialExpressionConstant"), light("MaterialExpressionConstant");
    base.field("LightingModel",PropKind::Byte,uint8_t(2));
    base.pin("Opacity",&blend);
    blend.pin("A",&dark);
    blend.pin("B",&light);
    light.field("R",PropKind::Float,1.f);
    blend.pin("Alpha",&clamp);
    clamp.pin("Input",&times);
    times.pin("A",&z);
    times.pin("B",&scale);
    z.pin("Input",&screen);
    z.field("B",PropKind::Bool,1);
    scale.field("DefaultValue",PropKind::Float,.00015f);
    Settings settings;
    settings.still = true;
    const auto check = [&](Object* material) {
        const auto p = Compiler(material,settings).compile(MaterialBlend::Translucent);
        CHECK(p.complete() && p.color >= 0);
        const auto out = bake(p,[](Object*) { return TextureData{}; },4);
        CHECK(out.valid && out.opacity && *out.opacity == 0.f);
        CHECK(out.solid[0] == 0 && out.solid[1] == 0 && out.solid[2] == 0);
    };
    check(&base);
    if (const auto* dir = std::getenv("ME_MATERIAL_CAMPAIGN_PLAIN")) {
        Linker lk;
        load(lk,dir,{"Subway_Train_Spt"});
        auto* material = lk.find("i_SubWay.SubWayTunneLargeBlocker_01.M_SubWayTunnelLargeBlocker_01","Material");
        CHECK(material);
        if (material) check(material);
    }
    // A connected colour still follows the normal still-picture path.
    base.pin("EmissiveColor",&light);
    const auto painted = Compiler(&base,settings).compile(MaterialBlend::Translucent);
    const auto out = bake(painted,[](Object*) { return TextureData{}; },4);
    CHECK(out.valid && out.opacity && int(*out.opacity*255+.5f) == 38);
    CHECK(painted.color >= 0 && painted.code[painted.color].value[0] == 1.f);
}

TEST(me_material_graph_convoy_tower_window_highlights) {
    auto dir = std::getenv("ME_MATERIAL_CAMPAIGN_PLAIN"), game = std::getenv("ME_GAME");
    if (!dir || !game) { amrtest::skip("requires ME_MATERIAL_CAMPAIGN_PLAIN and ME_GAME"); return; }
    Linker lk;
    load(lk,dir,{"Convoy_Bac"});
    TextureCacheSet owners("",TexturePlatform::GogPC);
    for (const auto& file : fs::recursive_directory_iterator(fs::path(game)/"TdGame/CookedPC"))
        if (file.path().extension()==".upk") owners.add_pc_owner(file.path().stem().string(),file.path().string());
    Settings settings;
    settings.load = [&](Object* t) {
        TextureData image;
        std::string error;
        if (!load_texture(t,owners,64,&image,&error)) throw std::runtime_error(error);
        return image;
    };
    unsigned seen = 0;
    for (auto* o : lk.objects()) {
        if (!o || !is_material_object(o)) continue;
        const bool dark = o->path()=="SP09_Skyscraper.M_Tower_01_facade_01_darker";
        if (!dark && o->path()!="SP09_Skyscraper.M_Tower_01_facade_01") continue;
        ++seen;
        const auto p = Compiler(o,settings).compile(MaterialBlend::Opaque);
        CHECK(p.complete() && p.highlight_node >= 0);
        std::vector<ads::Plane> images;
        for (auto* t : p.textures) images.emplace_back(settings.load(t));
        std::vector<Vec> reg;
        CHECK(p.evaluate({},images,reg));
        const auto& sum = p.code.at(p.color);
        CHECK(sum.op == Op::Add);
        for (int k = 0; k < 3; ++k)
            CHECK_NEAR(reg.at(p.color)[k]-reg.at(sum.a)[k], dark ? .02073167 : .19970936, 1e-6);
    }
    CHECK_EQ(seen,2u);
}

TEST(me_beam_masked_planes_match_retail_opacity_and_colour) {
    auto dir=std::getenv("ME_MATERIAL_CAMPAIGN_PLAIN");
    if (!dir) { amrtest::skip("requires ME_MATERIAL_CAMPAIGN_PLAIN"); return; }
    struct Case { const char *map, *path; float gain; };
    for (const auto& test : {
            Case{"Subway_RenCo","i_SubWay.Godrays.M_FX_RenCo_Godray_01",1},
            Case{"Subway_Stat","FX_LevelEffects.Materials.MI_FX_LevelFX_Light_Godray_GenericPlane_02_Animated_SoftYellow",10}}) {
        Linker lk;
        load(lk,dir,{test.map});
        Object* mat=nullptr;
        for (auto* o : lk.objects()) if (o && o->package && is_material_object(o) && o->path()==test.path) mat=o;
        if (!mat) throw std::runtime_error(test.path);
        const auto p=Compiler(mat).compile(MaterialBlend::Additive);
        CHECK(p.complete() && p.textures.size()==2 && p.coverage>=0 && p.emission>=0);
        const auto m=beam::match(p);
        CHECK(m.has_value());
        if (!m) continue;
        const auto flags=beam::pack(m->light);
        CHECK(flags.has_value());
        if (!flags) continue;
        const auto light=beam::unpack(*flags);
        CHECK_EQ(light.wall,0.f);
        CHECK_EQ(light.eye,200.f);
        CHECK_EQ(light.strength,test.gain);
        CHECK_EQ(m->first.channel,1);
        CHECK_EQ(m->second.channel,1);
        auto changed=p;
        for (auto& node : changed.code) if (node.op==Op::Fresnel) node.value[0]=1;
        CHECK(!beam::match(changed));
        changed=p;
        changed.coverage=changed.emit({Op::Multiply,changed.coverage,changed.emit({Op::Vertex})});
        CHECK(!beam::match(changed));
        // Use different texels and times from the cook's probes. Compare the packed
        // parameters with the original pins before texture compression.
        beam::Dice dice{0x712be501u};
        std::vector<ads::Plane> images{beam::made_up_texture(dice),beam::made_up_texture(dice)};
        const auto sample=[&](int i,float u,float v) {
            const auto& layer=i ? m->second : m->first;
            return images.at(layer.texture).sample(u-std::floor(u),v-std::floor(v),layer.channel);
        };
        std::vector<Vec> reg;
        float worst=0;
        int count=0;
        for (float time : {0.f,1.25f,71.f,239.f}) for (float depth : {10.f,11.f,110.f,210.f,900.f})
            for (float z : {-.3f,.5f,.58f,.8f,1.f}) for (int i=0;i<32;++i) {
                beam::Pixel q{{std::sqrt(1-z*z),0,z},dice(),dice(),depth,i%2 ? 0.f : 500.f};
                Streams uv{};
                uv[0]={q.u,q.v};
                Look look{{-q.view[0],0,z,0},q.gap,time};
                CHECK(p.evaluate(uv,images,reg,std::max(z,0.f),scalar(1),depth,&look));
                const float a=beam::shade(light,q,sample,beam::scroll(time));
                for (int k=0;k<3;++k) {
                    const float error=std::abs(reg[p.color][k]-m->color[k]*a);
                    CHECK(error<2e-5f);
                    worst=std::max(worst,error);
                }
                ++count;
            }
        std::printf("    %s %d samples, max linear RGB error %.9g\n",test.map,count,worst);
    }
}

TEST(me_material_graph_default_and_floor_patterns) {
    auto dir=std::getenv("ME_MATERIAL_CAMPAIGN_PLAIN"), game=std::getenv("ME_GAME");
    if (!dir || !game) { amrtest::skip("requires ME_MATERIAL_CAMPAIGN_PLAIN and ME_GAME"); return; }
    Linker lk;
    load(lk,dir,{"Cranes_Off"});
    auto* fallback=diffuse::surface_material(lk,nullptr);
    if (!fallback) throw std::runtime_error("missing default material");
    CHECK(fallback->path()=="EngineMaterials.DefaultMaterial");
    const auto plain=Compiler(fallback).compile(MaterialBlend::Opaque);
    CHECK(plain.complete() && plain.rgb_inputs.size()==1);
    if (!plain.rgb_inputs.empty()) CHECK(names().str((*plain.rgb_inputs.begin())->name)=="DefaultDiffuse");
    TextureCacheSet owners("",TexturePlatform::GogPC);
    for (auto& f : fs::recursive_directory_iterator(fs::path(game)/"TdGame"/"CookedPC"))
        if (f.path().extension()==".upk") owners.add_pc_owner(f.path().stem().string(),f.path().string());
    const auto read=[&](Object* tex) {
        TextureData image;
        std::string error;
        if (!load_texture(tex,owners,128,&image,&error)) throw std::runtime_error(error);
        return image;
    };
    for (auto path : {"P_SP03.BSPMaterials.M_FloorTiles_01","P_SP03.BSPMaterials.M_FloorTiles_02"}) {
        auto* mat=lk.find(path,"Material");
        if (!mat) throw std::runtime_error(path);
        CHECK(diffuse::surface_material(lk,mat)==mat);
        Settings settings;
        settings.load=read;
        const auto p=Compiler(mat,settings).compile(MaterialBlend::Opaque);
        CHECK(p.complete() && streams(p,2)==3);
        const auto out=bake(p,read,128,nullptr,0,0,scalar(1),false,true,0,.5f,nullptr,Headroom::Linear);
        CHECK(out.valid && out.uv.channel==0 && !out.averaged);
        CHECK(!out.image.mips.empty());
        if (!out.valid || out.image.mips.empty()) continue;
        const auto tiles=cooked_plane(out);
        float lo=1, hi=0;
        for (int y=0;y<tiles.h;++y) for (int x=0;x<tiles.w;++x) {
            lo=std::min(lo,tiles.at(x,y,0));
            hi=std::max(hi,tiles.at(x,y,0));
        }
        // A flat tint cannot reproduce the dark and light ends of either tile.
        const bool dark=std::string(path)=="P_SP03.BSPMaterials.M_FloorTiles_01";
        // Retail BC1 red extrema after the graph gain (1 and 1.51). Evaluate
        // the corresponding storage segments independently at the byte codes.
        CHECK_NEAR(out.gain,dark ? 1. : 1.51,1e-6);
        CHECK_NEAR(lo,dark ? 57./1023 : 1.-(255-213)*508./(63*1023),1e-6);
        CHECK_NEAR(hi,dark ? (2*82-64)/1023. : 1.-(255-246)*508./(63*1023),1e-6);
    }
}

TEST(me_material_graph_campaign_paint_and_lamp) {
    auto dir=std::getenv("ME_MATERIAL_CAMPAIGN_PLAIN");
    if (!dir) { amrtest::skip("requires ME_MATERIAL_CAMPAIGN_PLAIN"); return; }
    for (const char* level : {"Cranes_Off_Art","Convoy_Chase-Mall_Slc","Escape_Off_Spt"}) {
        Linker lk;
        load(lk,dir,{level});
        const bool lamp=std::string(level)=="Escape_Off_Spt";
        auto* mat=lk.find(lamp ? "P_SP01.SP01_Bonger_01.M_SP01_BongerLight_01" : "P_Office.Painting_02.MI_Painting_02_n");
        if (!mat) throw std::runtime_error(level);
        const auto p=Compiler(mat).compile(MaterialBlend::Opaque);
        CHECK(p.complete());
        if (!lamp) {
            auto* picture=lk.find("P_Office.Painting_02.T_Painting_02_D_n","Texture2D");
            CHECK(picture && p.rgb_inputs.count(picture));
            CHECK(!diffuse::not_a_colour(picture));
        } else {
            CHECK(p.scalars.count("bonger") && p.scalars.at("bonger")==0);
            Settings active;
            active.scalars["bonger"]=1;
            CHECK(!Compiler(mat,active).compile(MaterialBlend::Opaque).complete());
        }
    }
}

// The front of the harbour: tiles that asked for UV1 and a stain at .018 on UV0. Both lie on the world projection.
TEST(me_material_graph_harbour_front_has_its_tiles_on_the_world) {
    auto dir=std::getenv("ME_MATERIAL_CAMPAIGN_PLAIN"), game=std::getenv("ME_GAME");
    if (!dir || !game) { amrtest::skip("requires ME_MATERIAL_CAMPAIGN_PLAIN and ME_GAME"); return; }
    Linker lk;
    load(lk,dir,{"Boat_Harb"});
    auto* mat=lk.find("P_SP07.BSPMaterials.M_HarbourFront_BSP_01","Material");
    if (!mat) throw std::runtime_error("missing harbour front");
    TextureCacheSet owners("",TexturePlatform::GogPC);
    for (auto& f : fs::recursive_directory_iterator(fs::path(game)/"TdGame"/"CookedPC"))
        if (f.path().extension()==".upk") owners.add_pc_owner(f.path().stem().string(),f.path().string());
    const auto read=[&](Object* tex) {
        TextureData image;
        std::string error;
        if (!load_texture(tex,owners,128,&image,&error)) throw std::runtime_error(error);
        return image;
    };
    Settings settings;
    settings.load=read;
    const auto p=Compiler(mat,settings).compile(MaterialBlend::Opaque);
    CHECK(p.complete() && streams(p,2)==3 && streams(p,1)==1);
    Probe probe;
    const auto out=bake(p,read,128,nullptr,0,0,scalar(1),false,true,0,.5f,nullptr,Headroom::Linear,false,&probe);
    CHECK(out.valid && out.uv.channel==0);
    CHECK(out.averaged && std::string(out.averaged)=="slow-layer");
    if (!out.valid) return;
    std::vector<Vec> all, kept;
    float most=0, mean=0, level=0;
    for (int y=0;y<64;++y) for (int x=0;x<64;++x) {
        Streams uv;
        uv.fill({(x+.37f)*.871f,(y+.61f)*.871f});  // 55.7 units, one turn of the stain
        if (!p.evaluate(uv,probe.images,all) || !probe.program.evaluate(uv,probe.images,kept)) throw std::runtime_error("graph");
        for (int k=0;k<3;++k) {
            const float gap=std::abs(all[p.color][k]-kept[probe.program.color][k]);
            most=std::max(most,gap); mean+=gap/(64*64*3); level+=all[p.color][k]/(64*64*3);
        }
    }
    CHECK(mean<.04f && most<.2f);
    std::printf("    rate %g %g, mean colour %.4f, without the stain %.4f away, at most %.4f\n",out.uv.u,out.uv.v,level,mean,most);
}

TEST(me_material_graph_scaffolding_and_sunflare) {
    auto dir=std::getenv("ME_MATERIAL_CAMPAIGN_PLAIN");
    if (!dir) { amrtest::skip("requires ME_MATERIAL_CAMPAIGN_PLAIN"); return; }
    for (const auto& level : {"Boat_End","Convoy_Roof_Art","Convoy_Conv","Convoy_Ext_Lgts"}) {
        Linker lk;
        load(lk,dir,{level});
        std::set<std::string> seen;
        for (auto* mat : lk.objects()) {
            if (!mat || !mat->package || !is_material_object(mat)) continue;
            const auto path=mat->path();
            const bool sun=path=="L_Sun.M_Sunflare_01";
            if (!sun && path.find("P_Renovation.Scaffolding_01.")!=0) continue;
            const auto p=Compiler(mat).compile(sun ? MaterialBlend::Additive : MaterialBlend::Opaque);
            CHECK(p.complete());
            if (!p.complete()) continue;
            CHECK(p.color>=0 && !(streams(p,4)&view_input));
            CHECK(p.trace.find(sun ? "Sine#" : "Ceil#")!=std::string::npos);
            TextureData white;
            white.format=TextureFormat::A8R8G8B8;
            white.width=white.height=4;
            auto& mip=white.mips.emplace_back();
            mip.width=mip.height=4;
            mip.data.assign(64,255);
            const std::vector<ads::Plane> images(p.textures.size(),ads::Plane(white));
            std::vector<Vec> reg;
            Streams uv{};
            uv[0]={.14f,.5f};
            CHECK(p.evaluate(uv,images,reg));
            const Vec left=reg.at(p.color);
            if (sun) {
                CHECK(p.trace.find("=screen-centre")!=std::string::npos);
                CHECK_NEAR(left[0],1.5f,1e-6);
                CHECK_NEAR(left[1],1.25f,1e-6);
                CHECK_NEAR(left[2],1.f,1e-6);
            } else {
                uv[0][0]=.141f;
                CHECK(p.evaluate(uv,images,reg));
                for (int k=0;k<3;++k) CHECK_NEAR(left[k],1.f,1e-6);
                if (path.find(".MI_")!=std::string::npos) CHECK(left!=reg.at(p.color));
            }
            seen.insert(path.substr(path.rfind('.')+1));
        }
        if (std::string(level)=="Convoy_Ext_Lgts") CHECK(seen.count("M_Sunflare_01"));
        else if (std::string(level)=="Convoy_Roof_Art") {
            for (auto name : {"MI_Scaffolding_01_Blue","MI_Scaffolding_01_Green","MI_Scaffolding_01_Orange"})
                CHECK(seen.count(name));
        } else if (std::string(level)=="Convoy_Conv") CHECK(seen.count("MI_Scaffolding_01_Yellow"));
        else CHECK(seen.count("M_Scaffolding_01"));
    }
}

TEST(me_material_graph_moves_the_baked_tile_only_on_the_world_clock) {
    Expression time("MaterialExpressionScalarParameter"), pan("MaterialExpressionPanner"),
               uv("MaterialExpressionTextureCoordinate"), material("Material");
    uv.field("UTiling",PropKind::Float,2.f);
    uv.field("VTiling",PropKind::Float,4.f);
    pan.pin("Coordinate",&uv);
    pan.field("SpeedX",PropKind::Float,.5f);
    pan.field("SpeedY",PropKind::Float,-.5f);
    material.pin("DiffuseColor",&pan);
    auto m=surface_motion(&material,{0,1,1});
    CHECK_EQ(m.u,.25f);
    CHECK_EQ(m.v,-.125f);
    auto rows=m.rows(1000002);
    CHECK_EQ(rows[2],.5f);
    CHECK_EQ(rows[6],.75f);
    pan.pin("Time",&time);
    CHECK(!surface_motion(&material,{0,1,1}).active());

    Expression rot("MaterialExpressionRotator"), fan("Material");
    rot.pin("Coordinate",&uv);
    rot.field("Speed",PropKind::Float,1.f);
    rot.field("CenterX",PropKind::Float,.75f);
    rot.field("CenterY",PropKind::Float,.25f);
    fan.pin("OpacityMask",&rot);
    m=surface_motion(&fan,{0,1,1});
    CHECK_EQ(m.cx,.375f);
    CHECK_EQ(m.cy,.0625f);
    rows=m.rows(std::acos(-1.)/2);
    CHECK_NEAR(rows[0],0,1e-6);
    CHECK_NEAR(rows[1],-2,1e-6);
    CHECK_NEAR(rows[2],.5,1e-6);
    CHECK_NEAR(rows[4],.5,1e-6);
    CHECK_NEAR(rows[6],-.125,1e-6);
}

TEST(me_material_graph_distortion_is_signed_and_opt_in) {
    Expression vector("MaterialExpressionConstant2Vector"), glass("Material");
    vector.field("R",PropKind::Float,-2.f);
    vector.field("G",PropKind::Float,1.f);
    glass.pin("Distortion",&vector);
    auto e=std::make_shared<vita::SurfaceEffect>();
    auto unused=[](Object*){ return TextureData{}; };
    bake_distortion(&glass,{0,1,1},unused,*e);
    CHECK(!e->bends());
    glass.field("bUsesDistortion",PropKind::Bool,1u);
    bake_distortion(&glass,{0,1,1},unused,*e);
    CHECK(e->bends());
    if (!e->bends()) return;
    CHECK_EQ(int(e->field[0]),1);
    CHECK_NEAR((int(e->field[1])-128)*e->scale,1.f,.008f);
    e->motion={.25f,-.5f};
    const std::string path="Material.Water";
    const auto tag=vita::surface_name(path,e);
    for (bool move : {false,true}) for (bool bend : {false,true}) {
        auto name=tag;
        std::shared_ptr<const vita::SurfaceEffect> d;
        CHECK(vita::read_surface(name,d,move,bend));
        CHECK(name==path);
        CHECK(bool(d)==(move || bend));
        if (d) {
            CHECK(d->motion.active()==move);
            CHECK(d->bends()==bend);
            if (bend) CHECK(d->field==e->field);
            if (bend && move) CHECK(vita::surface_name(name,d)==tag);
        } else CHECK(vita::surface_name(name,d)==path);
    }
    std::shared_ptr<const vita::SurfaceEffect> d;
    auto bad=tag.substr(0,tag.size()-1);
    CHECK(!vita::read_surface(bad,d,true,true));
    bad=tag;
    bad.back()='?';
    CHECK(!vita::read_surface(bad,d,true,true));
    CHECK(!d);
}

TEST(me_material_graph_world_motion_from_the_level) {
    auto dir=std::getenv("ME_MATERIAL_CAMPAIGN_PLAIN");
    if (!dir) { amrtest::skip("requires ME_MATERIAL_CAMPAIGN_PLAIN"); return; }
    // The first fan occupies a corner of an atlas. Preserve the pivot stored on that Rotator.
    struct Case { const char *level, *path; float turn, cx, cy, du, dv; };
    for (const auto& test : {
            Case{"Boat_Bac","B_Vista.SP07.M_VistaWater_SP07",0,0,0,.02f/20,0},
            Case{"Convoy_Bac","B_Vista.Water.M_VistaWater_SP01",0,0,0,.02f/9,0},
            Case{"Escape_Intro","P_Ventilation.ACRooftop_14.M_ACRooftop_14_Fan",10,457.f/512,969.f/1024,0,0},
            Case{"Escape_Intro","P_Ventilation.ACSystem_01.M_ACSystemFan_01_with_other_texCoord",7,.5f,.5f,0,0},
            Case{"Escape_St1","P_SP01.WaterSculpture_01.M_WaterSculpture_02",0,0,0,.02f,0},
            Case{"Escape_bac","B_Vista.Water.M_VistaWater_SP01B",0,0,0,.02f/9,0},
            Case{"Stormdrain_StdE","P_SP02.StormDrainWater_01.M_StormDrainWater_01",0,0,0,.05f,0},
            Case{"Stormdrain_StdP-StdE_slc","P_SP02.StormDrainWater_01.MD_WaterFoam_01",0,0,0,-.02f,-.5f}}) {
        Linker lk;
        load(lk,dir,{test.level});
        Object* mat=nullptr;
        for (auto* o : lk.objects()) if (o && o->package && is_material_object(o) && o->path()==test.path) mat=o;
        if (!mat) throw std::runtime_error(test.path);
        const auto move=surface_motion(mat,{0,1,1});
        std::printf("    %s pan %g %g turn %g centre %g %g\n",test.path,move.u,move.v,move.speed,move.cx,move.cy);
        CHECK(move.active());
        CHECK_EQ(move.speed,test.turn);
        CHECK_NEAR(move.u,test.du,1e-7);
        CHECK_NEAR(move.v,test.dv,1e-7);
        CHECK_NEAR(move.cx,test.cx,1e-6);
        CHECK_NEAR(move.cy,test.cy,1e-6);
        if (test.turn) {
            const auto expressions=apt::property(mat,"Expressions");
            bool checked=false;
            for (int i=0;i<expressions.array().num;++i) {
                auto* node=expressions.element(i).object();
                if (!apt::is_a(node,"MaterialExpressionRotator")) continue;
                CHECK_NEAR(Compiler::number(node,"CenterX",.5f),test.cx,1e-6);
                CHECK_NEAR(Compiler::number(node,"CenterY",.5f),test.cy,1e-6);
                CHECK_EQ(Compiler::number(node,"Speed",.25f),test.turn);
                checked=true;
            }
            CHECK(checked);
        }
        if (std::string(test.level)=="Escape_St1" || std::string(test.level)=="Stormdrain_StdE") {
            // The real graph reads a known nonzero RG sample on every lookup.
            vita::SurfaceEffect field;
            bake_distortion(mat,{0,1,1},[](Object*) {
                TextureData texture;
                texture.format=TextureFormat::A8R8G8B8;
                texture.srgb=false;
                auto& mip=texture.mips.emplace_back();
                mip.width=mip.height=4;
                for (int i=0;i<16;++i) mip.data.insert(mip.data.end(),{192,48,224,255});
                return texture;
            },field);
            CHECK(field.bends());
            if (std::string(test.level)=="Escape_St1") {
                CHECK_EQ(field.tiles_u,2.f);
                CHECK_EQ(field.tiles_v,2.f);
                CHECK_NEAR(field.pan_u,.01f,1e-6);
                CHECK_NEAR(field.sample(25)[2],.25f,1e-6);
            } else CHECK_NEAR(field.pan_v,-.55f,1e-6);
        }
    }
}

// Read the shipping texture data too. A synthetic, nonzero sample cannot catch a missing
// mip, a wrong normal unpack range or an empty field in a real draw.
TEST(me_material_graph_distortion_from_retail_textures) {
    auto dir=std::getenv("ME_MATERIAL_CAMPAIGN_PLAIN"), game=std::getenv("ME_GAME");
    if (!dir || !game) { amrtest::skip("requires ME_MATERIAL_CAMPAIGN_PLAIN and ME_GAME"); return; }
    TextureCacheSet owners("",TexturePlatform::GogPC);
    for (auto& f : fs::recursive_directory_iterator(fs::path(game)/"TdGame"/"CookedPC"))
        if (f.path().extension()==".upk") owners.add_pc_owner(f.path().stem().string(),f.path().string());
    const auto read=[&](Object* tex) {
        TextureData image;
        std::string error;
        if (!load_texture(tex,owners,128,&image,&error)) throw std::runtime_error(error);
        return image;
    };
    Linker lk;
    load(lk,dir,{"Escape_St1","Stormdrain_StdE"});
    for (auto path : {"P_SP01.WaterSculpture_01.M_WaterSculpture_02",
                      "P_SP02.StormDrainWater_01.M_StormDrainWater_01",
                      "WP_RiotShield.M_RiotShield_Glass"}) {
        Object* material=nullptr;
        for (auto* o : lk.objects()) if (o && o->package && is_material_object(o) && o->path()==path) material=o;
        if (!material) throw std::runtime_error(path);
        vita::SurfaceEffect effect;
        bake_distortion(material,{0,1,1},read,effect);
        CHECK(effect.bends());
        if (!effect.bends()) continue;
        const auto bounds=std::minmax_element(effect.field.begin(),effect.field.end());
        std::printf("    %s signed range %g to %g\n",path,
                    (int(*bounds.first)-128)*effect.scale,(int(*bounds.second)-128)*effect.scale);
        CHECK(*bounds.first<*bounds.second);
        CHECK(*bounds.second>128);
    }
}

// The PC attaches a static decal with no cached receivers by looking for geometry at its frame.
TEST(me_material_graph_decal_without_cached_receivers_waits_for_geometry) {
    auto dir=std::getenv("ME_MATERIAL_CAMPAIGN_PLAIN");
    if (!dir) { amrtest::skip("requires ME_MATERIAL_CAMPAIGN_PLAIN"); return; }
    struct Fixture {
        Linker lk;
        MaterialInfo look_of(Object* o) { return resolve_material(lk,o); }
    } cook;
    load(cook.lk,dir,{"Cranes_Off-Roof_Slc"});
    struct Identity { bool mirrored=false; Vec3 point(Vec3 p) const { return p; } };
    LevelDecals<Fixture,Identity> decals(cook);
    Object* model=nullptr;
    for (auto* o : cook.lk.objects()) {
        if (!o || !o->cls || !o->package || o->package->name()!="Cranes_Off-Roof_Slc") continue;
        if (o->cls->name==names().make("Model") && apt::is_a(o->outer,"Level")) model=o;
        decals.find(o);
    }
    CHECK_EQ(decals.pending.size(),size_t(1));
    CHECK_EQ(decals.left,1); // Export 117 has a cached receiver with zero indices.
    if (!model || decals.pending.empty()) throw std::runtime_error("missing BSP or projectors");
    const auto& pending=decals.pending.at(model->package);
    CHECK_EQ(pending.size(),size_t(39));
    BspMesh bsp;
    std::vector<MeLightMap> lights;
    std::vector<Object*> receivers;
    std::string why;
    if (!load_bsp(cook.lk,model,&bsp,&why) || !read_me_bsp_lightmaps(cook.lk,model,bsp,&lights,&why,&receivers))
        throw std::runtime_error(why);
    for (const auto& draw : bsp.draws) {
        const int chart=lights.at(draw.node).type==MeLightMap::Type::Atlas ? int(draw.node) : -1;
        decals.project(receivers.at(draw.node),bsp.vertices,bsp.indices,draw.first_index,draw.index_count,nullptr,chart);
    }
    int drains=0;
    for (const auto& d : pending) if (d.lit) {
        CHECK(d.placed);
        ++drains;
    }
    CHECK_EQ(drains,14);
}

// Inward PC winding, one face larger than the decal, mirrored and unmirrored.
TEST(me_material_graph_decal_projects_on_accepting_faces_only) {
    struct Pose {
        bool mirrored;
        Vec3 point(Vec3 p) const { return {mirrored ? -p.x : p.x,p.y,p.z}; }
    };
    struct Fixture {} cook;
    LevelDecals<Fixture,Pose> decals(cook);
    Expression receiver("StaticMeshComponent"), source("DecalComponent"), mat("DecalMaterial");
    receiver.field("bAcceptsDecals",PropKind::Bool,uint32_t(1));
    receiver.field("bAcceptsDecalsDuringGameplay",PropKind::Bool,uint32_t(1));
    const DecalFrame frame{{0,0,1},{0,0,1},{1,0,0},{0,1,0},2,2,0,2};
    decals.pending[nullptr].push_back({&source,&mat,frame,{1,1,2},0,2,1,.25f,0,true,true,false,false});
    std::vector<RenderVertex> vertices(3);
    vertices[0].pos={-4,-4,0};
    vertices[1].pos={0,4,0};
    vertices[2].pos={4,-4,0};
    const Pose pose{false};
    const std::vector<uint32_t> face{0,1,2};
    decals.project(&receiver,vertices,{2,1,0},0,3,&pose);
    CHECK(decals.on.empty());
    auto& projection=decals.pending.at(nullptr).front();
    projection.target=&source;
    decals.project(&receiver,vertices,face,0,3,&pose);
    CHECK(decals.on.empty());
    projection.target=&receiver;
    for (auto& field : receiver.fields) {
        bool_set(&field,receiver.props+field.offset,false);
        decals.project(&receiver,vertices,face,0,3,&pose);
        CHECK(decals.on.empty());
        bool_set(&field,receiver.props+field.offset,true);
    }
    for (auto& v : vertices) v.pos.z=-2;
    decals.project(&receiver,vertices,face,0,3,&pose);
    CHECK(decals.on.empty());
    for (auto& v : vertices) v.pos.z=0;
    for (const Pose transform : {Pose{false},Pose{true}}) {
        decals.on.clear();
        decals.project(&receiver,vertices,face,0,3,&transform);
        const auto& piece=decals.on.at(&receiver).at(0).piece;
        CHECK_EQ(piece.indices.size(),size_t(6));
        for (size_t i=0;i<piece.points.size();++i) {
            const auto v=piece.points[i];
            CHECK_NEAR(std::abs(v.x),1.f,1e-5f);
            CHECK_NEAR(std::abs(v.y),1.f,1e-5f);
            CHECK_NEAR(piece.uvs.at(i)[0],.75f-v.x,1e-5f);
            CHECK_NEAR(piece.uvs.at(i)[1],.5f-v.y*.5f,1e-5f);
        }
    }
    // A solid decal samples the receiver's chart at the clipped corners. Adjacent charts stay separate.
    decals.on.clear();
    projection.lit=true;
    for (auto& v : vertices) {
        v.u2=.5f+v.pos.x/8;
        v.v2=.5f+v.pos.y/8;
    }
    for (int chart : {3,7}) decals.project(&receiver,vertices,face,0,3,nullptr,chart);
    const auto& layers=decals.on.at(&receiver);
    CHECK_EQ(layers.size(),size_t(2));
    CHECK_EQ(layers.at(0).lightmap,3);
    CHECK_EQ(layers.at(1).lightmap,7);
    for (const auto& layer : layers) {
        CHECK_EQ(layer.light_uv.size(),size_t(6));
        for (size_t i=0;i<layer.light_uv.size();++i) {
            CHECK_NEAR(layer.light_uv[i][0],.5f+layer.piece.points.at(i).x/8,1e-5f);
            CHECK_NEAR(layer.light_uv[i][1],.5f+layer.piece.points.at(i).y/8,1e-5f);
        }
    }
}

TEST(me_material_graph_remove_surface_is_unlit_black) {
    Object package, remove;
    package.name=names().make("EngineMaterials");
    remove.outer=&package;
    remove.name=names().make("RemoveSurfaceMaterial");
    const auto p=Compiler(&remove).compile(MaterialBlend::Opaque);
    CHECK(p.complete() && p.error.empty() && p.emission>=0 && p.color==p.emission);
    CHECK(diffuse::only_emits(&remove));
    const auto out=bake(p,[](Object*) { return TextureData{}; },4);
    CHECK(out.valid && out.image.mips.empty());
    for (int k=0;k<3;++k) CHECK_EQ(out.solid[k],0.f);
    package.name=names().make("Other");
    CHECK(!diffuse::only_emits(&remove));
    CHECK(Compiler(&remove).compile(MaterialBlend::Opaque).error=="missing master");
}

TEST(me_material_graph_remove_surface_imports) {
    auto dir=std::getenv("ME_MATERIAL_CAMPAIGN_PLAIN");
    if (!dir) { amrtest::skip("requires ME_MATERIAL_CAMPAIGN_PLAIN"); return; }
    for (auto file : {"Escape_Off","Boat_Bac","Boat_Deck"}) {
        Linker lk;
        load(lk,dir,{file});
        Object* material=nullptr;
        for (auto* o : lk.objects())
            if (o && o->name==names().make("RemoveSurfaceMaterial") && o->path()=="EngineMaterials.RemoveSurfaceMaterial") material=o;
        CHECK(material);
        if (!material) continue;
        const auto p=Compiler(material).compile(resolve_material(lk,material).blend);
        CHECK(p.complete() && p.color>=0 && p.color==p.emission);
        CHECK(diffuse::only_emits(material));
    }
}

TEST(me_material_graph_valve_uses_runner_colour_and_emits_from_the_painted_surface) {
    auto dir = std::getenv("ME_MATERIAL_CAMPAIGN_PLAIN");
    if (!dir) { amrtest::skip("needs ME_MATERIAL_CAMPAIGN_PLAIN"); return; }
    Linker lk;
    load(lk, dir, {});
    auto* material = lk.find("P_Pipes.Valve_01.M_Valve_01_SK", "Material");
    CHECK(material);
    if (!material) return;
    Settings settings;
    const Vec paint{.2f,.4f,.7f,1.f};
    settings.colours["loi_color"] = paint;
    for (float strength : {0.f,.5f,1.f}) {
        settings.runner = strength;
        auto p = Compiler(material,settings).compile(MaterialBlend::Opaque);
        CHECK(p.complete() && p.runner && p.color >= 0);
        if (!p.complete() || p.color < 0) continue;
        // A black albedo and specular mask isolate the floor in the paint branch.
        std::vector<float> black(4 * 4 * 3);
        std::vector<ads::Plane> images(p.textures.size(), ads::Plane(encode_linear_bc1("black",black,4,4)));
        std::vector<Vec> regs;
        CHECK(p.evaluate(Streams{},images,regs));
        const auto& base = regs.at(p.color);
        if (strength > 0) CHECK(p.glow >= 0);
        for (int k = 0; k < 3; ++k) {
            CHECK_NEAR(base[k],strength * .6f * paint[k],.001f);
            if (p.glow >= 0) CHECK_NEAR(regs.at(p.glow)[k],strength * .1f * base[k],.001f);
        }
    }
}

TEST(me_material_graph_boat_skyline_reflects_into_authored_cube_axes) {
    auto dir = std::getenv("ME_MATERIAL_CAMPAIGN_PLAIN");
    if (!dir) { amrtest::skip("needs ME_MATERIAL_CAMPAIGN_PLAIN"); return; }
    Linker lk;
    load(lk, dir, {"FX_TextureGeneric", "Boat_p", "Boat_Bac"});
    auto* material = lk.find("B_Vista.SP07.M_Vista_Buildings_Cubemap", "Material");
    auto* sky = lk.find("M_GenericCubemaps.SP07.CM_SP07", "TextureCube");
    CHECK(material && sky);
    if (!material || !sky) return;
    Settings settings;
    settings.sky = sky;
    const auto p = Compiler(material, settings).compile(MaterialBlend::Opaque);
    CHECK(p.complete());
    CHECK_EQ(p.cubes.size(), 1u);
    const auto& read = p.cubes.at(0);
    CHECK(read.first == sky);
    CHECK((read.second == CubeAxes{-1, 3, 2}));
    CHECK(directional_windows(p));
    // SM3 1.677 = 13 * .129. Unit D and S isolate the vertical
    // window mask and the authored emissive multiplier.
    CHECK(p.glow >= 0);
    if (p.glow < 0) return;
    std::vector<float> white(4 * 4 * 3, 1.f);
    std::vector<ads::Plane> images(p.textures.size(), ads::Plane(encode_linear_bc1("white", white, 4, 4)));
    std::vector<Vec> regs;
    for (float v : {0.f, .5f, .59f, .6f, .75f}) {
        Streams uv{};
        uv[0][1] = v;
        CHECK(p.evaluate(uv, images, regs));
        const float window = std::max(0.f, 1.f - std::pow(1.677f * v, 80.f));
        for (int k = 0; k < 3; ++k) CHECK_NEAR(regs.at(p.glow)[k], .18f * window, .0001f);
    }
    auto plain = p;
    plain.cubes[0].second = natural_axes;
    CHECK(!directional_windows(plain));
    CHECK(!plain.same(p));
    for (Vec3 v : {Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, 0, 1}, Vec3{.3f, -.6f, .8f}}) {
        const auto d = cube_direction(v, read.second);
        CHECK_EQ(d.x, -v.x);
        CHECK_EQ(d.y, v.z);
        CHECK_EQ(d.z, v.y);
    }
}

TEST(me_material_graph_trailer_emission_is_independent_of_lightmap) {
    auto dir = std::getenv("ME_MATERIAL_CAMPAIGN_PLAIN");
    if (!dir) { amrtest::skip("needs ME_MATERIAL_CAMPAIGN_PLAIN"); return; }
    Linker lk;
    load(lk, dir, {"FX_TextureGeneric", "Boat_Cont-PDeck_Spt"});
    unsigned seen = 0;
    for (auto* obj : lk.objects()) {
        if (!obj || !obj->package || obj->package->name() != "Boat_Cont-PDeck_Spt" ||
            obj->path() != "VH_Truckbase_02.Module_02.M_Outside") continue;
        ++seen;
        auto p = Compiler(obj).compile(resolve_material(lk, obj).blend);
        CHECK(masked_light(p));
        if (!masked_light(p)) continue;
        CHECK_EQ(p.code[p.glow].streams, 2u);
        CHECK_EQ(p.code[p.color].streams, 6u);
        Streams uv{};
        std::vector<Vec> regs;
        for (int blue : {0, 1}) {
            // R and G remain white. Only B of the specular mask emits.
            std::vector<float> texels(4 * 4 * 3, 1.f);
            for (size_t i = 2; i < texels.size(); i += 3) texels[i] = float(blue);
            std::vector<ads::Plane> images(p.textures.size(), ads::Plane(encode_linear_bc1("mask", texels, 4, 4)));
            CHECK(p.evaluate(uv, images, regs));
            const auto& light = regs.at(p.glow);
            CHECK_NEAR(light[0], .5f * blue, .001f);
            CHECK_NEAR(light[1], 3.f * blue, .001f);
            CHECK_NEAR(light[2], .1f * blue, .001f);
        }
        p.timed = true;
        CHECK(!masked_light(p));
        p.timed = false;
        p.glow = p.color;
        CHECK(!masked_light(p));
    }
    CHECK_EQ(seen, 1u);
}

TEST(me_material_states_arena_slash_in_parameter_name) {
    vita::MeMaterialLook look, parsed;
    look.scalars.push_back({"off/on", 0.f, 1.f});
    std::string path;
    size_t slot = 0;
    CHECK(parsed.parse(look.name("M_LCDScreens.Arena", 84), &path, &slot));
    CHECK_EQ(slot, 84u);
    CHECK_EQ(parsed.scalars.size(), 1u);
    const auto& s = parsed.scalars.at(0);
    CHECK(s.name == "off/on");
    CHECK_EQ(s.value, 0.f);
    CHECK_EQ(s.authored, 1.f);
}

TEST(me_material_states_arena_film_follows_live_scalars) {
    const std::string path = "M_LCDScreens.Arena.MI_ArenaComputerReflection_01";
    vita::SceneData scene;
    scene.materials.resize(5);
    scene.materials[0].name = path;
    vita::MeMaterialLook look;
    look.film = "off";
    scene.materials[1].name = look.name(path, 0);
    for (unsigned i = 1; i < 4; ++i) {
        look.film = std::to_string(i);
        look.scalars = {{"multiplier", float(i & 2), 0.f}, {"off/on", float(i & 1), 0.f}};
        scene.materials[i + 1].name = look.name(path, 0);
    }
    vita::MeMaterialStates states(scene);
    MeMaterialParams params;
    size_t shown = 0;
    auto capture = [&] {
        states.capture(params, 0, [&](size_t slot, size_t now) { CHECK_EQ(slot, 0u); shown = now; });
        return shown;
    };
    CHECK_EQ(capture(), 0u);
    params.set(path, "OFF/ON", 1);
    CHECK_EQ(capture(), 2u);
    params.set(path, "Multiplier", 2);
    CHECK_EQ(capture(), 4u);
    params.set(path, "OFF/ON", 0);
    CHECK_EQ(capture(), 3u);
    params.set(path, "Multiplier", 0);
    CHECK_EQ(capture(), 0u);
}

TEST(me_material_states_arena_time_and_switch_are_independent) {
    const std::string path = "Screen";
    vita::SceneData scene;
    scene.materials.resize(9);
    scene.materials[0].name = path;
    for (int i = 0; i < 8; ++i) {
        vita::MeMaterialLook look;
        look.scalars = {{"off/on",1,0},{"multiplier",i < 4 ? 1.f : 2.f,1}};
        look.turn = 4;
        look.from = float(i % 4);
        scene.materials[1+i].name = look.name(path,0);
    }
    vita::MeMaterialStates states(scene);
    MeMaterialParams params;
    size_t shown = 0;
    auto frame = [&](double t) {
        states.capture(params,t,[&](size_t base,size_t next) { CHECK_EQ(base,0u); shown = next; });
        return shown;
    };
    CHECK_EQ(frame(1.5),0u);
    params.set(path,"OFF/ON",1);
    for (unsigned i = 0; i < 8; ++i) CHECK_EQ(frame(i+.2),1+i%4);
    params.set(path,"Multiplier",2);
    CHECK_EQ(frame(2.5),7u);
    params.set(path,"OFF/ON",0);
    params.set(path,"Multiplier",1);
    CHECK_EQ(frame(3.2),0u);
}

TEST(me_material_states_arena_cooked_crossfade_and_cctv) {
    auto root = std::getenv("ME_SCREEN_STAGE"), before = std::getenv("ME_SCREEN_BEFORE");
    if (!root || !before) { amrtest::skip("needs ME_SCREEN_STAGE and ME_SCREEN_BEFORE"); return; }
    vita::SceneData scene;
    std::string why;
    CHECK(vita::load_scene_file((fs::path(root)/"E5/scene/Factory_p.vsc").string(),&scene,&why));
    const std::string path = "M_LCDScreens.Arena.MI_ArenaMapCollage_01";
    size_t base = scene.materials.size();
    std::set<std::string> movies;
    for (size_t i = 0; i < scene.materials.size(); ++i) {
        const auto& name = scene.materials[i].name;
        if (name == path) base = i;
        if (name.find("MI_Arena_CCTV_4Split_") == std::string::npos) continue;
        vita::MeMaterialLook look;
        size_t slot = 0;
        std::string owner;
        if (!look.parse(name,&owner,&slot) || look.film.empty()) continue;
        const auto file = fs::path("screens")/(look.film+".film");
        std::ifstream a(fs::path(root)/file,std::ios::binary), b(fs::path(before)/file,std::ios::binary);
        CHECK(a && b && a.peek() != EOF);
        CHECK(std::equal(std::istreambuf_iterator<char>(a),{},std::istreambuf_iterator<char>(b),{}));
        movies.insert(look.film);
    }
    CHECK_EQ(movies.size(),4u);
    CHECK(base < scene.materials.size());
    if (base >= scene.materials.size()) return;
    vita::MeMaterialStates states(scene);
    MeMaterialParams params;
    size_t shown = base;
    auto frame = [&](double t) {
        size_t from = base, to = base;
        float weight = -1;
        states.capture(params,t,[&](size_t i,size_t j) { if (i == base) shown = j; },
            [](size_t,const float*){},[&](size_t i,size_t j,float f) {
                if (scene.materials.at(i).name.find(path+"@") == 0) { from = i; to = j; weight = f; }
            });
        CHECK_EQ(shown,from);
        return std::make_tuple(scene.materials.at(from).texture_index,scene.materials.at(to).texture_index,weight);
    };
    const int black = scene.materials[base].texture_index;
    CHECK_EQ(std::get<0>(frame(2)),black);
    params.set(path,"OFF/ON",1);
    std::set<int> images;
    for (unsigned j = 0; j < 4; ++j) {
        auto [a,b,t] = frame(j*5./3.+.1);
        CHECK_EQ(t,0.f);
        CHECK(a != black && b != black && a != b);
        images.insert(a);
        auto [start,end,half] = frame((j+.5)*5./3.);
        CHECK_EQ(start,a);
        CHECK_EQ(end,b);
        CHECK_NEAR(half,.5f,.00001f);
        CHECK_EQ(std::get<0>(frame((j+1)*5./3.+.1)),b);
    }
    CHECK_EQ(images.size(),4u);
    params.set(path,"OFF/ON",0);
    CHECK_EQ(std::get<0>(frame(3.1)),black);
}

TEST(me_material_states_callaghan_distinct_walls_and_ceiling) {
    auto file = std::getenv("ME_HALL_SCENE");
    if (!file) { amrtest::skip("needs ME_HALL_SCENE"); return; }
    vita::SceneData scene;
    std::string why;
    CHECK(vita::load_scene_file(file,&scene,&why));
    std::set<int> wall, ceiling;
    std::set<int> screens;
    for (const auto& d : scene.draws) {
        if (d.material_index < 0) continue;
        const auto& name = scene.materials.at(d.material_index).name;
        if (name == "P_SP09.BSPMaterials.M_LobbyFloor_04") wall.insert(d.lightmap_index);
        if (name == "i_Office.BSPMaterials.MI_OfficeMetalWhite_01") ceiling.insert(d.lightmap_index);
        if (name != "M_LCDScreens.TheShard.MI_TheShard_Widescreen_01") continue;
        const auto& v = scene.vertices.at(d.first_vertex);
        if (v.z < 400) screens.insert(int(std::round(v.x)));
    }
    CHECK(screens.count(-7469) && screens.count(-10227));
    CHECK(wall.count(3) && wall.count(0) && wall.count(8));
    CHECK(ceiling.count(1) && ceiling.count(10));
}

TEST(me_material_states_forced_export_after_sequence_unload) {
    auto dir = std::getenv("ME_MATERIAL_CAMPAIGN_PLAIN");
    if (!dir) { amrtest::skip("needs ME_MATERIAL_CAMPAIGN_PLAIN"); return; }
    ScalarWrites writes;
    {
        Linker lk;
        load(lk, dir, {"Mall_Mall_Spt", "Mall_Mall_Art_Pt2"});
        collect_scalar_writes(lk, writes);
    }
    Linker lk;
    load(lk, dir, {"Mall_Mall_Art_Pt2"});
    const auto local = settable_scalars(lk);
    const auto chapter = settable_scalars(lk, writes);
    unsigned seen = 0;
    for (auto* obj : lk.objects()) {
        if (!obj || obj->path() != "P_Generic.Elevators.MI_ElevatorButton_Single") continue;
        ++seen;
        CHECK(!local.count(obj));
        CHECK((chapter.at(obj).at("lightsingle").values == std::set<float>{0.f, 1.f}));
    }
    CHECK_EQ(seen, 1u);
}

TEST(me_material_states_arena_forced_exports) {
    auto dir = std::getenv("ME_MATERIAL_CAMPAIGN_PLAIN");
    if (!dir) { amrtest::skip("needs ME_MATERIAL_CAMPAIGN_PLAIN"); return; }
    Linker lk;
    load(lk, dir, {"FX_TextureGeneric", "Factory_Arena", "Factory_Arena_Spt"});
    const auto settable = settable_scalars(lk);
    unsigned seen = 0;
    for (auto* obj : lk.objects()) {
        if (!obj || !obj->package || obj->package->name() != "Factory_Arena") continue;
        const auto path = obj->path();
        const bool map = path == "M_LCDScreens.Arena.MI_ArenaMapCollage_01";
        if (!map && path != "M_LCDScreens.Arena.MI_ArenaMugShot_01_Drake" &&
            path != "M_LCDScreens.Arena.MI_ArenaComputerReflection_01") continue;
        ++seen;
        const auto& values = settable.at(obj);
        CHECK((values.at("off/on").values == std::set<float>{0.f, 1.f}));
        if (!map) {
            CHECK((values.at("multiplier").values == std::set<float>{0.f, 2.f}));
            continue;
        }
        Settings settings;
        settings.keep_dark = true;
        const auto blend = resolve_material(lk,obj).blend;
        const auto base = Compiler(obj,settings).compile(blend);
        auto frames = material_states(obj,blend,base,&values,false);
        screen_crossfades(obj,blend,base,settings,frames);
        CHECK_EQ(frames.size(),8u);
        if (frames.size() != 8) continue;
        // Independently identify each source texture, then compare the runtime
        // blend to the unbaked graph inside and outside the transition.
        const auto sample = [](const Program& prog, int source) {
            std::vector<ads::Plane> images;
            for (auto* tex : prog.textures) {
                // Keep the common screen mask white.
                const bool on = tex->path().find("T_Map_0") == std::string::npos ||
                                tex->path().find("T_Map_0"+std::to_string(source)) != std::string::npos;
                images.emplace_back(encode_linear_bc1("mask",std::vector<float>(48,on ? 1.f : 0.f),4,4));
            }
            std::vector<Vec> regs;
            CHECK(prog.evaluate(Streams{},images,regs));
            return regs.at(prog.color)[0];
        };
        settings.scalars["off/on"] = 1.f;
        for (int j = 0; j < 4; ++j) {
            const auto& a = frames.at(4+j);
            const auto& b = frames.at(4+(j+1)%4);
            CHECK_NEAR(a.look.turn,20.f/3,.00001f);
            CHECK_EQ(a.look.fade,5.f);
            for (float x : {.1f,.48f,.5f,.52f,.9f}) {
                settings.time = (j+x) * a.look.turn / 4;
                const auto ref = Compiler(obj,settings).compile(blend);
                const float f = std::clamp(.5f-a.look.fade*std::cos(3.14159265f*x),0.f,1.f);
                for (int k = 1; k <= 4; ++k) {
                    const float first = sample(a.program,k);
                    const float next = sample(b.program,k);
                    CHECK_NEAR(first+f*(next-first),sample(ref,k),.0001f);
                    if (x == .1f) {
                        // Remove the common reflection by switching all four maps off.
                        const float contribution = first - sample(a.program,0);
                        CHECK_NEAR(contribution,k == (j ? j : 4) ? .75f : 0.f,.0001f);
                    }
                }
            }
        }
    }
    CHECK_EQ(seen, 3u);
}

// The buttons of the lifts. Kismet lights them with a parameter, and Runner Vision paints the one that
// calls the lift.
TEST(me_material_states_retail_lift_buttons) {
    auto dir=std::getenv("ME_MATERIAL_PLAIN");
    if (!dir) { amrtest::skip("needs ME_MATERIAL_PLAIN"); return; }
    Linker lk;
    load(lk,dir,{"Escape_Intro-Off_Spt"});
    const auto settable=settable_scalars(lk);
    // Glow of a white texel: every texture 1, so only the parameters are left.
    auto glow = [](const Program& p) {
        std::vector<ads::Plane> planes(p.textures.size(),ads::Plane(encode_linear_bc1("white",std::vector<float>(48,1),4,4)));
        std::vector<Vec> reg;
        Streams uv{};
        for (auto& c : uv) c={.5f,.25f};
        CHECK(p.evaluate(uv,planes,reg));
        return reg.at(p.glow);
    };
    unsigned seen=0;
    for (const auto& [obj,values] : settable) {
        const auto path=obj->path();
        const bool call=path=="P_Generic.Elevators.MI_ElevatorButton_Single";
        if (!call && path!="P_Generic.Elevators.MI_ElevatorButton_Double") continue;
        ++seen;
        const auto blend=resolve_material(lk,obj).blend;
        Settings settings;
        settings.keep_dark=true;
        const auto base=Compiler(obj,settings).compile(blend);
        CHECK(base.complete() && base.glow>=0);
        const auto states=material_states(obj,blend,base,&values,call);
        CHECK_EQ(states.size(),call ? 3u : 1u);
        const auto authored=glow(base);
        for (const auto& s : states) {
            const auto c=glow(s.program);
            std::printf("%s authored %.3f %.3f %.3f look %.3f %.3f %.3f\n",s.look.name(path,0).c_str(),
                        authored[0],authored[1],authored[2],c[0],c[1],c[2]);
            CHECK_EQ(s.look.scalars.size(),1u);
            if (!call) {
                // LightUp 0 to 1: 0.4 to 1.4 times the blue of the arrow.
                CHECK(s.look.scalars[0].name=="lightup");
                CHECK_NEAR(c[2]/authored[2],3.5f,.01f);
                continue;
            }
            const float light=.2f+1.3f*s.look.scalars[0].value;
            const float paint[3]={.7f,0,0}, plain[3]={.029f,.612f,0};
            for (int k=0;k<3;++k) CHECK_NEAR(c[k],(s.look.runner ? paint : plain)[k]*light,.01f);
        }
    }
    CHECK_EQ(seen,2u);
}

// The box scanner of the factory blinks red or green over its own picture. The lamp of the last lift goes from blue to
// orange, and gives nothing but that colour.
TEST(me_material_states_retail_moving_colours) {
    auto dir=std::getenv("ME_MATERIAL_PLAIN");
    if (!dir) { amrtest::skip("needs ME_MATERIAL_PLAIN"); return; }
    Linker lk;
    load(lk,dir,{"Factory_Facto_Spt","Scraper_Roof-Mill_Spt"});
    unsigned seen=0;
    for (const auto& [obj,moved] : settable_colours(lk)) {
        const auto path=obj->path();
        const auto blend=resolve_material(lk,obj).blend;
        Settings settings;
        settings.keep_dark=true;
        const auto base=Compiler(obj,settings).compile(blend);
        for (const auto& [name,values] : moved) std::printf("%s %s: %zu colours, glow %d\n",path.c_str(),name.c_str(),values.size(),base.glow);
        CHECK(base.complete());
        if (path.find("BoxScan_01_Red")!=std::string::npos) {
            ++seen;
            CHECK(base.glow>=0);
            const auto& values=moved.at("blinkcolour");
            CHECK(values.count({6,0,0}) && values.count({0,0,0}) && values.count({0,3,0}) && values.count({0,6,0}));
            const auto states=material_states(obj,blend,base,nullptr,false,8,{},&moved);
            CHECK(states.size()+1>=values.size());
            for (const auto& s : states) {
                CHECK_EQ(s.look.scalars.size(),3u);
                CHECK(s.look.scalars[0].name=="blinkcolour.r" && s.look.scalars[2].name=="blinkcolour.b");
            }
        } else if (path.find("ElevatorWithGlass_01_Light")!=std::string::npos) {
            ++seen;
            CHECK(base.glow<0 && base.color>=0);
            CHECK_EQ(moved.at("lightcolour").size(),5u);
        }
    }
    CHECK_EQ(seen,2u);
}

TEST(me_material_graph_retail_selected_permutations) {
    auto dir=std::getenv("ME_MATERIAL_PLAIN");
    if (!dir) return;
    Linker lk;
    load(lk,dir,{"Escape_Intro_Spt","Escape_Intro","Escape_Off","Escape_Intro_Bac","Escape_Off_Bac","Edge_Pt1","Escape_R1"});
    auto compile = [&](std::string pkg,int index) {
        for (auto* o : lk.objects()) if (o && o->package && o->package->name()==pkg && o->export_index+1==index) {
            auto p=Compiler(o).compile(resolve_material(lk,o).blend);
            if (!p.error.empty()) throw std::runtime_error(o->path()+": "+p.error);
            return p;
        }
        throw std::runtime_error(pkg+" missing #"+std::to_string(index));
    };
    // Known independent channel values make a swapped pin or a leaked mask visible.
    auto sample = [](const Program& p, float u=.75f) {
        std::vector<ads::Plane> planes;
        for (size_t i=0;i<p.textures.size();++i) {
            TextureData t;
            t.format=TextureFormat::A8R8G8B8;
            auto& m=t.mips.emplace_back();
            m.width=m.height=1;
            m.data={192,64,128,32};
            planes.emplace_back(t);
        }
        Streams uv{};
        uv[0]={u,.5f};
        std::vector<Vec> regs;
        p.evaluate(uv,planes,regs);
        auto result=regs.at(p.color);
        result[3]=p.alpha<0 ? 1.f : regs.at(p.alpha)[0];
        return result;
    };
    auto door=compile("Escape_Intro_Spt",1020);
    CHECK_EQ(streams(door,2),3u);
    CHECK(door.trace.find("T_Doors_S")!=std::string::npos);
    CHECK_NEAR(sample(door)[0],.632043*128/255,1e-5);
    CHECK_NEAR(sample(door)[1],.00456*64/255,1e-5);
    CHECK_NEAR(sample(door,.25f)[1],64./255,1e-5);
    auto frame=compile("Escape_Intro_Spt",1399);
    CHECK_EQ(streams(frame,2),2u);
    CHECK_NEAR(sample(frame)[1],64./255+.18*(.05+(64./255-.05)*64./255),1e-5);
    auto layers=compile("Escape_Off",3387);
    CHECK_EQ(layers.textures.size(),3u);
    CHECK_EQ(streams(layers,3),2u);
    CHECK(layers.trace.find("UV1*0.5,0.5")!=std::string::npos);
    CHECK(layers.trace.find("UV1*2,2")!=std::string::npos);
    CHECK_NEAR(sample(layers)[0],std::pow(128./255,3),1e-5);
    auto metal=compile("Escape_Off",3375);
    CHECK_EQ(streams(metal,3),4u);
    CHECK(metal.reflection && metal.alpha<0);
    CHECK(metal.control_only(metal.textures.at(0)));
    auto m=sample(metal);
    CHECK_NEAR(m[0],128./255+(127./255)*.119264*.18*(5-3*127./255),1e-5);
    CHECK_EQ(m[0],m[2]);
    for (int id : {3349,3392}) {
        auto win=compile("Escape_Off",id);
        CHECK_EQ(win.textures.size(),1u);
        CHECK(win.control_only(win.textures.at(0)));
        CHECK(names().str(win.textures.at(0)->name)=="T_OfficeWindows_01_D");
        auto c=sample(win);
        CHECK_NEAR(c[0],.425905,.00001);
        CHECK_NEAR(c[1],.476177,.00001);
        CHECK_NEAR(c[2],.487765,.00001);
        CHECK_NEAR(c[3],128./255,1e-6);
    }
    auto rail=compile("Escape_Off",3344);
    CHECK(rail.fresnel && rail.reflection);
    CHECK_NEAR(sample(rail)[3],.15,1e-6);
    CHECK_NEAR(sample(compile("Escape_Off",3340))[3],32./255,1e-6);
    CHECK_NEAR(sample(compile("Escape_Intro",3700))[3],.99,1e-6);
    CHECK(compile("Escape_Intro",3689).alpha<0);
    auto facade=compile("Escape_Intro",3599);
    CHECK(facade.fresnel && facade.reflection && streams(facade,2)==2);
    // Half the light of the sky, plus its sixth power with .55 of the colour taken out, and a tint on both.
    const auto sky=reflected_light("M_GenericCubemaps.Outdoors.CM_GenericOutdoors");
    const double paint[]={128./255,64./255,192./255}, tint[]={1.25,1.3,1.4};
    const double grey=.3*std::pow(sky[0],6)+.59*std::pow(sky[1],6)+.11*std::pow(sky[2],6);
    for (int k=0;k<3;++k)
        CHECK_NEAR(sample(facade)[k],paint[k]*(1+.725*tint[k]*(.5*sky[k]+.45*std::pow(sky[k],6)+.55*grey)),1e-5);
    auto edge=compile("Edge_Pt1",2898);
    CHECK_NEAR(sample(edge)[0],128./255*(1+4*64./255+1.7*sky[0]),1e-5);
    auto disconnected=compile("Escape_Off_Bac",716);
    CHECK(disconnected.masked && disconnected.alpha<0 && disconnected.control_only(disconnected.textures.at(0)));
    // The strength of the reflection is a parameter of the material: 1, 1 and .8 in the packages.
    for (const auto& [p,strength] : {std::pair{compile("Escape_Off_Bac",715),1.},{disconnected,1.},{compile("Escape_Intro_Bac",4681),.8}}) {
        auto c=sample(p);
        for (int k=0;k<3;++k) CHECK_NEAR(c[k],96./255+sky[k]*strength*192./255,1e-5);
    }
    for (auto p : {compile("Escape_Off",3352),compile("Edge_Pt1",2932),compile("Escape_R1",2779)}) {
        CHECK_EQ(streams(p,2),2u);
        CHECK_NEAR(sample(p)[0],128./255+.07*.18,1e-5);
    }
}

// The outdoor cube of a material is a stand-in: each map shows its own CubeMapOverride there. One material cooked for two
// maps takes two values, and a cube of a room stays the same on both.
TEST(me_material_graph_outdoor_cube_is_the_one_of_the_map) {
    constexpr const char* sides[]={"FacePosX","FaceNegX","FacePosY","FaceNegY","FacePosZ","FaceNegZ"};
    const auto named=[&](Expression& cube, const char* name) {
        cube.name=names().make(name);
        for (const char* side : sides) cube.field(side,PropKind::Object,static_cast<Object*>(&cube));
    };
    Expression stand_in("TextureCube"), room("TextureCube"), first("TextureCube"), second("TextureCube");
    named(stand_in,"CM_GenericOutdoors");
    named(room,"CM_GenericIndoors");
    named(first,"CM_First");
    named(second,"CM_Second");
    const auto level=[&](Object* t) { return t==&stand_in ? 10 : t==&room ? 60 : t==&first ? 120 : 240; };
    const auto shown=[&](Object* cube, Object* sky) {
        Expression sample("MaterialExpressionTextureSample"), material("Material");
        sample.field("Texture",PropKind::Object,cube);
        material.pin("DiffuseColor",&sample);
        Settings settings;
        settings.sky=sky;
        settings.load=[&](Object* t) {
            TextureData face;
            face.format=TextureFormat::A8R8G8B8;
            auto& mip=face.mips.emplace_back();
            mip.width=mip.height=1;
            mip.data.assign(4,uint8_t(level(t)));
            return face;
        };
        const auto p=Compiler(&material,settings).compile(MaterialBlend::Opaque);
        CHECK(p.complete() && p.reflection);
        std::vector<Vec> reg;
        CHECK(p.evaluate({},{},reg));
        return reg.at(p.color)[1];
    };
    CHECK_NEAR(shown(&stand_in,&first),120/255.f,1e-4f);
    CHECK_NEAR(shown(&stand_in,&second),240/255.f,1e-4f);
    CHECK_NEAR(shown(&stand_in,nullptr),10/255.f,1e-4f);  // a map without a cube of its own keeps the stand-in
    CHECK_NEAR(shown(&room,&first),60/255.f,1e-4f);
}

// A power of zero is one from everywhere, not the middle between the front and the edge.
TEST(me_material_graph_fresnel_of_power_zero_is_one) {
    const auto shown=[](float exponent) {
        Expression edge("MaterialExpressionFresnel"), material("Material");
        edge.field("Exponent",PropKind::Float,exponent);
        material.pin("DiffuseColor",&edge);
        const auto p=Compiler(&material,Settings{}).compile(MaterialBlend::Opaque);
        CHECK(p.complete());
        CHECK_EQ(p.fresnel,exponent!=0);
        std::vector<Vec> reg;
        CHECK(p.evaluate({},{},reg));
        return reg.at(p.color)[0];
    };
    CHECK_NEAR(shown(0),1.f,1e-6f);
    CHECK_NEAR(shown(3),.5f,1e-6f);
}

// The grey paint is (red + green) / 2 plus blue times the sky reflection.
// Escape_p uses CM_SP01B (PC 0x00ecd751, 0x00e9fd24, 0x00f7ba29).
// Each pair is the mean (B-R, G-R) in codes. Compare continuous tint and
// decoded BC1 bytes separately. Vertex lighting applies gain to encoded
// colours, so the very same material can have two different BC1 images.
// A picture for the sRGB sampler (storage flags 5) holds other codes. Its `sampler` is no output of the encoder: the
// facade case computes red, B-R and G-R from the light and the sRGB formula alone.
using Tint = std::array<double,2>;
struct Facade { const char* name; double strength; Tint tint, stored, vertex; std::array<double,3> sampler; };
constexpr Facade facades[]={
    {"B_BD_Commercial.BD_Commercial_02.M_BD_16_03",1,    {.0310,-.0131},  {.0018,.0078},   {.0018,.0078}, {247.0500,.0294,-.0125}},
    {"B_BD_Commercial.BD_Commercial_02.M_BD_16_04",1,    {.2898,-.1234},  {.2938,-.3311},  {.2511,-.1262}, {198.7645,.3014,-.1290}},
    {"B_BD_Residential.BD_Residential_01.M_BDR01_01",0,  {0,0},           {0,-.7795},       {0,-.3784}, {228.1453,0,0}}, // reflection off
    {"B_BD_Residential.BD_Residential_01.M_BDR01_02",.8, {1.5691,-.6719}, {1.4065,.0470},  {1.4542,-.7224}, {211.6123,1.3868,-.6019}},
    {"B_BD_Residential.BD_Residential_01.M_BDR01_03",.8, {.2561,-.1090},  {.2485,-1.2501}, {.1949,-1.3220}, {233.7060,.2476,-.1054}},
    {"B_C_06.M_C_06_02",-1,                             {2.4403,-.1588}, {2.5098,.0924},  {2.2960,-.2084}, {189.5229,2.6225,-.1900}}, // different graph
};

double srgb_code(double x) { return 255*(x<=.0031308 ? 12.92*x : 1.055*std::pow(x,1/2.4)-.055); }

Tint facade_tint(const std::vector<uint8_t>& rgba) {
    if (rgba.empty() || rgba.size()%4) throw std::runtime_error("invalid facade pixels");
    Tint sum{};
    for (size_t j=0;j<rgba.size();j+=4)
        for (int k=0;k<2;++k) sum[k]+=int(rgba[j+2-k])-rgba[j];
    for (auto& delta : sum) delta/=rgba.size()/4;
    return sum;
}

// Red, B-R and G-R of a picture for the sampler, against the exact codes and not against what the encoder once wrote. BC1 has
// steps of 8 codes in red and blue and of 4 in green: it moves these means by up to 1.1 and .65 (with the old transfer the
// tint of `stored` is up to 1.14 from its exact one). The codes of the old transfer or another sky are further away.
void check_sampler_codes(const std::vector<uint8_t>& rgba, const Facade& f) {
    const auto tint=facade_tint(rgba);
    double red=0;
    for (size_t j=0;j<rgba.size();j+=4) red+=rgba[j]*4./rgba.size();
    std::printf("    for the sampler: red %.2f of %.2f, blue %.2f of %.2f, green %.2f of %.2f\n",
                red,f.sampler[0],tint[0],f.sampler[1],tint[1],f.sampler[2]);
    CHECK(std::abs(red-f.sampler[0])<1.25 && std::abs(tint[0]-f.sampler[1])<.75 && std::abs(tint[1]-f.sampler[2])<.75);
}

TEST(me_material_graph_facades_are_grey_paint_under_the_sky) {
    const auto *dir=std::getenv("ME_MATERIAL_PLAIN"), *data=std::getenv("ME_SP01_DATA");
    if (!dir || !data) { amrtest::skip("needs ME_MATERIAL_PLAIN and ME_SP01_DATA"); return; }
    Linker lk;
    load(lk,dir,{"Escape_Intro_Bac","Escape_p"});
    TextureCacheSet owners("",TexturePlatform::GogPC);
    for (auto& file : fs::recursive_directory_iterator(fs::path(data)/"game/TdGame/CookedPC"))
        if (NameTable::lower(file.path().extension().string())==".upk") owners.add_pc_owner(file.path().stem().string(),file.path().string());
    Object* cube=nullptr;
    for (auto* o : lk.objects())
        if (o && o->package && o->package->name()=="Escape_p" && o->cls && o->cls->path()=="Engine.WorldInfo")
            cube=apt::property(o,"CubeMapOverride").object();
    CHECK(cube && cube->path()=="M_GenericCubemaps.SP01b.CM_SP01B");
    if (!cube) return;
    const auto picture=[&](Object* obj) {
        TextureData t;
        std::string err;
        if (!load_texture(obj,owners,128,&t,&err)) throw std::runtime_error(obj->path()+": "+err);
        return t;
    };
    unsigned seen=0;
    for (auto* o : lk.objects()) {
        if (!o || !o->package || o->package->name()!="Escape_Intro_Bac" || !is_material_object(o)) continue;
        const auto* f=std::find_if(std::begin(facades),std::end(facades),[&](const Facade& x) { return o->path()==x.name; });
        if (f==std::end(facades)) continue;
        ++seen;
        Settings settings;
        settings.load=picture;
        settings.sky=cube;
        const auto p=Compiler(o,settings).compile(resolve_material(lk,o).blend);
        std::vector<float> light;
        const auto out=bake(p,picture,128,nullptr,0,0,scalar(1),false,true,0,.5f,&light,Headroom::Linear);
        CHECK(out.valid);
        // The picture itself, without the graph.
        const auto drawn=std::find_if(p.textures.begin(),p.textures.end(),[](Object* t) { return t->path().find("_D")!=std::string::npos; });
        if (drawn==p.textures.end()) { CHECK(false); continue; }
        const ads::Plane paint(picture(*drawn));
        const auto sky=mean_reflection(cube,settings.load);
        CHECK(sky[2]>sky[0] && sky[0]>sky[1]);
        double blue=0, over[2]{}, code[2]{}, sampler[3]{};
        const size_t n=light.size()/3, side=128;
        for (size_t i=0;i<side*side;++i) blue+=paint.sample((i%side+.5f)/side,(i/side+.5f)/side,2)/(side*side);
        for (size_t i=0;i<n;++i) for (int k=0;k<2;++k) {
            const auto shown=[&](int c) { return 255*vita::xbox_linear_to_gamma_fast(under_gain(light[i*3+c],out.gain,Headroom::Linear)); };
            over[k]+=(light[i*3+2-k]-light[i*3])/n;
            code[k]+=(shown(2-k)-shown(0))/n;
        }
        for (size_t i=0;i<n;++i) {
            const auto code_of=[&](int c) { return srgb_code(under_gain(light[i*3+c],out.gain,Headroom::Linear)); };
            const double red=code_of(0);
            sampler[0]+=red/n; sampler[1]+=(code_of(2)-red)/n; sampler[2]+=(code_of(1)-red)/n;
        }
        const auto stored=[](const graph::Result& result) {
            CHECK(result.valid && result.image.format==TextureFormat::DXT1 && result.image.srgb);
            return facade_tint(cooked_plane(result).pixels);
        };
        const auto kept=stored(out);
        const auto vertex=stored(bake(p,picture,128,nullptr,0,0,scalar(1),true,true,0,.5f,nullptr,Headroom::Encoded));
        std::printf("%s blue of the picture %.4f, light over red %.5f %.5f, codes %.2f %.2f, in BC1 %.2f %.2f\n",f->name,blue,over[0],over[1],code[0],code[1],kept[0],kept[1]);
        for (int k=0;k<3;++k) CHECK_NEAR(sampler[k],f->sampler[k],.01);
        const auto hardware=bake(p,picture,128,nullptr,0,0,scalar(1),false,true,0,.5f,nullptr,Headroom::Linear,false,nullptr,-1,true);
        CHECK(hardware.valid && hardware.image.format==TextureFormat::DXT1);
        check_sampler_codes(cooked_plane(hardware).pixels,*f);
        for (int k=0;k<2;++k) {
            if (f->strength>=0) CHECK_NEAR(over[k],f->strength*blue*(sky[2-k]-sky[0]),2e-4);
            CHECK_NEAR(code[k],f->tint[k],.01);
            CHECK_NEAR(kept[k],f->stored[k],.01);
            CHECK_NEAR(vertex[k],f->vertex[k],.01);
        }
    }
    CHECK_EQ(seen,std::size(facades));
}

TEST(me_material_graph_vertex_emission_requires_linear_rgb) {
    Program p;
    const int v=p.emit({Op::Vertex});
    const int rgb=p.select(v,7);
    const int constant=p.emit({Op::Constant,0,0,0,{1.3f,1.f,.7f,1.f},4});
    const int tint=p.select(constant,7);
    p.color=p.emission=p.emit({Op::Multiply,rgb,tint});
    CHECK(vertex_emission(p)==p.code[constant].value);
    p.emitter=true;
    CHECK(!vertex_emission(p));
    p.emitter=false;
    p.alpha=p.select(v,8);
    CHECK(!vertex_emission(p));
    p.alpha=-1;
    p.color=p.emission=p.emit({Op::Multiply,rgb,rgb});
    CHECK(!vertex_emission(p));
    p.color=p.emission=p.emit({Op::Multiply,p.select(v,8),tint});
    CHECK(!vertex_emission(p));
}

// Compare the interpolated attributes of the cooked triangles with the
// retail mesh. The post pass reads the Xbox transfer, not a power of 2.2.
void check_dome(Linker& lk, const fs::path& stage, const char* file, const char* asset,
                const char* material, Vec scale, size_t triangles, unsigned instances) {
    const std::string path="L_Skydome.Skydomes.";
    RenderMesh mesh;
    std::string err;
    auto* obj=lk.find(path+asset,"StaticMesh");
    if (!obj || !load_static_mesh(lk,obj,&mesh,&err)) throw std::runtime_error(path+asset+": "+err);
    CHECK_EQ(mesh.indices.size(),3*triangles);
    vita::SceneData scene;
    if (!vita::load_scene_file((stage/file).string(),&scene,&err)) throw std::runtime_error(err);
    auto plane=[&](int slot) {
        TextureData image;
        const auto name=stage/"textures"/scene.textures.at(slot);
        if (!read_vita_texture(name.string(),&image,&err)) throw std::runtime_error(err);
        CHECK(!image.srgb && image.mips.size()==1);
        return ads::Plane(image,ads::Plane::Source::CookedGraph);
    };
    float worst[3]{}, encoded=0, linear=0;
    unsigned draws=0;
    for (const auto& d : scene.draws) {
        if (d.material_index<0) continue;
        const auto& m=scene.materials.at(d.material_index);
        if (m.name!=path+material) continue;
        ++draws;
        CHECK_EQ(d.index_count,mesh.indices.size());
        CHECK(!(m.flags & vita::kMaterialVertexLight) && m.texture_index>=0 && d.lightmap_index>=0);
        if (d.index_count!=mesh.indices.size() || m.texture_index<0 || d.lightmap_index<0) continue;
        const auto& lm=scene.lightmaps.at(d.lightmap_index);
        CHECK((lm.flags & 2) && m.has_base_tint());
        const auto rg=plane(m.texture_index), blue=plane(lm.texture_index);
        // emit assigns local indices on first use, then reverses winding
        // for mirrored instances. The first triangle tells us which.
        const bool flip=scene.indices.at(d.first_index+1)==2;
        for (size_t t=0;t<mesh.indices.size();t+=3) {
            Vec uv[3],rgb[3];
            for (int j=0;j<3;++j) {
                const auto i=scene.indices.at(d.first_index+t+(flip && j ? 3-j : j));
                const auto& v=scene.vertices.at(d.first_vertex+i);
                uv[j]={half_to_float(v.u),half_to_float(v.v),
                       half_to_float(v.u2)*lm.uv_scale[0]+lm.uv_bias[0],
                       half_to_float(v.v2)*lm.uv_scale[1]+lm.uv_bias[1]};
                const auto packed=mesh.vertex_colors.at(mesh.indices[t+j]);
                for (int k=0;k<3;++k) rgb[j][k]=scale[k]*float((packed>>(16-8*k))&255)/255;
            }
            // All corners, all edge midpoints and the centroid.
            for (int n=1;n<=3;++n) for (int a=0;a<(n==3 ? 1 : 3);++a) {
                Vec at{},ref{};
                for (int j=0;j<n;++j) for (int k=0;k<4;++k) {
                    at[k]+=uv[(a+j)%3][k]/n;
                    if (k<3) ref[k]+=rgb[(a+j)%3][k]/n;
                }
                for (int k=0;k<3;++k) {
                    const float light=rg.sample(at[0],at[1],k)*m.base_color(k,true)*m.diffuse_gain()*
                                      blue.sample(at[2],at[3],k);
                    const float code=vita::xbox_linear_to_gamma_fast(light);
                    const float error=std::abs(vita::xbox_gamma_to_linear_fast(code)-std::min(1.f,ref[k]));
                    linear=std::max(linear,std::abs(light-ref[k]));
                    worst[n-1]=std::max(worst[n-1],error);
                    encoded=std::max(encoded,std::abs(code-vita::xbox_linear_to_gamma_fast(ref[k])));
                }
            }
        }
    }
    CHECK_EQ(draws,instances);
    std::printf("%s draws=%u triangles=%zu linear=%.8f Xbox corners=%.8f edges=%.8f centres=%.8f code255=%.5f\n",
                material,draws,triangles,linear,worst[0],worst[1],worst[2],255*encoded);
    // At most half a half-float step at the largest UV, scaled by the
    // ramp and Sunset's 1.3 multiplier. The transfer itself is lossy.
    CHECK(linear<=1.3f/2048);
    CHECK(*std::max_element(worst,worst+3)<=2.f/255);
    CHECK(encoded<=.25f/255);
}

TEST(me_material_graph_shard_vertex_emission) {
    auto root=std::getenv("ME_SHARD_STAGE"), plain=std::getenv("ME_MATERIAL_CAMPAIGN_PLAIN");
    if (!root || !plain) { amrtest::skip("requires ME_SHARD_STAGE and ME_MATERIAL_CAMPAIGN_PLAIN"); return; }
    Linker lk;
    load(lk,plain,{"Scraper_Ext_Lgts","Scraper_Heli_Bac"});
    const char* file="E5/scene/Scraper_p.vsc";
    check_dome(lk,root,file,"Skydome_SP09","M_Skydome_SP09",{.2f,.3f,.6f},3640,1);
    check_dome(lk,root,file,"S_Skydome_Night","M_Skydome_Night",scalar(.8f),3640,1);
}

TEST(me_material_graph_sunset_vertex_emission) {
    auto root=std::getenv("ME_SUBWAY_STAGE"), plain=std::getenv("ME_MATERIAL_CAMPAIGN_PLAIN");
    if (!root || !plain) { amrtest::skip("requires ME_SUBWAY_STAGE and ME_MATERIAL_CAMPAIGN_PLAIN"); return; }
    Linker lk;
    load(lk,plain,{"Subway_NxtPlat"});
    check_dome(lk,root,"E11/scene/Subway_p.vsc","S_Skydome_Sunset_SP04","M_Skydome_Sunset_SP04",{1.3f,1,1},8280,2);
}

TEST(me_material_graph_shard_lit_additive_mask) {
    auto root=std::getenv("ME_SHARD_STAGE");
    if (!root) { amrtest::skip("requires ME_SHARD_STAGE"); return; }
    vita::SceneData scene;
    std::string err;
    if (!vita::load_scene_file((fs::path(root)/"E1/scene/Scraper_p.vsc").string(),&scene,&err))
        throw std::runtime_error(err);
    unsigned seen=0;
    for (const auto& m : scene.materials) {
        if (m.name!="P_SP09.InstanceMats.M_Sprites_01") continue;
        ++seen;
        CHECK(m.flags & vita::kMaterialAdditive);
        CHECK(m.flags & vita::kMaterialVertexLight);
        CHECK(!m.is_beam());
        TextureData t;
        auto file=fs::path(root)/"textures"/scene.textures.at(m.texture_index);
        if (!read_vita_texture(file.string(),&t,&err)) throw std::runtime_error(err);
        CHECK(t.format==TextureFormat::DXT1);
        std::vector<uint8_t> rgba;
        if (!decode_texture_mip(t.mips.at(0),t.format,&rgba,&err)) throw std::runtime_error(err);
        int low=255,high=0;
        for (size_t j=0;j<rgba.size();j+=4) {
            low=std::min(low,int(rgba[j]));
            high=std::max(high,int(rgba[j]));
        }
        CHECK(low==0 && high>0);
    }
    CHECK_EQ(seen,1u);
}

TEST(me_material_graph_flight_readback_and_budget) {
    auto root=std::getenv("ME_MATERIAL_FLIGHT");
    if (!root) return;
    for (auto zone : {"E0","E2"}) {
        const auto dir=fs::path(root)/zone/"scene";
        vita::SceneData scene;
        std::string err;
        if (!vita::load_scene_file((dir/"Escape_p.vsc").string(),&scene,&err))
            throw std::runtime_error(err);
        size_t bytes=0;
        for (auto& name : scene.textures) {
            VitaTextureChain chain;
            if (!scan_vita_texture_chain((fs::path(root)/"textures"/name).string(),&chain,&err))
                throw std::runtime_error(err);
            bytes+=vita_texture_scene_arena_bytes(chain,true);
        }
        auto block=[](size_t n) { return (n+262143)/262144*262144; };
        CHECK(block(bytes+16)+block(24*scene.vertices.size())+block(2*scene.indices.size()) < 70u*1024*1024);
        std::set<std::string> seen;
        for (const auto& m : scene.materials) {
            bool for_sampler=false;
            auto pixels=[&](TextureFormat format) {
                TextureData t;
                auto file=fs::path(root)/"textures"/scene.textures.at(m.texture_index);
                if (!read_vita_texture(file.string(),&t,&err)) throw std::runtime_error(err);
                for_sampler=t.hardware_srgb;
                CHECK(t.format==format);
                std::vector<uint8_t> rgba;
                if (!decode_texture_mip(t.mips.at(0),format,&rgba,&err)) throw std::runtime_error(err);
                return rgba;
            };
            if (m.name=="P_SP01.Materials.M_OfficeWindows_01") {
                CHECK(m.flags & vita::kMaterialTranslucent);
                auto rgba=pixels(TextureFormat::DXT5);
                int low=255,high=0;
                for (size_t j=3;j<rgba.size();j+=4) {
                    low=std::min(low,int(rgba[j]));
                    high=std::max(high,int(rgba[j]));
                }
                CHECK(low<high && high<255);
                CHECK_NEAR(vita::xbox_gamma_to_linear(rgba[0]/255.f),.426,.05);
                seen.insert("window");
            }
            if (m.name=="i_Office.OfficeRailings_01.M_OfficeRailings_02_Glass") {
                if (m.flags & vita::kMaterialVertexLight) {
                    CHECK(!m.has_base_tint());
                    auto rgba=pixels(TextureFormat::DXT1);
                    CHECK_EQ(rgba.size(),4u*4u*4u);
                    CHECK_NEAR(m.opacity(),38./255,1e-6);
                    seen.insert("lit rail");
                } else CHECK_NEAR(m.opacity(),38./255,1e-6);
                seen.insert("rail");
            }
            if (m.name=="P_SP01.SP01_GlassWallFrosted_01.M_SP01_GlassWallFrosted_01") {
                CHECK_NEAR(m.opacity(),252./255,1e-6);
                seen.insert("near");
            }
            if (m.name=="P_Generic.Doors.M_Doors_Generic_01_OneWay") {
                auto rgba=pixels(TextureFormat::DXT1);
                size_t red=0;
                for (size_t i=0;i<rgba.size();i+=4) red+=rgba[i]>2*rgba[i+1];
                CHECK(red>rgba.size()/40 && red<rgba.size()/5);
                seen.insert("door");
            }
            if (m.name=="B_C_06.M_C_06_02" || m.name=="B_BD_Commercial.BD_Commercial_02.M_BD_16_03" ||
                m.name=="B_BD_Commercial.BD_Commercial_02.M_BD_16_04" ||
                m.name.find("B_BD_Residential.BD_Residential_01.M_BDR01_0")==0) {
                const auto rgba=pixels(TextureFormat::DXT1);
                const auto tint=facade_tint(rgba);
                const auto* f=std::find_if(std::begin(facades),std::end(facades),[&](const Facade& x) { return m.name==x.name; });
                CHECK(f!=std::end(facades));
                if (f==std::end(facades)) continue;
                seen.insert("facade");
                if (for_sampler) {
                    CHECK(!(m.flags & vita::kMaterialVertexLight));  // its gain works on the codes of the old transfer
                    std::printf("%s %s\n",zone,f->name);
                    check_sampler_codes(rgba,*f);
                    continue;
                }
                const auto& expected=(m.flags & vita::kMaterialVertexLight) ? f->vertex : f->stored;
                std::printf("%s %s blue %.2f of %.2f, green %.2f of %.2f\n",zone,f->name,tint[0],expected[0],tint[1],expected[1]);
                CHECK(std::abs(tint[0]-expected[0])<.3 && std::abs(tint[1]-expected[1])<.3);
            }
        }
        CHECK(seen.count("near") && seen.count("facade"));
        if (std::string(zone)=="E2") CHECK(seen.count("lit rail") && seen.count("rail") && seen.count("window"));
        else CHECK(seen.count("door"));
    }
}

// The painted lines of the stations (MID_StraightLine_01): one colour, no texture. The bake has no picture for it, a decal needs one.
TEST(me_material_graph_decal_of_one_colour_has_a_picture) {
    const auto load = [](Object*) { return TextureData{}; };
    for (const Vec colour : {Vec{.25f, .64f, 1.f, 0}, Vec{2.25f, 1.44f, 1.f, 0}}) {
        Program p;
        p.color = p.emit({Op::Constant, 0, 0, 0, colour, 3});
        CHECK(bake(p, load, 128).image.mips.empty());
        std::string rule;
        const auto decal = bake_decal_factor(p, load, 128, nullptr, 0, 0, rule);
        CHECK(decal.valid);
        if (!decal.valid) continue;
        CHECK_EQ(decal.brightens, colour[0] > 1);
        CHECK(decal.image.width == 4 && decal.image.height == 4 && decal.image.srgb);
        std::vector<uint8_t> bytes;
        std::string why;
        CHECK_EQ(decal.image.mips.size(), 1u);
        CHECK(decode_texture_mip(decal.image.mips.at(0), decal.image.format, &bytes, &why));
        // The root of the factor: alpha holds what the colours share when it goes above one.
        for (int k = 0; k < 3; ++k)
            CHECK_NEAR(bytes.at(size_t(k)) / 255.f + (decal.brightens ? bytes.at(3) / 255.f : 0.f), std::sqrt(colour[size_t(k)]), .02f);
    }
}

// The foam of the storm drain slides over the water. A decal is one stored picture, so it stands where it begins.
// The shadow of the fan in the subway turns: it stands at the angle it begins with.
TEST(me_material_graph_a_decal_that_slides_has_a_still_picture) {
    auto dir=std::getenv("ME_MATERIAL_CAMPAIGN_PLAIN");
    if (!dir) return;
    struct Moving { const char* maps; const char* path; const char* name; const char* node; };
    for (const Moving& c : {Moving{"Stormdrain_StdP","StormDrainWater_01.MD_WaterFoam_01","MD_WaterFoam_01","Panner"},
                            Moving{"Subway_FanP","FX_LevelEffects.Materials.MI_FX_LevelFX_Decal_FanDecal_01","MI_FX_LevelFX_Decal_FanDecal_01","Rotator"}}) {
        Linker lk;
        std::vector<std::string> maps;
        for (auto& f : fs::directory_iterator(dir)) {
            auto stem=f.path().stem().string();
            if (f.path().extension()==".upk" && stem.find(c.maps)==0) maps.push_back(stem);
        }
        std::sort(maps.begin(),maps.end());
        load(lk,dir,maps);
        Object* material=nullptr;
        for (auto* o : lk.objects())
            if (o && o->package && o->path().find(c.path)!=std::string::npos && is_material_object(o) &&
                names().str(o->name)==c.name) material=o;
        CHECK(material!=nullptr);
        if (!material) continue;
        const auto blend=resolve_material(lk,material).blend;
        CHECK(blend==MaterialBlend::Modulate);
        const auto moving=Compiler(material).compile(blend);
        CHECK(!moving.complete() && moving.error.find(c.node)!=std::string::npos);
        Settings settings;
        settings.still=true;
        const auto still=Compiler(material,settings).compile(blend);
        std::printf("    %s: %s\n",c.name,still.error.empty() ? "still" : still.error.c_str());
        CHECK(still.complete());
        // The shadow of the fan has a clock of its own that stands: -0.0544 times 3.14, 9.8 degrees.
        if (std::string(c.node)=="Rotator") {
            float turn=0;
            for (const auto& n : still.code)
                if (n.op==Op::Constant && n.width==2 && n.value[1]!=n.value[0] && n.value[0]>.9f) turn=std::atan2(-n.value[1],n.value[0]);
            CHECK_NEAR(turn*57.29578f,-9.79f,.05f);
        }
    }
}

// The waterfalls of the storm drain slide over their mesh. Refused, they were drawn as one grey, opaque wall. At rest they
// have the picture and the coverage of the PC at time 0. The same for all the surfaces of the game that slide or turn.
// The outline of a waterfall is on one UV and its water on another, and its nine sheets lie on each other in both.
TEST(me_material_graph_sheets_on_each_other_keep_their_outline) {
    auto dir=std::getenv("ME_MATERIAL_CAMPAIGN_PLAIN"), game=std::getenv("ME_GAME");
    if (!dir || !game) { amrtest::skip("set ME_MATERIAL_CAMPAIGN_PLAIN and ME_GAME"); return; }
    std::vector<std::string> maps;
    for (auto& f : fs::directory_iterator(dir)) {
        auto stem=f.path().stem().string();
        if (f.path().extension()==".upk" && stem.find("Stormdrain_StdE")==0) maps.push_back(stem);
    }
    if (maps.empty()) return;
    std::sort(maps.begin(),maps.end());
    Linker lk;
    load(lk,dir,maps);
    TextureCacheSet owners("",TexturePlatform::GogPC);
    for (auto& f : fs::recursive_directory_iterator(fs::path(game)/"TdGame"/"CookedPC"))
        if (f.path().extension()==".upk") owners.add_pc_owner(f.path().stem().string(),f.path().string());
    for (auto* o : lk.objects()) {
        if (!o || !o->package || !o->cls || o->path()!="P_SP02.StormDrainWater_01.S_StormDrainWater_01") continue;
        RenderMesh mesh;
        std::string error;
        CHECK(load_static_mesh(lk,o,&mesh,&error));
        const auto& s=mesh.sections.at(0);
        Settings settings;
        settings.still=true;
        auto p=Compiler(s.material,settings).compile(MaterialBlend::Translucent);
        add_moments(p,[&](float clock) {
            settings.clock=clock;
            return Compiler(s.material,settings).compile(MaterialBlend::Translucent);
        });
        CHECK_EQ(p.moments.size(),size_t(31));
        const auto read=[&](Object* tex) {
            TextureData t;
            if (!load_texture(tex,owners,128,&t,&error)) throw std::runtime_error(error);
            return t;
        };
        const auto out=bake(p,read,128,&mesh,s.first_index,s.index_count);
        CHECK(out.valid && !out.image.mips.empty());
        if (!out.valid) return;
        CHECK(out.uv.channel==0 && out.uv.u==1 && out.uv.v==1);
        const auto plane=cooked_plane(out);
        CHECK_EQ(plane.w,256);
        float least=1, most=0, sum=0;
        for (int y=0;y<plane.h;++y) for (int x=0;x<plane.w;++x) {
            const float a=plane.at(x,y,3);
            least=std::min(least,a);
            most=std::max(most,a);
            sum+=a;
        }
        std::printf("    coverage %.3f to %.3f, mean %.4f\n",least,most,sum/(plane.w*plane.h));
        CHECK(least<.02f && most<.5f);  // no wall
        CHECK(sum/(plane.w*plane.h)>.004f);
        if (const char* path=std::getenv("ME_SHEET_PICTURE")) {
            std::ofstream f(path,std::ios::binary);
            f<<"P7\nWIDTH "<<plane.w<<"\nHEIGHT "<<plane.h<<"\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n";
            for (int y=0;y<plane.h;++y) for (int x=0;x<plane.w;++x) for (int k=0;k<4;++k)
                f.put(char(std::lround(255*std::pow(std::clamp(plane.at(x,y,k),0.f,1.f),k<3 ? 1/2.2f : 1.f))));
        }
        return;
    }
    CHECK(false);
}

TEST(me_material_graph_a_surface_that_slides_has_a_still_picture) {
    auto dir=std::getenv("ME_MATERIAL_CAMPAIGN_PLAIN");
    if (!dir) return;
    unsigned refused=0, saved=0, falls=0;
    std::set<std::string> texts;
    for (auto prefix : {"Edge","Escape","Stormdrain","Cranes","Subway","Mall","Factory","Boat","Convoy","Scraper"}) {
        std::vector<std::string> maps;
        for (auto& f : fs::directory_iterator(dir)) {
            auto stem=f.path().stem().string();
            if (f.path().extension()==".upk" && stem.find(prefix)==0) maps.push_back(stem);
        }
        if (maps.empty()) continue;
        std::sort(maps.begin(),maps.end());
        Linker lk;
        load(lk,dir,maps);
        std::map<std::string,std::string> seen;
        for (auto* o : lk.objects()) {
            if (!o || !o->package || !is_material_object(o) || seen.count(o->path())) continue;
            const auto blend=resolve_material(lk,o).blend;
            if (blend==MaterialBlend::Modulate) continue;
            const auto moving=Compiler(o).compile(blend);
            if (moving.complete() || (moving.error.find("MaterialExpressionPanner")==std::string::npos &&
                                      moving.error.find("MaterialExpressionRotator")==std::string::npos)) continue;
            Settings settings;
            settings.still=true;
            const auto still=Compiler(o,settings).compile(blend);
            ++refused;
            saved+=still.complete();
            if (rolling_text(o,blend,still)) texts.insert(o->path());
            seen.emplace(o->path(),still.complete() ? "still" : still.error);
            if (o->path().find("StormDrainWater_01.M_StormDrainWater_01")==std::string::npos) continue;
            ++falls;
            CHECK(blend==MaterialBlend::Translucent && still.complete() && still.alpha>=0);
        }
        for (const auto& [name,what] : seen) std::printf("    %s\t%s\t%s\n",prefix,name.c_str(),what.c_str());
    }
    std::printf("    %u materials slide or turn, %u of them have a still picture\n",refused,saved);
    CHECK(falls>0);
    CHECK(saved>0);
    // The news of the seven lifts, and nothing else, gets a picture that can be read.
    for (const auto& text : texts) {
        std::printf("    rolls: %s\n",text.c_str());
        CHECK(text.find("ElevatorNewsCasts")!=std::string::npos);
    }
    CHECK_EQ(texts.size(),size_t(7));
}

TEST(me_material_graph_campaign_opacity_and_ads) {
    auto dir=std::getenv("ME_MATERIAL_CAMPAIGN_PLAIN");
    if (!dir) return;
    unsigned calculated=0, unresolved=0, ads_count=0, doors=0, unknown_doors=0, packages=0;
    unsigned dynamic=0, spatial=0, scalar_count=0, masters=0, absent=0;
    std::set<std::string> failures;
    for (auto prefix : {"Tutorial","Edge","Escape","Stormdrain","Cranes","Subway","Mall","Factory","Boat","Convoy","Scraper"}) {
        std::vector<std::string> maps;
        for (auto& f : fs::directory_iterator(dir)) {
            auto stem=f.path().stem().string();
            if (f.path().extension()==".upk" && stem.find(std::string(prefix)+"_")==0) maps.push_back(stem);
        }
        CHECK(!maps.empty());
        packages+=unsigned(maps.size());
        std::sort(maps.begin(),maps.end());
        Linker lk;
        load(lk,dir,maps);
        for (auto* o : lk.objects()) {
            if (!o || !o->package || !is_material_object(o) || o->export_index<0 ||
                o->package->name().find(std::string(prefix)+"_")!=0) continue;
            const auto path=NameTable::lower(o->path());
            const auto info=resolve_material(lk,o);
            if (ad_material(info).mask) ++ads_count;
            if (path.find("door")!=std::string::npos && diffuse::Inputs::pin(diffuse::Inputs(o).base,"DiffuseColor")) {
                auto p=Compiler(o).compile(info.blend);
                ++doors;
                if (p.color<0) {
                    if (unknown_doors<6) std::printf("door %s %s\n",path.c_str(),p.error.c_str());
                    ++unknown_doors;
                }
            }
            if (info.blend!=MaterialBlend::Translucent ||
                (path.find("glass")==std::string::npos && path.find("window")==std::string::npos)) continue;
            auto* root=diffuse::Inputs::pin(diffuse::Inputs(o).base,"Opacity");
            if (!root) {
                if (apt::is_a(o,"Material")) ++absent;
                continue;
            }
            if (apt::is_a(root,"MaterialExpressionConstant")) continue;
            ++calculated;
            if (apt::is_a(o,"Material")) ++masters;
            const auto p=Compiler(o).compile(info.blend);
            if (p.alpha<0) {
                if (failures.insert(path).second) std::printf("unresolved %s %s\n",path.c_str(),p.error.c_str());
                ++unresolved;
            } else if (p.code[p.alpha].streams & (vertex_input | view_input)) {
                ++dynamic;
                CHECK(p.trace.find("coverage=")!=std::string::npos);
                CHECK(!bake(p,[](Object*) { return TextureData{}; },4).valid);
            }
            else {
                // Coverage is compiled first. Isolate that subgraph from
                // colour-only textures and exercise the real packing path.
                auto alpha=p;
                alpha.code.resize(p.alpha+1);
                alpha.color=alpha.glow=-1;
                size_t inputs=0;
                for (auto& n : alpha.code)
                    if (n.op==Op::Sample) inputs=std::max(inputs,size_t(n.b+1));
                alpha.textures.resize(inputs);
                auto source=[](Object*) {
                    return encode_linear_bc1("probe",std::vector<float>(48,.25f),4,4);
                };
                if (p.code[p.alpha].streams) {
                    ++spatial;
                    auto result=bake(alpha,source,4);
                    CHECK(result.valid && result.image.format==TextureFormat::DXT5);
                    continue;
                }
                ++scalar_count;
                std::vector<Vec> regs;
                std::vector<ads::Plane> planes(inputs,ads::Plane(source(nullptr)));
                alpha.evaluate({},planes,regs);
                float a=regs.at(p.alpha)[0];
                if (!std::isfinite(a) || a>=.98f)
                    std::printf("check authored scalar %s %f %s\n",path.c_str(),a,p.trace.c_str());
                CHECK(std::isfinite(a));
                auto result=bake(alpha,source,4);
                CHECK(result.valid && result.opacity.has_value());
                if (!result.opacity) continue;
                CHECK_NEAR(*result.opacity,std::clamp(a,0.f,1.f),1e-6);
                if (std::lround(*result.opacity*255)==255) CHECK(a>=.98f);
            }
        }
    }
    std::printf("calculated=%u unresolved=%u ads=%u doors=%u unknown_doors=%u\n",
                calculated,unresolved,ads_count,doors,unknown_doors);
    std::printf("masters=%u dynamic=%u spatial=%u scalar=%u absent=%u\n",masters,dynamic,spatial,scalar_count,absent);
    // The audit counted unconnected opacity pins in "non-literal".
    // Keep them separate from the evaluated graphs and MIC overrides.
    CHECK_EQ(packages,633u);
    CHECK_EQ(masters,889u);
    CHECK_EQ(absent,4u);
    CHECK_EQ(calculated,924u);
    CHECK_EQ(dynamic+spatial+scalar_count,calculated);
    CHECK_EQ(unknown_doors,0u);
    CHECK(ads_count>=420);
    CHECK_EQ(unresolved,0u);
    CHECK(doors>=892);
}

} // namespace

// The birds and the bats: four pictures side by side, or two rows of two. Left to right, then the next row (0x00f3cdaa).
TEST(me_particle_flip_book_shows_its_pictures_in_order) {
    for (const int columns : {4,2}) {
        const int rows = 4/columns;
        TextureData t;
        t.format = TextureFormat::A8R8G8B8;
        t.srgb = false;
        TextureMip m;
        m.width = 8*columns, m.height = 8*rows;
        for (int y = 0; y < m.height; ++y) for (int x = 0; x < m.width; ++x) {
            const uint8_t v = uint8_t(60*(1+x/8+columns*(y/8)));  // 60, 120, 180, 240
            m.data.insert(m.data.end(),{v,v,v,255});
        }
        t.mips.push_back(m);
        particle::Graph g;
        auto& p = g.program;
        const int page = p.emit({Op::Page,p.emit({Op::Coord,0,0,0,{1,1}}),0,0,{float(columns),float(rows),.125f}});
        Node sample{Op::Sample,page,0};
        sample.clamp_u = sample.clamp_v = true;
        g.opacity = p.select(p.emit(sample),1);
        g.emission = p.constant(0);
        g.blend = MaterialBlend::Translucent;
        g.images.emplace_back(t);

        particle::Measure see(g);
        for (int tick = 0; tick < 8; ++tick) {
            see.time = .125f*tick+.01f;
            CHECK_NEAR(see(.5f,.5f,{1,1,1,1},{0,0,0}).opacity,60*(1+tick%4)/255.f,.002f);
        }
        const auto book = particle::book_of(p);
        CHECK(book.columns == columns && book.rows == rows && book.step == .125f);
        CHECK(particle::speed_of(p) == 0);
        // The sheet of the console holds the same four, two by two.
        const auto fitted = particle::fit(g,16,16,2,book.step);
        CHECK(fitted.mean < 2);
        CHECK(fitted.look.fade == particles::Fade::Full);  // nothing of the particle fades it
        for (int i = 0; i < 4; ++i)
            CHECK_NEAR(fitted.picture.alpha[size_t(4+8*(i%2))+16*size_t(4+8*(i/2))]*fitted.look.strength,60*(1+i)/255.f,.002f);
    }
}

// The flames of the guns: red and green choose one of four pictures, each at a half, and blue is the light.
TEST(me_particle_flame_is_chosen_by_red_and_green) {
    TextureData t;
    t.format = TextureFormat::A8R8G8B8;
    t.srgb = false;
    TextureMip m;
    m.width = m.height = 16;
    for (int y = 0; y < 16; ++y) for (int x = 0; x < 16; ++x) {
        const uint8_t v = uint8_t(60*(1+x/8+2*(y/8)));
        m.data.insert(m.data.end(),{v,v,v,255});
    }
    t.mips.push_back(m);
    particle::Graph g;
    auto& p = g.program;
    const int half = p.constant(.5f), colour = p.emit({Op::Vertex});
    const auto side = [&](int bit) {
        return p.emit({Op::Lerp,p.constant(0),half,p.emit({Op::Greater,p.select(colour,bit),half})});
    };
    const int column = side(1);
    CHECK(!particle::picks(p));  // one half is not a choice among four
    const int corner = p.emit({Op::Append,column,side(2)});
    const int at = p.emit({Op::Add,p.emit({Op::Coord,0,0,0,{.5f,.5f}}),corner});
    g.opacity = p.emit({Op::Multiply,p.select(p.emit({Op::Sample,at,0}),1),p.select(colour,8)});
    g.emission = p.emit({Op::Multiply,p.emit({Op::Constant,0,0,0,{4,2,1,0},3}),p.select(colour,4)});
    g.blend = MaterialBlend::Additive;
    g.images.emplace_back(t);
    CHECK(particle::picks(p));
    const auto fitted = particle::fit(g,16,16,2,0,true);
    CHECK(fitted.mean < 2);
    CHECK(fitted.look.pick && fitted.look.side == 2 && fitted.look.tint_picture && fitted.look.fade == particles::Fade::Once);
    CHECK_NEAR(fitted.look.picture[0]/fitted.look.picture[2],4,.01);
    for (int i = 0; i < 4; ++i)
        CHECK_NEAR(fitted.picture.alpha[size_t(4+8*(i%2))+16*size_t(4+8*(i/2))]*fitted.look.strength,60*(1+i)/255.f,.002f);
}

// The laser of a marksman: its picture widens with 1/distance, so from far it fills the plane and near the eye it is a line.
// Its red, 8 in every emitter, also makes it cover more.
TEST(me_particle_beam_is_measured_at_every_distance) {
    TextureData t;
    t.format = TextureFormat::A8R8G8B8;
    t.srgb = false;
    TextureMip m;
    m.width = m.height = 16;
    for (int y = 0; y < 16; ++y) for (int x = 0; x < 16; ++x) {
        const uint8_t v = y >= 4 && y < 12 ? 255 : 0;
        m.data.insert(m.data.end(),{v,v,v,255});
    }
    t.mips.push_back(m);
    particle::Graph g;
    auto& p = g.program;
    const int depth = p.select(p.emit({Op::View,0,1}),4), half = p.constant(.5f);
    const int across = p.emit({Op::Subtract,p.emit({Op::Coord,0,0,0,{1,1}}),half});
    const int near = p.emit({Op::Multiply,p.emit({Op::Divide,p.constant(250),depth}),across});
    Node sample{Op::Sample,p.emit({Op::Add,near,half}),0};
    sample.clamp_u = sample.clamp_v = true;
    const int red = p.emit({Op::Multiply,p.select(p.emit({Op::Vertex}),1),p.constant(.1f)});
    g.opacity = p.emit({Op::Multiply,p.select(p.emit(sample),1),red});
    g.emission = p.constant(1);
    g.blend = MaterialBlend::Additive;
    g.images.emplace_back(t);
    CHECK(particle::left_out(p).empty());
    CHECK(particle::covers_by_colour(g,{8,1,1}) && !particle::covers_by_colour(g,{1,8,8}));
    g.colour = particle::Rgb{8,1,1};
    auto fitted = particle::fit(g,16,16);
    CHECK(fitted.mean < 2 && fitted.compared > 0);
    CHECK_NEAR(fitted.look.strength*fitted.picture.alpha[8*16+8],.8f,.01f);
    CHECK(!fitted.look.tint_picture && !fitted.look.tint_behind);
    CHECK(!particle::fit_close(g,&fitted.look));
    const auto beam = particle::fit_line(g);
    CHECK(beam.fits);
    CHECK_NEAR(beam.line,500,40);

    particles::Shape plane;
    plane.corners = {{0,-1,0,0,0,0,0,1},{0,1,0,0,1,0,0,1},{-6,1,0,1,1,0,0,1},{0,-1,0,0,0,0,0,1},{-6,1,0,1,1,0,0,1},{-6,-1,0,1,0,0,0,1}};
    CHECK(particle::is_beam(plane));
    for (auto& c : plane.corners) c.y += 3;
    CHECK(!particle::is_beam(plane));
}

TEST(me_particle_mesh_is_cut_where_its_picture_repeats) {
    using amr::me::particle::Corner;
    std::vector<Corner> out;
    // Two and a half copies along u, one and a half along v.
    amr::me::particle::cut_to_picture({{0,0,0,-1,.5f,1,0,0},{0,5,0,1.5f,.5f,1,0,0},{0,0,3,-1,2,1,0,0}},&out);
    CHECK(out.size() > 9 && out.size()%3 == 0);
    double area = 0;
    for (size_t i = 0; i+2 < out.size(); i += 3) {
        const auto &a = out[i], &b = out[i+1], &c = out[i+2];
        area += .5*((b.y-a.y)*(c.z-a.z)-(b.z-a.z)*(c.y-a.y));
        for (const auto* p : {&a,&b,&c}) {
            CHECK(p->u >= -.021f && p->u <= 1.101f && p->v >= -.021f && p->v <= 1.101f);
            // The place in the picture still says where the corner is, but for whole copies.
            const float u = p->y*.5f-1-p->u, v = p->z*.5f+.5f-p->v;
            CHECK_NEAR(u,std::round(u),1e-4);
            CHECK_NEAR(v,std::round(v),1e-4);
        }
    }
    CHECK_NEAR(area,7.5,1e-3);
    out.clear();
    amr::me::particle::cut_to_picture({{0,0,0,3,3,1,0,0},{0,1,0,4,3,1,0,0},{0,0,1,3,4.05f,1,0,0}},&out);
    CHECK_EQ(out.size(),size_t(3));
}

TEST(me_particle_mesh_of_many_triangles_keeps_its_shape_with_fewer) {
    std::vector<amr::RenderVertex> ball;
    std::vector<uint32_t> part;
    constexpr int around = 16, high = 10;
    for (int j = 0; j <= high; ++j) for (int i = 0; i <= around; ++i) {
        const float a = 6.2831853f*float(i%around)/around, b = 3.1415927f*float(j)/high;
        amr::RenderVertex v;
        v.normal = j == 0 ? amr::Vec3{0,0,1} : j == high ? amr::Vec3{0,0,-1} : amr::Vec3{std::sin(b)*std::cos(a),std::sin(b)*std::sin(a),std::cos(b)};
        v.pos = {10*v.normal.x,10*v.normal.y,10*v.normal.z};
        v.u = float(i)/around, v.v = float(j)/high;
        ball.push_back(v);
    }
    for (uint32_t j = 0; j < high; ++j) for (uint32_t i = 0; i < around; ++i) {
        const uint32_t a = j*(around+1)+i, b = a+around+1;
        if (j) part.insert(part.end(),{a,b,a+1});
        if (j+1 < high) part.insert(part.end(),{a+1,b,b+1});
    }
    auto few = part;
    CHECK_EQ(amr::me::particle::fewer_triangles(ball,&few,1000),0.f);
    CHECK_EQ(few.size(),part.size());
    const float moved = amr::me::particle::fewer_triangles(ball,&few,128);
    std::printf("    %zu triangles of %zu, moved %.3f\n",few.size()/3,part.size()/3,double(moved));
    CHECK(few.size() <= 3*128 && few.size() > 3*64);
    CHECK(moved > 0 && moved <= amr::me::particle::moved_most);
}
