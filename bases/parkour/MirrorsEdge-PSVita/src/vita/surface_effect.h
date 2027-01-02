#pragma once
// Optional scene material data. Old scenes have no suffix and use the original vertex and fragment programs.
#include "vita/water_sheet.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace amr::vita {
inline bool moving_surfaces = false;
inline bool distortion = false;
inline bool water_bends = false;  // the two scenes that water adds while it is in view

template<class Flags>
bool water_bend_enabled(const Flags& flags) {
    return flags.has("water_bend.flag") && !flags.has("water_bend_off.flag");
}

struct SurfaceMotion {
    float u=0, v=0, speed=0, cx=0, cy=0, aspect=1;
    bool active() const { return u || v || speed; }
    // Rotate in the original coordinate system even if the bake tiled the two axes differently.
    std::array<float,8> rows(double time) const {
        const double x=time*u, y=time*v;
        const float c=float(std::cos(time*speed)), s=float(std::sin(time*speed));
        return {c,-s*aspect, cx*(1-c)+cy*s*aspect+float(x-std::floor(x)),0,
                s/aspect,c, cy*(1-c)-cx*s/aspect+float(y-std::floor(y)),0};
    }
};

// A lerp to black driven by clip Z. The emitting and reflecting expressions may
// share both factors, just the base sample, or neither. Both UV sets survive the cook.
struct DepthEmission {
    enum Mode { Independent, Product, Shared };
    Mode mode = Independent;
    float rate = 0, base = 1, image = 1, extra = 1;
    int texture = -1, addition = -1;
    float shade(float colour, float other, float incident, float depth, float add = 0) const {
        const float a = colour * base, b = other * image;
        const float fade = 1.f - std::clamp((depth - 10.f) * rate, 0.f, 1.f);
        return (mode == Shared ? a*b : a)*incident + ((mode == Independent ? b : a*b) + add*extra)*fade;
    }
};

struct SurfaceEffect {
    DepthEmission emission;
    SurfaceMotion motion;
    std::shared_ptr<const WaterSheet> water;
    static constexpr int side=32;
    static constexpr int bytes=side*side*2;
    std::vector<uint8_t> field; // signed XY around code 128
    float scale=0;
    float tiles_u=1, tiles_v=1, pan_u=0, pan_v=0;
    bool bends() const { return scale>0 && field.size()==bytes; }
    std::array<float,4> sample(double time) const {
        const double x=time*pan_u, y=time*pan_v;
        return {tiles_u,tiles_v,float(x-std::floor(x)),float(y-std::floor(y))};
    }
    static bool pass(bool enabled, bool visible, bool scaled, int reserved) {
        return enabled && visible && scaled && reserved+2<=16;
    }
};

// The same length-delimited material record travels through VSC and the level pack. Strip the
// optional suffix before look, binding and Runner Vision matching. No additional stream or sampler
// is needed by an ordinary draw.
inline std::string surface_name(const std::string& path, const std::shared_ptr<const SurfaceEffect>& effect) {
    if (!effect) return path;
    if (effect->water) return path + effect->water->suffix();
    const auto& d=*effect;
    if (d.emission.rate > 0) {
        char s[160];
        std::snprintf(s,sizeof s,"@emit1:%d,%.9g,%.9g,%.9g,%.9g,%d,%d",int(d.emission.mode),
                      d.emission.rate,d.emission.base,d.emission.image,d.emission.extra,d.emission.texture,d.emission.addition);
        return path+s;
    }
    const auto& m=d.motion;
    char tag[256];
    std::snprintf(tag,sizeof tag,"@uv1:%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g:",
                  m.u,m.v,m.speed,m.cx,m.cy,m.aspect,d.scale,d.tiles_u,d.tiles_v,d.pan_u,d.pan_v);
    std::string out=path+tag;
    constexpr char digits[]="0123456789abcdef";
    for (auto v : d.field) { out+=digits[v>>4]; out+=digits[v&15]; }
    return out;
}

inline bool read_surface(std::string& name, std::shared_ptr<const SurfaceEffect>& effect,
                         bool move, bool bend) {
    const auto emit=name.rfind("@emit1:");
    if (emit!=std::string::npos) {
        DepthEmission e;
        int n=0,mode=0;
        if (std::sscanf(name.c_str()+emit+7,"%d,%f,%f,%f,%f,%d,%d%n",&mode,&e.rate,&e.base,&e.image,&e.extra,
                        &e.texture,&e.addition,&n)!=7 || e.texture<0 || e.addition< -1 ||
            emit+7+n!=name.size() || mode<0 || mode>DepthEmission::Shared) return false;
        for (float x : {e.rate,e.base,e.image,e.extra}) if (!(x>0) || !std::isfinite(x)) return false;
        e.mode=DepthEmission::Mode(mode);
        auto d=std::make_shared<SurfaceEffect>();
        d->emission=e;
        effect=std::move(d);
        name.resize(emit);
        return true;
    }
    if (const auto at = name.rfind("@water1,"); at != std::string::npos) {
        auto sheet = std::make_shared<WaterSheet>();
        if (!sheet->read(name.c_str() + at + 7)) return false;
        auto surface = std::make_shared<SurfaceEffect>();
        surface->water = std::move(sheet);
        effect = std::move(surface);
        name.resize(at);
        return true;
    }
    const auto at=name.rfind("@uv1:");
    if (at==std::string::npos) return true;
    if (!move && !bend) { name.resize(at); return true; }
    SurfaceEffect d;
    auto& m=d.motion;
    const char* text=name.c_str()+at+5;
    int n=0;
    if (std::sscanf(text,"%f,%f,%f,%f,%f,%f,%f,%f,%f,%f,%f:%n",&m.u,&m.v,&m.speed,&m.cx,&m.cy,&m.aspect,
                    &d.scale,&d.tiles_u,&d.tiles_v,&d.pan_u,&d.pan_v,&n)!=11 || !n || !m.aspect || d.scale<0) return false;
    for (float v : {m.u,m.v,m.speed,m.cx,m.cy,m.aspect,d.scale,d.tiles_u,d.tiles_v,d.pan_u,d.pan_v})
        if (!std::isfinite(v)) return false;
    if (name.size()!=at+5+n+(d.scale>0 ? 2*SurfaceEffect::bytes : 0)) return false;
    if (!move) m={};
    if (bend && d.scale>0) {
        const auto digit=[](char c){ return c>='0' && c<='9' ? c-'0' : c>='a' && c<='f' ? c-'a'+10 : -1; };
        for (int i=0;i<SurfaceEffect::bytes;++i) {
            const int a=digit(text[n++]), b=digit(text[n++]);
            if (a<0 || b<0) return false;
            d.field.push_back(uint8_t(16*a+b));
        }
    } else d.scale=0;
    if (m.active() || d.bends()) effect=std::make_shared<SurfaceEffect>(std::move(d));
    name.resize(at);
    return true;
}
// Texture indices are local to the cooked scene. Resolve all five once at load.
template<class Slot>
inline void map_water(std::shared_ptr<const SurfaceEffect>& surface, Slot slot) {
    if (!surface || !surface->water) return;
    auto mapped = std::make_shared<SurfaceEffect>(*surface);
    auto water = std::make_shared<WaterSheet>(*surface->water);
    for (auto& i : water->image) i = slot(i);
    mapped->water = std::move(water);
    surface = std::move(mapped);
}

inline bool unpack_surface(std::string& name, std::shared_ptr<const SurfaceEffect>& effect) {
#ifdef ME_VITA
    return read_surface(name,effect,moving_surfaces,distortion);
#else
    return read_surface(name,effect,true,true);
#endif
}
} // namespace amr::vita
