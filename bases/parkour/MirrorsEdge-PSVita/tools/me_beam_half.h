// Host model of the shaft programs, shaders/tex_beam_noise_v.cg and tex_beam_noise_f.cg: the formula of
// `me::beam::shade` arranged for few instructions, most of it in 16 bits. Every value is rounded where the
// program can round it, so a comparison with `shade` shows more error than the console can have, not less.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "core/me_beam.h"

namespace amr::me::beam {

// The nearest half, or the next one towards zero: the rounding of the GPU is not documented.
struct Half {
    bool cut = false;
    float operator()(float x) const {
        const float size = std::abs(x);
        if (!(size > 0)) return 0;
        const float step = std::ldexp(1.f,std::max(std::ilogb(size),-14)-10);
        const float n = size/step;
        return std::copysign((cut ? std::floor(n) : std::nearbyint(n))*step,x);
    }
};

// Light of a pixel, 0 to 1. `ray` and `room` as `gap` takes them, `a` and `b` the two layers of noise.
inline float shade_half(const Light& l, const Pixel& p, const V3& ray, const V3& room, float a, float b, Half h) {
    // Vertex program: linear, so it can be computed at the pixel here.
    const float u = l.kind == Kind::Card ? p.u : .5f;
    const float one[4] = {h(u),h(p.v),h(1-p.v),h(shaft_gain(l))};
    const float two[4] = {h(1-u),h(1-p.v),h((p.depth-near_plane)/l.eye),1};
    // Pixel program.
    const float noise = h(h(a)*h(b));
    const float facing = h(2*p.view[2]/std::sqrt(dot(p.view,p.view))-1);
    if (facing <= 0) return 0;
    float t = INFINITY;
    for (int k=0;k<3;++k) t = std::min(t,room[k]/l.wall/std::max(std::abs(ray[k]),.001f));
    const float gone = h(std::clamp(t*p.depth,0.f,1.f));
    float c[4];
    for (int k=0;k<4;++k) c[k] = h(one[k]*std::min(two[k],1.f));
    const float x = h(h(c[0]*c[2])*facing), y = h(h(c[1]*c[3])*noise);
    return std::clamp(h(h(x*y)*gone),0.f,1.f);
}

// Code of the 8-bit frame after the light. `colour` is one channel of uLight.
inline int add_half(int code, float colour, float light, Half h) {
    const auto line = [&](float x, float scale, float offset) { return h(h(x*h(scale))+h(offset)); };
    const float linear = std::max(std::max(h(code*h(1/1023.f)),line(float(code),1/511.5f,-32/511.5f)),
                                  std::max(line(float(code),1/255.75f,-64/255.75f),line(float(code),1/127.875f,-128/127.875f)));
    const float sum = h(linear+h(h(colour)*light));
    const float step = std::min(std::min(line(sum,1023,.5f),line(sum,511.5f,32.5f)),
                                std::min(line(sum,255.75f,64.5f),line(sum,127.875f,128.5f)));
    return int(std::clamp(step,0.f,255.f));
}
// The same with the program before this one, in 32 bits.
inline int add_full(int code, float colour, float light) { return int(add(code/255.f,colour*light)*255+.5f); }

} // namespace amr::me::beam
