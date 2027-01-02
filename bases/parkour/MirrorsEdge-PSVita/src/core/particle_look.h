#pragma once
// What the console needs of a particle material: one picture and a few numbers. tools/me_cook_particles.cpp makes them
// from the graph of the material and measures how far they are from it.
//
// This file is the one definition. `shade` is the reference of shaders/particle_look_f.cg.
#include <array>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

namespace amr::particles {

// What the alpha of the particle does to the opacity of the picture.
enum class Fade : uint8_t { Full, Once, Twice, Erode };  // nothing, x a, x a x a, the picture is eaten away from its thin places

struct Look {
    using Rgb = std::array<float,3>;
    std::string texture;                 // a file under particles/textures: the square root of the light, straight opacity
    bool add = false;                    // the light is added, else it covers what is behind
    Fade fade = Fade::Once;
    uint8_t alpha_from = 3;              // the channel of the particle colour that fades it, alpha in most
    Rgb picture{0,0,0};                  // times the colour of the picture
    float picture_behind = 0;            // the same again, times this and the light behind
    Rgb behind{0,0,0};                   // times the light behind
    bool tint_picture = true, tint_behind = true;  // times the colour of the particle
    float strength = 1;                            // times the opacity of the picture, before the cut at 0 and 1
    float clip = 0;                                // a cutout: only what is over this is there, with a soft edge
    float opacity = 1, opacity_behind = 0;         // after it: x (one + the other x brightness behind)
    // Textures that move, cooked as side x side pictures, `step` seconds apart. The last one goes over into the first.
    int side = 1;
    float step = 0;
    bool jumps = false;  // a flip-book: one picture takes the place of the other at once
    // Four pictures, two by two, and the particle keeps one: its red chooses the column and its green the row, from a half
    // on. Its blue is then its light. The flames of the guns.
    bool pick = false;
    // The side x side pictures are no moments but steps of the fade: the particle's alpha chooses, the first for 0, the last for 1,
    // by its square root, and between two steps both are mixed. For smoke that the alpha changes in a way that no Fade says. Only for sprites.
    bool steps = false;
    // The side x side pictures are the life of a particle, from its birth to its end, in equal parts. The colour and the alpha that one
    // emitter gives are in them already. Such a look belongs to one level of an emitter, see Looks::find.
    bool ages = false;
    // On a mesh. Less of it where it is seen from the side: x (1 - rim x (1 - n.v)^rim_power). And the side that faces away.
    float rim = 0, rim_power = 1;
    bool two_sided = true;
    // And its light, for a cloth that shines at its edges: x (edge_least + (1 - edge_least) x (1 - n.v)^edge_power). 1: it does not.
    float edge_least = 1, edge_power = 1;
    bool edge_white = false;  // the PC takes no colour from the particle. The vertex carries the edge alone, and `tint_picture` is set
    float close = 0; // it thins on its way to the eye, from this distance on, and is gone at the near plane. 0: it does not
    // A beam of light on crossed planes along x: from this distance on to the eye it gets narrower with the way that is left, so
    // it is never a broad band on the screen. 0: it does not.
    float line = 0;
    float soft = 0;  // the PC fades it over this distance in front of a surface. Not drawn yet

    bool reads_light() const { return picture_behind != 0 || opacity_behind != 0 || behind != Rgb{0,0,0}; }
};

inline float brightness(const Look::Rgb& c) { return .3f*c[0]+.59f*c[1]+.11f*c[2]; }

// The opacity is picture x scale + offset, cut at 0 and 1. Both numbers are the same for a whole particle.
struct Cover { float scale, offset; };
// What a vertex carries of a particle: how far it is there. The rest of `cover` is the same for the whole material.
inline float presence(Fade fade, float alpha) {
    const float a = std::fmax(alpha,0.f);
    return fade == Fade::Full ? 1.f : fade == Fade::Once ? a : fade == Fade::Twice ? a*a : std::pow(a,5.f);
}
constexpr float cut_edge = 6;  // steepness of the edge of a cutout
inline Cover cover(const Look& l, float alpha) {
    const float k = presence(l.fade,alpha);
    Cover c = l.fade == Fade::Erode ? Cover{(1+k)*(1-k),-k*(1-k)} : Cover{k,0};
    c.scale *= l.strength;
    if (l.clip > 0) c = {c.scale*cut_edge,(c.offset-l.clip)*cut_edge+.5f};
    return c;
}
// False when no texel of the picture can show, so the sprite is not sent at all.
inline bool shows(const Look& l, float alpha) {
    const auto c = cover(l,alpha);
    return std::fmax(c.offset,c.scale+c.offset) > 0;
}

// `facing`: the normal of the mesh times the direction to the eye.
inline float rim_of(const Look& l, float facing) {
    if (!(l.rim > 0)) return 1;
    return std::fmax(0.f,1-l.rim*std::pow(1-std::fmin(std::fmax(facing,0.f),1.f),l.rim_power));
}

inline float edge_of(const Look& l, float facing) {
    if (l.edge_least >= 1) return 1;
    return l.edge_least+(1-l.edge_least)*std::pow(1-std::fmin(std::fmax(facing,0.f),1.f),l.edge_power);
}

// `depth`: along the view. The PC divides the third part of the place on the screen, which starts at the near plane (10).
inline float close_of(const Look& l, float depth) {
    return l.close > 0 ? std::fmin(std::fmax((depth-10)/l.close,0.f),1.f) : 1.f;
}

// The most that one sprite can change a colour of the screen, 1 = from black to white. `light`: the colour of the particle.
inline float most_of(const Look& l, float alpha, float depth, Look::Rgb light) {
    const auto c = cover(l,alpha);
    const float there = std::fmin(std::fmax(c.offset,c.scale+c.offset),1.f)*close_of(l,depth)*(l.opacity+l.opacity_behind);
    float shine = l.add ? 0.f : 1.f;
    for (size_t k = 0; k < 3; ++k) {
        if (l.pick) light[k] = light[2];
        const float own = (l.picture[k]+l.picture_behind)*(l.tint_picture ? light[k] : 1)+l.behind[k]*(l.tint_behind ? light[k] : 1);
        shine = std::fmax(shine,std::fmax(own,std::sqrt(std::fmax(own,0.f))));  // the console adds the roots
    }
    return there*shine;
}

// How much of its width a beam keeps at this distance.
inline float line_of(const Look& l, float depth) {
    return l.line > 0 ? std::fmin(std::fmax(depth/l.line,0.f),1.f) : 1.f;
}

// uCover of shaders/particle_look_v.cg, which makes scale and offset of `cover` from `presence`: strength, 1 for a picture
// that is eaten away, steepness, what is added. `peak` is the presence that a byte of 255 stands for.
inline std::array<float,4> cover_steps(const Look& l, float peak = 1) {
    const bool cut = l.clip > 0;
    return {l.strength*peak,l.fade == Fade::Erode ? 1.f : 0.f,cut ? cut_edge : 1.f,cut ? .5f-l.clip*cut_edge : 0.f};
}

// Linear light: the texel of the picture, the colour of the particle, what is behind it. Returns what the frame then holds.
inline Look::Rgb shade(const Look& l, const std::array<float,4>& texel, const std::array<float,4>& particle, const Look::Rgb& behind) {
    const auto c = cover(l,particle[l.alpha_from]);
    float a = std::fmin(std::fmax(texel[3]*c.scale+c.offset,0.f),1.f);
    a = std::fmin(std::fmax(a*(l.opacity+l.opacity_behind*brightness(behind)),0.f),1.f);
    Look::Rgb out;
    for (int k = 0; k < 3; ++k) {
        const float own = texel[k]*l.picture[k]*(l.tint_picture?particle[k]:1.f);
        const float light = own+behind[k]*(texel[k]*l.picture_behind*(l.tint_picture?particle[k]:1.f)+
                                           l.behind[k]*(l.tint_behind?particle[k]:1.f));
        out[k] = l.add ? behind[k]+a*light : behind[k]*(1-a)+a*light;
    }
    return out;
}

// The two pictures of a moving texture that the clock stands between, and how far it is from the first.
struct Flip { uint8_t first = 0, second = 0; float blend = 0; };
inline Flip flip(const Look& l, double seconds) {
    const int n = l.side*l.side;
    if (n < 2 || !(l.step > 0)) return {};
    const double at = std::fmod(std::fmax(seconds,0.)/l.step,double(n));
    const int first = int(at) < n ? int(at) : n-1;
    if (l.jumps) return {uint8_t(first),uint8_t(first),0};
    return {uint8_t(first),uint8_t((first+1)%n),float(at-first)};
}

inline Flip step_of(const Look& l, float alpha) {
    const int last = l.side*l.side-1;
    const float at = std::sqrt(std::fmin(std::fmax(alpha,0.f),1.f))*float(last);
    const int first = int(at) < last ? int(at) : last;
    return {uint8_t(first),uint8_t(first < last ? first+1 : last),at-float(first)};
}

inline Flip age_of(const Look& l, float life) {  // `life`: 0 at the birth, 1 at the end
    const float whole = std::fmin(std::fmax(life,0.f),1.f);
    return step_of(l,whole*whole);
}

inline uint8_t picked(float red, float green) { return uint8_t((red >= .5f)+2*(green >= .5f)); }

// A mesh that particles wear, three corners for a triangle, with the material that it has of itself.
struct Shape {
    struct Corner { float x, y, z, u, v, nx, ny, nz; };  // place, place in the picture, normal
    std::string material;
    std::vector<Corner> corners;
};
std::string shape_line(const std::string& mesh, const Shape& shape);
bool read_shape(const std::string& line, std::string* mesh, Shape* shape);

// A line of looks.tsv, the path of the material first.
std::string look_line(const std::string& material, const Look& look);
bool read_look(const std::string& line, std::string* material, Look* look);

// The looks of the game that runs, by lower-case path of the material, and beside them the shapes (shapes.tsv). Without a folder nothing is loaded and no
// emitter has a picture.
class Looks {
public:
    bool load(const std::string& file, std::string* error);
    void clear() { all_.reset(); }
    size_t size() const;
    // Null: it has no picture. `level`: the path of the level of an emitter, which can have a look of its own, see Look::ages.
    std::shared_ptr<const Look> find(const std::string& material, const std::string& level = {}) const;
    std::shared_ptr<const Shape> shape(const std::string& mesh) const;
private:
    struct Table;
    std::shared_ptr<const Table> all_;
};
Looks& looks();

} // namespace amr::particles
