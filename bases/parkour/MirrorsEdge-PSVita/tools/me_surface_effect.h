#pragma once
#include "me_diffuse_material.h"
#include "vita/surface_effect.h"

namespace amr::me::graph {

// One coordinate pair reaches the renderer. Prefer the moving coverage of a sheet, then its colour.
// Several independently sliding layers in one baked image share the first matching transform.
inline vita::SurfaceMotion surface_motion(Object* material, MaterialCoordinates baked) {
    Settings settings;
    settings.scene=true;
    Compiler c(material,settings);
    c.live=true;
    for (auto key : {"OpacityMask","Opacity","DiffuseColor","EmissiveColor"}) {
        if (!c.inputs.pin(c.inputs.base,key)) continue;
        try { c.pin(c.inputs.base,key); } catch (const std::runtime_error&) { /* earlier layers can still move */ }
    }
    vita::SurfaceMotion fallback;
    for (size_t i=0;i<c.p.code.size();++i) {
        const auto& n=c.p.code[i];
        if (n.op!=Op::Pan && n.op!=Op::Turn) continue;
        Object* node=nullptr;
        for (auto& pair : c.registers) if (pair.second==int(i)) node=pair.first;
        auto* time=c.inputs.pin(node,"Time");
        // A connected parameter can be a fixed angle or animated by a cinematic.
        if (time && !apt::is_a(time,"MaterialExpressionTime")) continue;
        auto uv=lines(c.p,n.a);
        if (!uv || (*uv)[0].v || (*uv)[1].u || !(*uv)[0].u || !(*uv)[1].v) continue;
        const float x=baked.u/(*uv)[0].u, y=baked.v/(*uv)[1].v;
        if (!x || !y) continue;
        vita::SurfaceMotion m;
        if (n.op==Op::Pan) { m.u=n.value[0]*x; m.v=n.value[1]*y; }
        else {
            m.speed=n.value[2];
            m.cx=(n.value[0]-(*uv)[0].offset)*x;
            m.cy=(n.value[1]-(*uv)[1].offset)*y;
            m.aspect=x/y;
        }
        if (!m.active()) continue;
        if ((*uv)[0].channel==baked.channel && (*uv)[1].channel==baked.channel) return m;
        if (!fallback.active()) fallback=m;
    }
    return fallback;
}

// Compile the signed vector separately from colour. Evaluate a front-facing sheet with geometry behind
// it, then use real depth testing when accumulating. The PC stores positive and negative XY separately.
template<class Load>
void bake_distortion(Object* material, MaterialCoordinates baked, Load load, vita::SurfaceEffect& out) {
    Settings settings;
    settings.scene=settings.distortion_field=true;
    Compiler c(material,settings);
    auto* base=c.inputs.base;
    if (!apt::property(base,"bUsesDistortion").flag() || !c.inputs.pin(base,"Distortion") || !baked.u || !baked.v) return;
    c.live=true;
    const int root=c.pin(base,"Distortion");
    std::vector<ads::Plane> images;
    for (Object* texture : c.p.textures) {
        auto& image=images.emplace_back(load(texture));
        // Normal maps have a signed unpack range. Apply the authored range before the graph reads them.
        const float lo=Compiler::number(texture,"UnpackMin"), hi=Compiler::number(texture,"UnpackMax",1);
        for (auto& value : image.linear) value=lo+(hi-lo)*value;
    }
    // A single tiled sample keeps its full resolution. A stack shares one tile and the first speed.
    const bool single=std::count_if(c.p.code.begin(),c.p.code.end(),[](auto& n){return n.op==Op::Sample;})==1;
    float su=1,sv=1;
    for (const auto& n : c.p.code) if (n.op==Op::Sample) {
        const auto& at=c.p.code[n.a];
        const bool pan=at.op==Op::Pan;
        const auto uv=lines(c.p,pan ? at.a : n.a);
        if (!uv || !(*uv)[0].u || !(*uv)[1].v) continue;
        if (single) { su=(*uv)[0].u; sv=(*uv)[1].v; }
        if (pan) { out.pan_u=at.value[0]*su/(*uv)[0].u; out.pan_v=at.value[1]*sv/(*uv)[1].v; }
        break;
    }
    out.tiles_u=su/baked.u;
    out.tiles_v=sv/baked.v;
    constexpr int side=vita::SurfaceEffect::side;
    std::vector<float> sample;
    std::vector<Vec> reg;
    Look look;
    look.gap=10000;
    float peak=0;
    for (int y=0;y<side;++y) for (int x=0;x<side;++x) {
        Streams uv;
        uv.fill({(x+.5f)/(side*su),(y+.5f)/(side*sv)});
        if (!c.p.evaluate(uv,images,reg,1,scalar(1),1000,&look)) throw std::runtime_error("invalid displacement");
        for (int k : {0,1}) {
            float v=reg[root][c.p.code[root].width==1 ? 0 : k];
            if (!std::isfinite(v)) throw std::runtime_error("nonfinite displacement");
            sample.push_back(v);
            peak=std::max(peak,std::abs(v));
        }
    }
    if (peak==0) return;
    out.scale=peak/127.f;
    for (float v : sample) out.field.push_back(uint8_t(128+std::lround(v/out.scale)));
}

template<class Load>
void surface_effect(vita::SceneMaterial& mat, Object* obj, MaterialCoordinates uv, bool move, Load load, std::string& rule) {
    if (!obj || mat.is_beam() || (mat.flags & vita::kMaterialRunnerVision) ||
        mat.name.find("@pan:")!=std::string::npos) return;
    vita::SurfaceEffect effect;
    if (move && mat.texture_index>=0) {
        try { effect.motion=surface_motion(obj,uv); }
        catch (const std::runtime_error& e) { rule+=" motion-unavailable="+std::string(e.what()); }
    }
    if (mat.flags & vita::kMaterialTranslucent) {
        try { bake_distortion(obj,uv,load,effect); }
        catch (const std::runtime_error& e) { rule+=" distortion-unavailable="+std::string(e.what()); }
    }
    if (effect.motion.active() || effect.bends()) mat.surface=std::make_shared<vita::SurfaceEffect>(std::move(effect));
}
} // namespace amr::me::graph
