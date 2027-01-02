#pragma once
// Cook side of the beams of light, see core/me_beam.h for the format.
//
// A material is a beam when its graph gives the same numbers as the reference
// formula everywhere, with made-up textures. Its name and its layout of nodes
// play no part, so an instance with another colour or a rebuilt graph passes,
// and a graph that only looks alike does not.
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

#include "core/me_beam.h"
#include "host/bc1_encode.h"
#include "me_diffuse_material.h"

namespace amr::me::beam {

struct Layer { int texture = -1, channel = 0; bool clamp_u = false, clamp_v = false; };

struct Match {
    Light light;
    V3 color{};
    Layer first, second;  // cone: fade, spot. Plane: side, noise. Shaft/card: noise twice.
};

// Repeatable numbers in 0..1.
struct Dice {
    uint32_t state = 0x9e3779b9u;
    float operator()() {
        state ^= state << 13; state ^= state >> 17; state ^= state << 5;
        return float(state >> 8)/float(1u << 24);
    }
};

inline ads::Plane made_up_texture(Dice& dice) {
    TextureData t;
    t.format = TextureFormat::A8R8G8B8;
    t.width = t.height = 8;
    TextureMip m;
    m.width = m.height = 8;
    for (int i=0;i<8*8*4;++i) m.data.push_back(uint8_t(64+dice()*191));
    t.mips.push_back(std::move(m));
    return ads::Plane(t);
}

inline std::optional<Match> match(const graph::Program& p) {
    using graph::Op;
    if (!p.complete() || p.emission < 0 || p.coverage < 0 || p.sheen || p.emitter || p.textures.empty() ||
        p.textures.size() > 2 || p.code[p.emission].streams || !(p.code[p.coverage].streams & graph::view_input)) return {};
    const graph::Node* fade = nullptr;
    for (const auto& n : p.code) if (n.op == Op::Fade) {
        if (fade) return {};
        fade = &n;
    }
    if (fade && p.code[fade->b].streams) return {};
    const bool masked_plane = !fade;
    if (masked_plane) {
        // Both images repeat and use the same filter. Only UV0 survives in a beam vertex.
        if (p.textures.size() != 2 || p.code[p.coverage].streams != (graph::view_input | 1u)) return {};
        for (const auto& n : p.code)
            if (n.op == Op::Sample && (n.clamp_u || n.clamp_v || n.nearest)) return {};
    }

    Dice dice;
    std::vector<ads::Plane> images;
    for (size_t i=0;i<p.textures.size();++i) images.push_back(made_up_texture(dice));
    struct Shot { Pixel pixel; float time; };
    std::vector<graph::Vec> reg;
    auto authored = [&](const Shot& s) {
        const auto& v = s.pixel.view;
        graph::Look look{{-v[0],-v[1],v[2],0},s.pixel.gap,s.time};
        graph::Streams uv;
        uv.fill({NAN,NAN});  // a second pair of coordinates has no place in the packed vertex
        uv[0] = {s.pixel.u,s.pixel.v};
        p.evaluate(uv,images,reg,std::max(v[2],0.f),graph::scalar(1),s.pixel.depth,&look);
        return reg[p.coverage][0];
    };
    auto shot = [&] {
        Shot s;
        V3 v{2*dice()-1,2*dice()-1,2*dice()-1};
        const float l = std::max(std::sqrt(dot(v,v)),1e-3f);
        s.pixel = {{v[0]/l,v[1]/l,v[2]/l},dice(),dice(),10+4000*dice()*dice(),1200*dice()*dice()};
        s.time = 500*dice();
        return s;
    };
    std::vector<Shot> shots;
    for (int i=0;i<600;++i) shots.push_back(shot());
    std::vector<float> expected;
    for (const auto& s : shots) expected.push_back(authored(s));

    Match m;
    std::copy_n(reg[p.emission].begin(),3,m.color.begin());
    m.light.wall = fade ? reg[fade->b][0]*fade->value[0] : 0;
    if (fade && !(m.light.wall > 0)) return {};
    const int textures = int(images.size());
    for (auto kind : {Kind::Cone,Kind::Shaft,Kind::Card,Kind::Plane,Kind::AnimatedPlane})
    for (int a=0;a<4*textures;++a) for (int b=0;b<4*textures;++b) {
        if (plane(kind) != masked_plane || (shaft(kind) && a != b) || (plane(kind) && a/4 == b/4)) continue;
        Layer layer[2]{{a/4,a%4},{b/4,b%4}};
        for (auto& k : layer) for (const auto& n : p.code) if (n.op == Op::Sample && n.b == k.texture) {
            k.clamp_u = n.clamp_u;
            k.clamp_v = n.clamp_v;
        }
        const auto sample = [&](int i, float u, float v) {
            const auto& k = layer[i];
            return images[k.texture].sample(k.clamp_u ? u : u-std::floor(u),k.clamp_v ? v : v-std::floor(v),
                                            k.channel,k.clamp_u,k.clamp_v);
        };
        auto fits = [&](const Light& l, const Shot& s, float value) {
            const float x = shade(l,s.pixel,sample,scroll(s.time));
            return std::abs(std::clamp(value,0.f,kind == Kind::Cone ? INFINITY : 1.f)-x) <= 2e-3f*std::max(x,.05f);
        };
        // A small gap keeps the wall fade below saturation. Planes have no
        // wall fade, so use a point near the side of the mask instead.
        Light l{kind,m.light.wall,1,1};
        Shot probe;
        bool found = false;
        for (int i=0;i<64 && !found;++i) {
            probe = shot();
            probe.pixel.view = {.36f,.48f,.8f};
            if (plane(kind)) { probe.pixel.u = .1f; probe.pixel.v = .3f; }
            probe.pixel.gap = 1e-3f*l.wall;
            probe.pixel.depth = 1e7f;
            const float far = authored(probe);
            const float one = shade(l,probe.pixel,sample,scroll(probe.time));
            probe.pixel.depth = near_plane+1;
            const float close = authored(probe);
            if (!(far > 0) || !(close > 0) || !(one > 0)) continue;
            l.eye = far/close;
            l.strength = far/one;
            found = true;
        }
        if (!found) continue;
        l.eye = std::round(l.eye);
        bool same = true;
        for (size_t i=0;i<shots.size() && same;++i) same = fits(l,shots[i],expected[i]);
        if (!same) continue;
        m.first = layer[0];
        m.second = layer[1];
        m.light = l;
        // Nothing is clamped in a cone, nor in a weak shaft: 5 * v * (1-v)^2 stays under 20/27.
        // The strength is then part of the colour.
        if (kind == Kind::Cone || (shaft(kind) && l.strength <= 27.f/20)) {
            for (auto& c : m.color) c *= l.strength;
            m.light.strength = 1;
        }
        return m;
    }
    return {};
}

// One texture for the program: green = first layer, alpha = second one. Linear values.
inline TextureData pack_layers(const ads::Plane& a, int channel_a, const ads::Plane* b = nullptr, int channel_b = 0) {
    int w = b ? std::max(a.w,b->w) : a.w, h = b ? std::max(a.h,b->h) : a.h;
    std::vector<float> green(size_t(w)*h), alpha(b ? size_t(w)*h : 0);
    for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
        const float u = (x+.5f)/w, v = (y+.5f)/h;
        green[size_t(y)*w+x] = a.sample(u,v,channel_a);
        if (b) alpha[size_t(y)*w+x] = b->sample(u,v,channel_b);
    }
    TextureData t;
    t.class_name = "Texture2D";
    t.tfc_name = "None";
    t.format = TextureFormat::DXT1;
    t.width = w;
    t.height = h;
    auto half = [&](std::vector<float>& image) {
        std::vector<float> next(size_t(w/2)*(h/2));
        for (int y=0;y<h/2;++y) for (int x=0;x<w/2;++x) {
            const size_t i = size_t(2*y)*w+2*x;
            next[size_t(y)*(w/2)+x] = .25f*(image[i]+image[i+1]+image[i+w]+image[i+w+1]);
        }
        image.swap(next);
    };
    const auto full = alpha;
    while (true) {
        TextureMip m;
        m.width = w;
        m.height = h;
        for (int by=0;by<h;by+=4) for (int bx=0;bx<w;bx+=4) {
            uint8_t px[16][3], block[8];
            for (int j=0;j<16;++j)
                for (auto& c : px[j]) c = uint8_t(std::lround(255*std::clamp(green[size_t(by+j/4)*w+bx+j%4],0.f,1.f)));
            encode_bc1_block(px,block);
            m.data.insert(m.data.end(),block,block+8);
        }
        m.bulk_count = m.bulk_size = int(m.data.size());
        t.mips.push_back(std::move(m));
        if (w <= 4 || h <= 4) break;
        half(green);
        w /= 2; h /= 2;
    }
    if (b) graph::pack_alpha(t,full);
    return t;
}

// A mesh of a beam, and the part of it that is behind a wall.
struct Piece {
    std::vector<V3> at;
    std::vector<Corner> corner;
    std::vector<uint16_t> index;
};
inline Piece piece_behind(const Piece& mesh, const V3& wall, const V3& towards) {
    Piece out;
    std::map<uint16_t,uint16_t> whole;                         // corner of the mesh to corner of the piece
    std::map<std::pair<uint16_t,uint16_t>,uint16_t> cut;       // the same for an edge that the wall cuts
    const auto depth = [&](uint16_t i) {
        const auto& p = mesh.at.at(i);
        return dot(towards,{wall[0]-p[0],wall[1]-p[1],wall[2]-p[2]});
    };
    const auto keep = [&](uint16_t i) {
        const auto [it,fresh] = whole.emplace(i,uint16_t(out.at.size()));
        if (fresh) { out.at.push_back(mesh.at[i]); out.corner.push_back(mesh.corner.at(i)); }
        return it->second;
    };
    const auto on_wall = [&](uint16_t a, uint16_t b) {
        if (b < a) std::swap(a,b);
        const auto [it,fresh] = cut.emplace(std::pair(a,b),uint16_t(out.at.size()));
        if (fresh) {
            const float t = depth(a)/(depth(a)-depth(b));
            const auto mix = [&](float x, float y) { return x+t*(y-x); };
            V3 p;
            Corner c;
            const auto &u = mesh.corner.at(a), &v = mesh.corner.at(b);
            c.u = mix(u.u,v.u); c.v = mix(u.v,v.v);
            for (int k=0;k<3;++k) {
                p[k] = mix(mesh.at[a][k],mesh.at[b][k]);
                c.normal[k] = mix(u.normal[k],v.normal[k]);
                c.tangent[k] = mix(u.tangent[k],v.tangent[k]);
            }
            out.at.push_back(p);
            out.corner.push_back(c);
        }
        return it->second;
    };
    for (size_t j=0;j+2<mesh.index.size();j+=3) {
        std::vector<uint16_t> shape;
        for (int k=0;k<3;++k) {
            const uint16_t a = mesh.index[j+k], b = mesh.index[j+(k+1)%3];
            const bool in = depth(a) > 0, next = depth(b) > 0;
            if (in) shape.push_back(keep(a));
            if (in != next) shape.push_back(on_wall(a,b));
        }
        for (size_t k=2;k<shape.size();++k) for (auto i : {shape[0],shape[k-1],shape[k]}) out.index.push_back(i);
    }
    return out;
}

// Free room along the three axes, up to the largest byte. Only the front of a
// surface counts: the top of a cone often starts inside its lamp or above the ceiling.
class Rooms {
public:
    static constexpr float reach = room_most;
    explicit Rooms(V3 lo, V3 hi) : lo_(lo), hi_(hi) {
        for (int k=0;k<3;++k) { lo_[k] -= reach; hi_[k] += reach; }
    }
    void add(const V3& a, const V3& b, const V3& c, bool two_sided) {
        for (int k=0;k<3;++k)
            if (std::max({a[k],b[k],c[k]}) < lo_[k] || std::min({a[k],b[k],c[k]}) > hi_[k]) return;
        const V3 e{b[0]-a[0],b[1]-a[1],b[2]-a[2]}, f{c[0]-a[0],c[1]-a[1],c[2]-a[2]};
        // The renderer keeps the triangles that turn this way.
        const V3 n{e[2]*f[1]-e[1]*f[2],e[0]*f[2]-e[2]*f[0],e[1]*f[0]-e[0]*f[1]};
        const uint32_t id = uint32_t(walls_.size());
        walls_.push_back({{a,b,c},n,two_sided});
        const float size = std::sqrt(dot(n,n));
        for (int k=0;k<3;++k) {
            if (std::abs(n[k]) < 1e-3f*size) continue;  // seen from its edge
            const int i = (k+1)%3, j = (k+2)%3;
            const auto range = [&](int axis, int& from, int& to) {
                from = cell(std::max(std::min({a[axis],b[axis],c[axis]}),lo_[axis]));
                to = cell(std::min(std::max({a[axis],b[axis],c[axis]}),hi_[axis]));
            };
            int x0,x1,y0,y1;
            range(i,x0,x1); range(j,y0,y1);
            for (int y=y0;y<=y1;++y) for (int x=x0;x<=x1;++x) grid_[k][key(x,y)].push_back(id);
        }
    }
    std::array<float,6> around(const V3& at) const {
        std::array<float,6> room;
        room.fill(reach);
        surfaces(at,[&](int way, float t, bool front) {
            if (front && t >= -.5f) room[way] = std::min(room[way],std::max(t,0.f));
        });
        return room;
    }
    // Where a beam enters the room that it lights: the first point on its way with only fronts around it.
    // The lamp end is often inside the lamp or above the ceiling, and the middle can be behind the lit wall.
    V3 entry(const V3& lamp, const V3& end) const { return opening(lamp,end).value_or(lamp); }
    std::optional<V3> opening(const V3& lamp, const V3& end) const {
        constexpr int steps = 64;
        for (int i=0;i<=steps;++i) {
            V3 at;
            for (int k=0;k<3;++k) at[k] = lamp[k]+(end[k]-lamp[k])*float(i)/steps;
            std::array<float,6> near;
            near.fill(INFINITY);
            std::array<bool,6> open;
            open.fill(true);
            surfaces(at,[&](int way, float t, bool front) {
                if (t < -.5f || t > near[way]) return;
                near[way] = t;
                open[way] = front && t > .5f;
            });
            if (std::all_of(open.begin(),open.end(),[](bool o) { return o; })) return at;
        }
        return std::nullopt;
    }
    // The room of a corner as it is seen from a point inside the beam. The rim of a cone often goes
    // through a wall. What such a corner needs is not the room next door, but how far it is behind
    // the wall: the distance to a plane is linear, so the light then ends exactly on the wall.
    std::array<float,6> around(const V3& at, const V3& inside) const {
        const V3 way{at[0]-inside[0],at[1]-inside[1],at[2]-inside[2]};
        float nearest;
        V3 front;
        const Wall* first = meet(inside,at,nearest,front);
        if (!first) return around(at);
        const float size = std::sqrt(dot(front,front)), step = std::max(0.f,nearest-.5f/std::max(std::sqrt(dot(way,way)),1.f));
        const V3 last{inside[0]+step*way[0],inside[1]+step*way[1],inside[2]+step*way[2]};
        auto room = around(last);
        const V3 left{first->corner[0][0]-at[0],first->corner[0][1]-at[1],first->corner[0][2]-at[2]};
        for (int k=0;k<3;++k) for (int side=0;side<2;++side) {
            const float sign = side ? 1.f : -1.f;
            auto& r = room[2*k+side];
            r -= sign*(at[k]-last[k]);
            if (sign*front[k] < -.05f*size) r = std::min(r,dot(front,left)/(sign*front[k]));
            r = std::clamp(r,-room_below,reach);
        }
        return room;
    }
    // The part of the way from a point inside the beam to its far end that is in front of the first wall.
    // 1: no wall cuts the beam.
    float free_part(const V3& inside, const V3& end) const {
        float nearest;
        V3 front;
        return meet(inside,end,nearest,front) ? nearest : 1.f;
    }
    // Where a beam comes out behind the first wall on its way: the plane of that wall, towards the lamp, and a point of the
    // beam in the room behind. Nothing when the rest is shorter than `least`, or when there is no room.
    struct Behind { V3 wall, towards, inside; };
    std::optional<Behind> behind(const V3& inside, const V3& end, float least = 30) const {
        float part;
        Behind out;
        if (!meet(inside,end,part,out.towards)) return std::nullopt;
        const V3 way{end[0]-inside[0],end[1]-inside[1],end[2]-inside[2]};
        const float length = std::sqrt(dot(way,way));
        if (!((1-part)*length > least)) return std::nullopt;
        const float past = part+.6f/length;  // a surface closer than half a unit does not count as open
        V3 from;
        for (int k=0;k<3;++k) { out.wall[k] = inside[k]+part*way[k]; from[k] = inside[k]+past*way[k]; }
        const auto found = opening(from,end);
        if (!found) return std::nullopt;
        out.inside = *found;
        const V3 rest{end[0]-out.inside[0],end[1]-out.inside[1],end[2]-out.inside[2]};
        if (!(std::sqrt(dot(rest,rest)) > least)) return std::nullopt;
        return out;
    }
    bool sees(const V3& inside, const V3& at) const {
        float part;
        V3 front;
        return !meet(inside,at,part,front);
    }
    size_t walls() const { return walls_.size(); }

private:
    struct Wall { std::array<V3,3> corner; V3 normal; bool two_sided; };
    // The first front on the way between two points, how far on it, and its normal towards the first point.
    const Wall* meet(const V3& inside, const V3& at, float& nearest, V3& front) const {
        const V3 way{at[0]-inside[0],at[1]-inside[1],at[2]-inside[2]};
        const Wall* first = nullptr;
        nearest = 1;
        front = {};
        for (const auto& w : walls_) {
            bool apart = false;
            for (int k=0;k<3 && !apart;++k)
                apart = std::max({w.corner[0][k],w.corner[1][k],w.corner[2][k]}) < std::min(at[k],inside[k]) ||
                        std::min({w.corner[0][k],w.corner[1][k],w.corner[2][k]}) > std::max(at[k],inside[k]);
            const float slope = dot(w.normal,way);
            if (apart || slope == 0 || (slope > 0 && !w.two_sided)) continue;
            const auto& a = w.corner[0];
            const float t = dot(w.normal,{a[0]-inside[0],a[1]-inside[1],a[2]-inside[2]})/slope;
            if (!(t > 0) || t >= nearest) continue;
            const V3 p{inside[0]+t*way[0],inside[1]+t*way[1],inside[2]+t*way[2]};
            bool within = true;
            for (int s=0;s<3 && within;++s) {
                const auto &b = w.corner[s], &c = w.corner[(s+1)%3];
                const V3 e{c[0]-b[0],c[1]-b[1],c[2]-b[2]}, f{p[0]-b[0],p[1]-b[1],p[2]-b[2]};
                const V3 side{e[2]*f[1]-e[1]*f[2],e[0]*f[2]-e[2]*f[0],e[1]*f[0]-e[0]*f[1]};
                within = dot(side,w.normal) >= 0;
            }
            if (!within) continue;
            nearest = t;
            first = &w;
            const float turn = slope > 0 ? -1.f : 1.f;
            front = {turn*w.normal[0],turn*w.normal[1],turn*w.normal[2]};
        }
        return first;
    }
    // Every surface straight below and above a point on each axis: way as in Corner::room, distance, front or back.
    template<class See> void surfaces(const V3& at, See see) const {
        for (int k=0;k<3;++k) {
            const int i = (k+1)%3, j = (k+2)%3;
            const auto found = grid_[k].find(key(cell(at[i]),cell(at[j])));
            if (found == grid_[k].end()) continue;
            for (const auto id : found->second) {
                const auto& w = walls_[id];
                float area = 0, height = 0;
                bool in = true, out = true;
                for (int s=0;s<3;++s) {
                    const auto &p = w.corner[(s+1)%3], &q = w.corner[(s+2)%3];
                    const float x = (p[i]-at[i])*(q[j]-at[j])-(p[j]-at[j])*(q[i]-at[i]);
                    in &= x >= 0; out &= x <= 0;
                    area += x;
                    height += x*w.corner[s][k];
                }
                if ((!in && !out) || area == 0) continue;
                const float d = height/area-at[k];
                for (int side=0;side<2;++side)
                    see(2*k+side,side ? d : -d,w.two_sided || (side ? w.normal[k] <= 0 : w.normal[k] >= 0));
            }
        }
    }
    static int cell(float x) { return int(std::floor(x/128)); }
    static uint64_t key(int x, int y) { return uint64_t(uint32_t(x)) << 32 | uint32_t(y); }
    V3 lo_, hi_;
    std::vector<Wall> walls_;
    std::unordered_map<uint64_t,std::vector<uint32_t>> grid_[3];
};

} // namespace amr::me::beam
