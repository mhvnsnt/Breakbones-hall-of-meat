#pragma once
// Beams of light: additive cones and cards under lamps and behind windows.
//
// The PC computes them per pixel from the angle of the eye, the depth, and the
// distance to the surface behind the beam. The console cannot read the depth of
// the scene inside its own pass, so the cook measures the free room around each
// vertex and the pixel program walks the eye ray to the nearest wall of it.
//
// This file is the one definition of the format. The cook writes it, the
// renderer reads it, and `shade` is the reference of shaders/tex_beam*_f.cg.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>

namespace amr::me::beam {

using V3 = std::array<float,3>;

enum class Kind : uint8_t {
    Cone = 1,   // two soft textures read at the reflection of the eye
    Shaft = 2,  // two moving layers of noise
    Card = 3,   // the same on a flat card, which also fades at its sides
    Plane = 4,          // side mask and a fixed noise sample, no scene depth
    AnimatedPlane = 5,  // side mask and two scrolling noise samples, no scene depth
};

inline bool plane(Kind k) { return k == Kind::Plane || k == Kind::AnimatedPlane; }
inline bool shaft(Kind k) { return k == Kind::Shaft || k == Kind::Card; }
// A second source image goes in alpha. Both scrolling samples address that same channel on a plane.
inline int channel(Kind k, int layer) { return layer && !shaft(k) ? 3 : 1; }

struct Light {
    Kind kind = Kind::Cone;
    float wall = 250;      // full strength this far in front of a surface
    float eye = 200;       // full strength this far from the eye
    float strength = 1;    // before the clamp to one; the colour multiplies after it
};

constexpr float wall_unit = 50, eye_unit = 200;
constexpr float near_plane = 10;  // the PC reads clip z, which is the depth minus the near plane
constexpr float room_unit = 4;    // one step of a room byte
constexpr float room_below = 200; // a corner that went through a wall has a negative room: byte 0 is this deep
constexpr float room_span = 255*room_unit;
constexpr float room_most = room_span-room_below;
constexpr uint32_t fields = 0x00ffff00u;

// Bits 8..23 of the material flags. Nothing when a value has no exact code:
// a beam that is a little wrong must not pass for a right one.
inline std::optional<uint32_t> pack(const Light& l) {
    auto whole = [](float x, float unit, int most) -> int {
        const float n = std::round(x/unit);
        return n >= 1 && n <= most && std::abs(x-n*unit) <= 1e-3f*x ? int(n) : 0;
    };
    const int wall = whole(l.wall,wall_unit,31), eye = whole(l.eye,eye_unit,15), strength = whole(l.strength,1,15);
    if ((plane(l.kind) ? l.wall != 0 : !wall) || !eye || !strength) return {};
    return uint32_t(wall) << 8 | uint32_t(l.kind) << 13 | uint32_t(strength) << 16 | uint32_t(eye) << 20;
}

inline Light unpack(uint32_t flags) {
    return {Kind((flags >> 13) & 7), float((flags >> 8) & 31)*wall_unit, float((flags >> 20) & 15)*eye_unit,
            float((flags >> 16) & 15)};
}

// What the renderer gives to the programs, besides colour and exposure.
inline std::array<float,4> fades(const Light& l) {
    return {1/l.eye, plane(l.kind) ? 0.f : 1/l.wall,
            l.kind == Kind::Card || l.kind == Kind::AnimatedPlane ? 1.f : 0.f, -near_plane/l.eye};
}

// Strength of a shaft or a card with the constants of its shape, for shaders/tex_beam_noise_v.cg. Its pixels multiply
// by u*(1-u) either way: right for a card, and a shaft goes through u = 1/2, so 4 takes the quarter out again.
inline float shaft_gain(const Light& l) { return l.strength*5*(l.kind == Kind::Card ? 3 : 4); }

// Offsets of the two noise layers. Whole turns are dropped while the time still has all its digits.
inline std::array<float,4> scroll(double seconds) {
    auto turn = [&](double speed) { const double t = seconds*speed; return float(t-std::floor(t)); };
    return {turn(.01),turn(.01),turn(-.001),turn(.006)};
}

// The last twelve bytes of a scene vertex: u, v and the room below and above
// (UNORM8), normal and tangent folded on an octahedron (SNORM8), and the room
// towards -x, +x, -y, +y (UNORM8).
struct Corner {
    float u = 0, v = 0;
    V3 normal{0,0,1}, tangent{1,0,0};
    std::array<float,6> room{};  // -x +x -y +y -z +z, in units, from -room_below to room_most
};

inline std::array<float,2> fold(V3 n) {
    const float s = std::abs(n[0])+std::abs(n[1])+std::abs(n[2]);
    float x = s > 0 ? n[0]/s : 0, y = s > 0 ? n[1]/s : 0;
    if (n[2] < 0) {
        const float a = (1-std::abs(y))*(x < 0 ? -1.f : 1.f), b = (1-std::abs(x))*(y < 0 ? -1.f : 1.f);
        x = a; y = b;
    }
    return {x,y};
}

inline V3 unfold(float x, float y) {
    V3 n{x,y,1-std::abs(x)-std::abs(y)};
    const float back = std::max(-n[2],0.f);
    n[0] -= n[0] < 0 ? -back : back;
    n[1] -= n[1] < 0 ? -back : back;
    const float l = std::sqrt(n[0]*n[0]+n[1]*n[1]+n[2]*n[2]);
    return {n[0]/l,n[1]/l,n[2]/l};
}

inline std::array<uint8_t,12> pack(const Corner& c) {
    auto unorm = [](float x) { return uint8_t(std::lround(std::clamp(x,0.f,1.f)*255)); };
    auto snorm = [](float x) { return uint8_t(int8_t(std::lround(std::clamp(x,-1.f,1.f)*127))); };
    auto room = [&](int i) { return unorm((c.room[i]+room_below)/room_span); };
    const auto n = fold(c.normal), t = fold(c.tangent);
    return {unorm(c.u),unorm(c.v),room(4),room(5), snorm(n[0]),snorm(n[1]),snorm(t[0]),snorm(t[1]),
            room(0),room(1),room(2),room(3)};
}

inline Corner unpack(const uint8_t* b) {
    auto snorm = [](uint8_t x) { return std::max(-1.f,float(int8_t(x))/127); };
    Corner c;
    c.u = b[0]/255.f; c.v = b[1]/255.f;
    c.normal = unfold(snorm(b[4]),snorm(b[5]));
    c.tangent = unfold(snorm(b[6]),snorm(b[7]));
    for (int i=0;i<6;++i) c.room[i] = b[i < 4 ? 8+i : i-2]*room_unit-room_below;
    return c;
}

// A pixel of the beam, as the vertex program hands it over.
struct Pixel {
    V3 view{0,0,1};  // towards the eye, in the frame of the surface: tangent, binormal, normal
    float u = 0, v = 0, depth = 0;
    float gap = 0;   // depth from here to the surface behind
};

inline float dot(const V3& a, const V3& b) { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; }

inline V3 in_frame(const Corner& c, const V3& ray) {
    const auto &n = c.normal, &t = c.tangent;
    const V3 b{n[1]*t[2]-n[2]*t[1],n[2]*t[0]-n[0]*t[2],n[0]*t[1]-n[1]*t[0]};
    return {-dot(ray,t),-dot(ray,b),-dot(ray,n)};
}

// The room on the far side of a corner. `ray` goes from the eye to the corner.
inline V3 room_ahead(const Corner& c, const V3& ray) {
    return {c.room[ray[0] >= 0],c.room[2+(ray[1] >= 0)],c.room[4+(ray[2] >= 0)]};
}

// Depth that the eye ray still has before it meets a wall of that room.
inline float gap(const V3& room, const V3& ray, float depth) {
    float t = INFINITY;
    for (int k=0;k<3;++k) t = std::min(t,room[k]/std::max(std::abs(ray[k]),.001f));
    return t*depth;
}

// Light added to the frame, before colour and exposure. `sample(layer, u, v)`:
// for a cone, layer 0 is the fade along the beam and 1 the round spot; for the
// planes they are the side mask and noise. Shafts and cards use noise twice. `moved` is the result of `scroll`.
template<class Sample>
float shade(const Light& l, const Pixel& p, Sample sample, const std::array<float,4>& moved = {}) {
    const float length = std::sqrt(dot(p.view,p.view));
    const V3 e{p.view[0]/length,p.view[1]/length,p.view[2]/length};
    const float eye = std::clamp((p.depth-near_plane)/l.eye,0.f,1.f);
    if (plane(l.kind)) {
        const float u = p.u, v = p.v;
        const float facing = 1-2*std::pow(1-std::clamp(e[2],0.f,1.f),.8f);
        const float shape = u*(1-u)*v*(1-v)*(1-v);
        const float side = sample(0,u,v);
        const float noise = l.kind == Kind::Plane ? sample(1,u*.3f,v*.01f)
            : sample(1,u*.3f+moved[0],v*.01f+moved[1])*sample(1,u*.2f+moved[2],v*.01f+moved[3]);
        return std::clamp(l.strength*facing*eye*shape*side*noise,0.f,1.f);
    }
    const float fade = eye*std::clamp(p.gap/l.wall,0.f,1.f);
    if (l.kind == Kind::Cone) {
        const float k = 1/std::sqrt(.85f*(e[2]+8));
        const float x = .5f-e[0]*k, y = .5f-e[1]*k;
        return l.strength*sample(0,x,p.v)*sample(1,x,y)*fade;
    }
    float ends = p.v*(1-p.v);
    if (l.kind == Kind::Card) ends = std::clamp(3*ends*p.u*(1-p.u),0.f,1.f);
    const float facing = 2*std::clamp(e[2],0.f,1.f)-1;
    return std::clamp(l.strength*facing*ends*(1-p.v)*5*fade*
                      sample(0,p.u*.3f+moved[0],p.v*.01f+moved[1])*
                      sample(1,p.u*.2f+moved[2],p.v*.01f+moved[3]),0.f,1.f);
}

// True when a shaft or a card adds no light at any pixel of this triangle, for every eye behind it.
// `side` is the side that the triangle shows: its corners turn clockwise around it.
//
// `shade` gives light only where the eye is less than 60 degrees from the normal. The programs move each corner's
// ray to the frame of that corner (T, B, N) and blend the results. With D from the eye to the pixel, that sum is
//     mean(frame)*D + sum over the edges of wi*wj*(frame i - frame j)*(corner i - corner j).
// Behind the triangle D follows `side`, so a normal that leans by `lean` (a sine) gives at most lean*|D| towards the
// eye; the edges add `rise` when the normals close up, and take `lost` from what the other two axes see. All of it
// counts most for a near eye, and nothing is lit before the near plane. Mesh and world must have the same scale.
// Any doubt gives false, and then both sides are drawn.
inline float most_of_edges(std::array<float,3> x) {  // largest sum of wi*wj*x over the edges, wi + wj + wk = 1
    std::sort(x.begin(),x.end());
    return x[2] > 0 ? x[2]*x[2]/(4*x[2]-std::max(x[0],0.f)) : 0;
}
inline bool dark_behind(const V3 (&at)[3], const Corner (&c)[3]) {
    const V3 e{at[1][0]-at[0][0],at[1][1]-at[0][1],at[1][2]-at[0][2]};
    const V3 f{at[2][0]-at[0][0],at[2][1]-at[0][1],at[2][2]-at[0][2]};
    const V3 h{f[0]-e[0],f[1]-e[1],f[2]-e[2]};
    const V3 side{e[2]*f[1]-e[1]*f[2],e[0]*f[2]-e[2]*f[0],e[1]*f[0]-e[0]*f[1]};
    const float ee = dot(e,e), ff = dot(f,f), hh = dot(h,h), area = std::sqrt(dot(side,side));
    if (ee == 0 || ff == 0 || hh == 0) return true;  // no pixel
    if (!(area > .1f*std::sqrt(std::max({ee,ff,hh})))) return false;  // too thin to know its side

    V3 axis[3][3];  // T, B, N
    float lean = 0, skew = 0;
    for (int j=0;j<3;++j) {
        const auto &n = c[j].normal, &t = c[j].tangent;
        axis[j][0] = t;
        axis[j][1] = {n[1]*t[2]-n[2]*t[1],n[2]*t[0]-n[0]*t[2],n[0]*t[1]-n[1]*t[0]};
        axis[j][2] = n;
        const float up = dot(n,side)/area;
        if (!(up > 0)) return false;
        skew = std::max(skew,std::abs(dot(n,t)));
        lean = std::max(lean,std::sqrt(std::max(1-up*up,0.f)));
    }
    float same = 1;
    std::array<float,3> rise, lost;
    const V3* edges[3] = {&e,&f,&h};
    constexpr int ends[3][2] = {{0,1},{0,2},{1,2}};
    for (int i=0;i<3;++i) {
        const auto &a = axis[ends[i][0]], &b = axis[ends[i][1]];
        float on[3], trace = 0;
        for (int k=0;k<3;++k) {
            on[k] = dot(b[k],*edges[i])-dot(a[k],*edges[i]);
            trace += dot(a[k],b[k]);
        }
        same = std::min(same,(trace-1)/2);  // cosine of the turn between the two frames
        rise[i] = -on[2];
        lost[i] = std::sqrt(on[0]*on[0]+on[1]*on[1]);
    }
    same -= 4*skew;  // the packed axes are not quite square to each other
    const float up = lean*near_plane+most_of_edges(rise), whole = same*near_plane;
    return whole > up && std::sqrt(whole*whole-up*up)-most_of_edges(lost) > 1.74f*up;  // tan 60 is 1.732
}

// Curve of the 8-bit frame. The PC adds linear light, so the programs decode the frame, add, and encode.
// `decode` is the exact inverse: where a beam adds nothing, the frame must keep its value.
inline float encode(float x) {
    return std::clamp(std::min({x*1023/255,x*511.5f/255+32/255.f,x*255.75f/255+64/255.f,x*127.875f/255+128/255.f}),0.f,1.f);
}
inline float decode(float x) {
    x *= 255;
    return std::max({x/1023,(x-32)/511.5f,(x-64)/255.75f,(x-128)/127.875f});
}
inline float add(float frame, float light) { return encode(decode(frame)+light); }

// The eye in the space of a mesh that has moved with its actor since the cook. Column vectors.
inline V3 eye_before(const float m[16], const V3& eye) {
    const V3 d{eye[0]-m[12],eye[1]-m[13],eye[2]-m[14]};
    auto minor = [&](int a, int b, int c, int e) { return m[a]*m[b]-m[c]*m[e]; };
    const V3 x{minor(5,10,9,6),minor(8,6,4,10),minor(4,9,8,5)};
    const float det = m[0]*x[0]+m[1]*x[1]+m[2]*x[2];
    if (std::abs(det) < 1e-12f) return eye;
    return {(d[0]*x[0]+d[1]*x[1]+d[2]*x[2])/det,
            (d[0]*minor(9,2,1,10)+d[1]*minor(0,10,8,2)+d[2]*minor(8,1,0,9))/det,
            (d[0]*minor(1,6,5,2)+d[1]*minor(4,2,0,6)+d[2]*minor(0,5,4,1))/det};
}

// What the two programs do for one pixel of a triangle. `corner(j, k)` is a coordinate of corner j,
// `bytes(j)` its packed end, `w` the weights. A known depth behind the pixel replaces the measured room.
template<class Position, class Bytes, class Sample>
float at_pixel(const Light& l, Position corner, Bytes bytes, const float w[3], const float eye[3], float depth,
               Sample sample, const std::array<float,4>& moved = {}, const float* behind = nullptr) {
    Pixel p;
    p.view = {};
    p.depth = depth;
    V3 ray{}, room{};
    for (int j=0;j<3;++j) {
        const auto c = unpack(bytes(j));
        const V3 d{corner(j,0)-eye[0],corner(j,1)-eye[1],corner(j,2)-eye[2]};
        const auto view = in_frame(c,d), ahead = room_ahead(c,d);
        for (int k=0;k<3;++k) {
            p.view[k] += w[j]*view[k];
            ray[k] += w[j]*d[k];
            room[k] += w[j]*ahead[k];
        }
        p.u += w[j]*c.u;
        p.v += w[j]*c.v;
    }
    p.gap = behind ? *behind-depth : gap(room,ray,depth);
    return shade(l,p,sample,moved);
}

} // namespace amr::me::beam
