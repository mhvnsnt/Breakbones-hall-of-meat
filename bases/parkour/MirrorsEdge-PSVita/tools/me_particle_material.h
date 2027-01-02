#pragma once
// Cook side of the particle materials, see core/particle_look.h for what the console gets.
//
// The graph of the material is measured, not recognised: we ask it for colour and opacity under many particle colours and many
// lights behind it, choose the look that follows it best, and measure the rest of the difference in codes of the frame.
#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

#include "core/particle_look.h"
#include "core/mesh.h"
#include "me_diffuse_material.h"
#include "../third_party/meshoptimizer/meshoptimizer.h"
#include "vita/lightmap_math.h"

namespace amr::me::particle {

using particles::Fade;
using particles::Look;
using Rgb = Look::Rgb;
using Rgba = std::array<float,4>;

constexpr float far_away = 8000;
struct Graph {
    graph::Program program;
    int emission = -1, opacity = -1;
    int diffuse = -1;  // of a lit material: it shows under `lamp`
    MaterialBlend blend = MaterialBlend::Opaque;
    std::vector<ads::Plane> images;
    // Every emitter gives its particles this colour. The look then holds it, and takes no other from the particle.
    std::optional<Rgb> colour;
    // For Look::ages: what one emitter gives a particle in equal parts of its life, how long it lives, and the piece of the picture
    // that it shows (left, top, width, height).
    std::vector<Rgba> life;
    float seconds = 0;
    std::array<float,4> piece{0,0,1,1};
    Rgba at_life(float t) const {
        const float at = std::clamp(t,0.f,1.f)*float(life.size()-1);
        const size_t i = std::min(size_t(at),life.size()-1), k = std::min(i+1,life.size()-1);
        Rgba out;
        for (int c = 0; c < 4; ++c) out[c] = life[i][c]+(life[k][c]-life[i][c])*(at-float(i));
        return out;
    }
    float from_side = 1, from_far = far_away;  // the view that the picture is made from
};
// Far enough that nothing of a material is thinner for being near.

// The light on a lit piece (paper, leaves, cloth). The PC lights each one where it is, ours all have the same. A choice, not a
// figure of the PC.
constexpr float lamp = .6f;

// What our look leaves out. Empty when the graph has none of it.
inline std::string left_out(const graph::Program& p) {
    for (const auto& n : p.code) {
        if (n.op == graph::Op::View && !n.b) return "place on the screen";
        // Of the place on the screen we have the third and the fourth part, which are the distance, see fit_close.
        const auto from = graph::Compiler::inputs_of(n);
        for (const int i : from)
            if (p.code[i].op == graph::Op::View && !(n.op == graph::Op::Mask && !(n.b & 3))) return "place on the screen";
    }
    return {};
}

// A texture that lies on the screen while the particle flies over it, a glint: here it lies on the particle.
inline void glints_stay(graph::Program& p) {
    std::vector<bool> flat(p.code.size());
    for (auto& n : p.code)
        if (n.op == graph::Op::Mask && n.b && !(n.b & ~3) && p.code[n.a].op == graph::Op::View) flat[size_t(n.a)] = true;
    for (size_t i = 0; i < p.code.size(); ++i) {
        if (!flat[i]) continue;
        bool only = true;  // all that reads it takes the place across the screen
        for (const auto& n : p.code) {
            const auto from = graph::Compiler::inputs_of(n);
            for (const int k : from) only &= size_t(k) != i || (n.op == graph::Op::Mask && n.b && !(n.b & ~3));
        }
        if (!only) continue;
        for (auto& n : p.code)
            if (n.op == graph::Op::Mask && n.a == int(i)) {
                const auto width = n.width;
                n = {};
                n.op = graph::Op::Coord, n.value = {.2f,.2f,0,0}, n.width = width;
            }
        p.code[i].b = 1;  // nothing reads it any more
    }
}

// The fastest texture of the graph, in widths of the picture per second. 0: it stands still.
inline float speed_of(const graph::Program& p) {
    float most = 0;
    for (const auto& n : p.code)
        if (n.op == graph::Op::Pan) most = std::max({most,std::abs(n.value[0]),std::abs(n.value[1])});
        else if (n.op == graph::Op::Turn) most = std::max(most,std::abs(n.value[2])*.5f);  // at the edge
    return most;
}
// The flip-book of the graph: how many pictures, and the seconds that each stands. No pictures: there is none.
struct Book { int columns = 0, rows = 0; float step = 0; };
inline Book book_of(const graph::Program& p) {
    for (const auto& n : p.code)
        if (n.op == graph::Op::Page) return {int(n.value[0]),int(n.value[1]),n.value[2]};
    return {};
}
// True when the red and the green of the particle choose among pictures, each at a half.
inline bool picks(const graph::Program& p) {
    int found = 0;
    for (const auto& n : p.code) {
        if (n.op != graph::Op::Greater) continue;
        const auto &a = p.code[n.a], &b = p.code[n.b];
        if (a.op == graph::Op::Mask && p.code[a.a].op == graph::Op::Vertex && b.op == graph::Op::Constant && b.value[0] == .5f) found |= a.b;
    }
    return found == 3;
}
// Where a surface stands this close behind, the PC makes the particle thinner. 0: it does not.
inline float soft_of(const graph::Program& p) {
    for (const auto& n : p.code)
        if (n.op == graph::Op::Fade) {
            const auto& depth = p.code[n.b];
            return depth.op == graph::Op::Constant ? depth.value[0]*n.value[0] : 1.f;
        }
    return 0;
}

inline float code(float linear) { return 255*vita::xbox_linear_to_gamma(std::clamp(linear,0.f,1.f)); }

struct Seen { Rgb light; float opacity; };

class Measure {
public:
    explicit Measure(const Graph& g) : facing(g.from_side), depth(g.from_far), g_(g) {}
    float time = 0, facing, depth;
    std::optional<std::array<float,2>> chosen;  // the red and the green of every particle, whatever is asked
    Seen operator()(float u, float v, Rgba particle, const Rgb& behind) {
        if (g_.colour) for (int k = 0; k < 3; ++k) particle[k] = (*g_.colour)[k];
        if (chosen) particle[0] = (*chosen)[0], particle[1] = (*chosen)[1];
        graph::Look look;
        look.time = time;
        look.gap = 1e6f;
        look.behind = {behind[0],behind[1],behind[2],0};
        graph::Streams uv;
        uv.fill({g_.piece[0]+u*g_.piece[2],g_.piece[1]+v*g_.piece[3]});
        g_.program.evaluate(uv,g_.images,reg_,facing,particle,depth,&look);
        Seen s;
        for (int k = 0; k < 3; ++k) {
            s.light[k] = g_.emission < 0 ? 0 : std::max(0.f,reg_[g_.emission][k]);
            if (g_.diffuse >= 0) s.light[k] += lamp*std::max(0.f,reg_[g_.diffuse][k]);
            // It multiplies the frame: all of it is there, and shows what is behind through its colour.
            if (g_.blend == MaterialBlend::Modulate) s.light[k] *= behind[k];
        }
        float a = g_.opacity < 0 ? 1 : reg_[g_.opacity][0];
        s.opacity = std::clamp(a,0.f,4.f);  // some go far over one before the particle fades them
        return s;
    }
private:
    const Graph& g_;
    std::vector<graph::Vec> reg_;
};

// True when this colour gives another opacity than white does. A look has no place for that, see Graph::colour.
inline bool covers_by_colour(const Graph& g, const Rgb& colour) {
    Measure see(g);
    double white = 0, off = 0;
    for (uint32_t i = 0; i < 300; ++i) {
        const uint32_t at = i*2654435761u;
        const float u = (at&0xffff)/65536.f, v = (at>>16)/65536.f;
        const float a = std::min(see(u,v,{1,1,1,1},{.5f,.5f,.5f}).opacity,1.f);
        const float b = std::min(see(u,v,{colour[0],colour[1],colour[2],1},{.5f,.5f,.5f}).opacity,1.f);
        white += a, off += std::abs(a-b);
    }
    return off > .05*white;
}

// A flat piece of a mesh in copies of its picture that lie side by side: cut along their edges, and each part moved into the
// first copy. A hundredth over an edge only smears it and is not worth a cut.
using Corner = particles::Shape::Corner;
inline void cut_to_picture(std::vector<Corner> piece, std::vector<Corner>* out) {
    for (float Corner::* axis : {&Corner::u,&Corner::v}) {
        float low = 1e9f, high = -1e9f;
        for (const auto& c : piece) low = std::min(low,c.*axis), high = std::max(high,c.*axis);
        const float first = std::floor(low+.02f), edge = first+1;
        if (high > edge+.1f) {
            std::vector<Corner> parts[2];
            for (size_t i = 0; i < piece.size(); ++i) {
                const Corner &a = piece[i], &b = piece[(i+1)%piece.size()];
                const float da = a.*axis-edge, db = b.*axis-edge;
                if (da <= 0) parts[0].push_back(a);
                if (da >= 0) parts[1].push_back(a);
                if (da*db < 0) {
                    const float t = da/(da-db);
                    Corner c;
                    for (float Corner::* m : {&Corner::x,&Corner::y,&Corner::z,&Corner::u,&Corner::v,&Corner::nx,&Corner::ny,&Corner::nz})
                        c.*m = a.*m+(b.*m-a.*m)*t;
                    c.*axis = edge;
                    parts[0].push_back(c), parts[1].push_back(c);
                }
            }
            for (auto& p : parts) if (p.size() > 2) cut_to_picture(std::move(p),out);
            return;
        }
        for (auto& c : piece) c.*axis -= first;
    }
    for (size_t i = 2; i < piece.size(); ++i) out->insert(out->end(),{piece[0],piece[i-1],piece[i]});
}

// Fewer triangles for a mesh of too many. The answer is how far its surface moved, as a part of its size, and 0 without a change.
constexpr float moved_most = .1f;
inline float fewer_triangles(const std::vector<RenderVertex>& vertices, std::vector<uint32_t>* part, size_t most) {
    if (part->size() <= 3*most) return 0;
    std::vector<float> also;
    for (const auto& v : vertices) also.insert(also.end(),{v.u,v.v,v.normal.x,v.normal.y,v.normal.z});
    const float weights[] = {.5f,.5f,.1f,.1f,.1f};
    std::vector<uint32_t> out(part->size());
    float moved = 0;
    out.resize(meshopt_simplifyWithAttributes(out.data(),part->data(),part->size(),&vertices[0].pos.x,vertices.size(),sizeof(RenderVertex),
                                              also.data(),5*sizeof(float),weights,5,nullptr,3*most,moved_most,0,&moved));
    if (!out.empty()) *part = std::move(out);
    return moved;
}

// The first part of a mesh, as the particles wear it.
struct Worn { bool tried = false; Object* own = nullptr; particles::Shape shape; std::string why; size_t count = 0; float moved = 0; };
inline Worn shape_of(Linker& linker, Object* mesh, int most) {
    Worn out;
    out.tried = true;
    RenderMesh m;
    std::string error;
    if (!load_static_mesh(linker,mesh,&m,&error) || m.sections.empty()) return out.why = "cannot be read", out;
    const auto& part = m.sections.front();
    out.own = part.material;
    if (part.material) out.shape.material = part.material->path();
    out.count = part.index_count;
    std::vector<uint32_t> all(m.indices.begin()+part.first_index,m.indices.begin()+part.first_index+part.index_count);
    // Cutting makes triangles, so a mesh that comes out with too many starts again with fewer.
    for (size_t limit = size_t(most); limit >= size_t(most)/4; limit = limit*3/4) {
        auto some = all;
        out.moved = fewer_triangles(m.vertices,&some,limit);
        if (some.size() > 3*limit) break;
        out.shape.corners.clear();
        for (size_t i = 0; i+2 < some.size(); i += 3) {
            std::vector<Corner> piece;
            for (size_t k = 0; k < 3; ++k) {
                const auto& c = m.vertices[some[i+k]];
                piece.push_back({c.pos.x,c.pos.y,c.pos.z,c.u,c.v,c.normal.x,c.normal.y,c.normal.z});
            }
            cut_to_picture(std::move(piece),&out.shape.corners);
        }
        if (out.shape.corners.size() <= 3*size_t(most)) return out;
    }
    out.shape.corners.clear();
    out.why = "of many triangles";
    return out;
}

// Many materials for a mesh show less where the mesh is seen from the side. False when the side changes more than how much
// there is of it, or changes it in another way than Look::rim. Call it with the look that the front was given.
inline bool fit_rim(const Graph& g, Look* l) {
    bool any = false;
    for (const auto& n : g.program.code) any |= n.op == graph::Op::Fresnel;
    if (!any) return true;
    if (l->fade == Fade::Erode || l->clip > 0) return false;
    Measure see(g);
    constexpr float sides[] = {.9f,.75f,.6f,.45f,.3f,.15f,0};
    constexpr int places = 300;
    std::vector<float> front(places), seen;
    for (int pass = -1; pass < int(std::size(sides)); ++pass)
        for (int i = 0; i < places; ++i) {
            const uint32_t at = uint32_t(i)*2654435761u;
            see.facing = pass < 0 ? 1.f : sides[pass];
            const auto s = see((at&0xffff)/65536.f,(at>>16)/65536.f,{1,1,1,1},{.5f,.5f,.5f});
            if (pass < 0) front[i] = std::min(s.opacity,1.f);
            else seen.push_back(std::min(s.opacity,1.f));
            see.facing = 1;
            const auto f = see((at&0xffff)/65536.f,(at>>16)/65536.f,{1,1,1,1},{.5f,.5f,.5f});
            if (s.opacity > .02f) for (int k = 0; k < 3; ++k) if (std::abs(code(s.light[k])-code(f.light[k])) > 6) return false;
        }
    double shown = 0, best = 1e9;
    for (const float f : front) shown += f;
    Look t;
    for (t.rim_power = 1; t.rim_power < 6.1f; t.rim_power += 1)
        for (t.rim = 0; t.rim < 5; t.rim += .05f) {
            double off = 0;
            for (size_t j = 0; j < seen.size(); ++j) off += std::abs(seen[j]-front[j%places]*rim_of(t,sides[j/places]));
            if (off < best) best = off, l->rim = t.rim, l->rim_power = t.rim_power;
        }
    return best <= .05*shown*double(std::size(sides));
}

// The light of a mesh that grows towards its edges, Look::edge. False when it does something else. Then the picture is that of the
// very side, `from_side` 0.
inline bool fit_edge(const Graph& g, Look* l) {
    Measure see(g);
    constexpr float sides[] = {1,.9f,.75f,.6f,.45f,.3f,.15f};
    constexpr int places = 200;
    double off_best = 1e9, whole = 0;
    std::vector<float> full, seen;
    for (int i = 0; i < places; ++i) {
        const uint32_t at = uint32_t(i)*2654435761u;
        const auto read = [&](float facing) {
            see.facing = facing;
            return see((at&0xffff)/65536.f,(at>>16)/65536.f,{1,1,1,1},{.5f,.5f,.5f});
        };
        const auto side = read(0);
        const bool there = side.opacity > .02f;
        full.push_back(there ? particles::brightness(side.light) : 0), whole += full.back();
        for (const float f : sides) {
            const auto s = read(f);
            if (std::abs(std::min(s.opacity,1.f)-std::min(side.opacity,1.f)) > .03f) return false;
            seen.push_back(there ? particles::brightness(s.light) : 0);
        }
    }
    if (!(whole > 0)) return false;
    Look t;
    for (t.edge_power = .25f; t.edge_power < 6.1f; t.edge_power += .25f) for (t.edge_least = 0; t.edge_least < 1; t.edge_least += .01f) {
        double off = 0;
        for (size_t j = 0; j < seen.size(); ++j) off += std::abs(seen[j]-full[j/std::size(sides)]*edge_of(t,sides[j%std::size(sides)]));
        if (off < off_best) off_best = off, l->edge_least = t.edge_least, l->edge_power = t.edge_power;
    }
    if (off_best <= .05*whole*double(std::size(sides))) return true;
    l->edge_least = l->edge_power = 1;
    return false;
}

// What a look without a rule for the side or the distance gets wrong: the mean difference of the frame between the view that the
// picture was made from and other views, as a share of the difference that the particle makes at all.
inline float share_of_view(const Graph& g, bool sides, bool depths) {
    Measure see(g);
    constexpr Rgb behind{.2f,.24f,.3f};
    double changed = 0, whole = 0;
    for (int i = 0; i < 200; ++i) {
        const uint32_t at = uint32_t(i)*2654435761u;
        const auto frame = [&](float facing, float depth) {
            see.facing = facing, see.depth = depth;
            const auto s = see((at&0xffff)/65536.f,(at>>16)/65536.f,{1,1,1,.8f},behind);
            const float a = g.blend == MaterialBlend::Masked ? float(s.opacity >= g.program.clip) : std::min(s.opacity,1.f);
            Rgb out;
            for (int k = 0; k < 3; ++k) out[k] = code(g.blend == MaterialBlend::Additive ? behind[k]+a*s.light[k] : behind[k]*(1-a)+a*s.light[k]);
            return out;
        };
        const auto most = [](const Rgb& a, const Rgb& b) { return std::max({std::abs(a[0]-b[0]),std::abs(a[1]-b[1]),std::abs(a[2]-b[2])}); };
        const Rgb made = frame(g.from_side,g.from_far), bare{code(behind[0]),code(behind[1]),code(behind[2])};
        for (const float side : {1.f,.8f,.6f,.4f,.2f}) for (const float depth : {150.f,400.f,1000.f,3000.f}) {
            if ((!sides && side != 1) || (!depths && depth != 400)) continue;
            const Rgb now = frame(sides ? side : g.from_side,depths ? depth : g.from_far);
            changed += most(now,made), whole += most(now,bare);
        }
    }
    return whole > 0 ? float(changed/whole) : 1.f;
}

// Smoke that fades on its way to the eye. False when the distance does something else than Look::close.
inline bool fit_close(const Graph& g, Look* l) {
    bool any = false;
    for (const auto& n : g.program.code) any |= n.op == graph::Op::View;
    if (!any) return true;
    if (l->fade == Fade::Erode || l->clip > 0) return false;
    Measure see(g);
    constexpr float depths[] = {15,25,40,70,110,160,210,300,500,1000,2000,4000,far_away};
    constexpr int places = 200, count = int(std::size(depths));
    std::array<double,std::size(depths)> sums{};
    std::vector<float> front, seen;  // each place far away, and at every distance
    double whole = 0;
    for (int i = 0; i < places; ++i) {
        const uint32_t at = uint32_t(i)*2654435761u;
        const auto read = [&](float depth) {
            see.depth = depth;
            return see((at&0xffff)/65536.f,(at>>16)/65536.f,{1,1,1,1},{.5f,.5f,.5f});
        };
        const auto far = read(far_away);
        whole += std::min(far.opacity,1.f);
        front.push_back(std::min(far.opacity,1.f));
        for (int d = 0; d < count; ++d) {
            const auto s = read(depths[d]);
            sums[d] += std::min(s.opacity,1.f);
            seen.push_back(std::min(s.opacity,1.f));
            if (s.opacity > .02f) for (int k = 0; k < 3; ++k) if (std::abs(code(s.light[k])-code(far.light[k])) > 6) return false;
        }
    }
    if (!(whole > 0)) return false;
    double best = 1e9;
    Look t;
    for (t.close = 0; t.close <= far_away; t.close += t.close < 1000 ? 5 : 50) {
        double off = 0;
        for (int d = 0; d < count; ++d) off += std::abs(sums[d]/whole-close_of(t,depths[d]));
        if (off < best) best = off, l->close = t.close;
    }
    // Each place must lose the same share. A beam that gets narrower keeps its middle and loses its edges, see fit_line.
    double places_off = 0;
    for (size_t j = 0; j < seen.size(); ++j) places_off += std::abs(seen[j]-front[j/count]*close_of(*l,depths[j%count]));
    return best <= .03*count && places_off <= .1*whole*count;
}

// The light of a beam, over its whole width, as it comes nearer. False when it does not get narrower as Look::line says.
struct Beam { bool fits = false; float line = 0, off = 0; };
inline Beam fit_line(const Graph& g) {
    Measure see(g);
    constexpr float depths[] = {60,90,125,180,250,350,500,700,1000,2000,4000};
    constexpr int places = 600, count = int(std::size(depths));
    const auto light = [&](float depth) {
        see.depth = depth;
        double sum = 0;
        for (int i = 0; i < places; ++i) {
            const uint32_t at = uint32_t(i)*2654435761u;
            const auto s = see((at&0xffff)/65536.f,(at>>16)/65536.f,{1,1,1,1},{.5f,.5f,.5f});
            sum += std::min(s.opacity,1.f)*particles::brightness(s.light);
        }
        return sum;
    };
    const double whole = light(far_away);
    Beam best;
    if (!(whole > 0)) return best;
    std::array<double,std::size(depths)> share{};
    for (int d = 0; d < count; ++d) share[d] = light(depths[d])/whole;
    best.off = 1e9f;
    Look t;
    for (t.line = 0; t.line <= 1000; t.line += 10) {
        double off = 0;
        for (int d = 0; d < count; ++d) off += std::abs(share[d]-line_of(t,depths[d]));
        if (off/count < best.off) best.off = float(off/count), best.line = t.line;
    }
    best.fits = best.off <= .08f;
    return best;
}
// Such a beam needs a mesh whose picture lies across it: opposite corners, the axis x in the middle of the picture.
inline bool is_beam(const particles::Shape& shape) {
    for (const auto& a : shape.corners) {
        bool other = false;
        for (const auto& b : shape.corners)
            other |= std::abs(a.x-b.x) < .01f && std::abs(a.y+b.y) < .01f && std::abs(a.z+b.z) < .01f && std::abs(a.v+b.v-1) < .02f;
        if (!other) return false;
    }
    return !shape.corners.empty();
}

// A view that is nearer to most of the others than the front or the far one, for a material that changes with the view in a way
// that no rule says. Some have no light at all in just one view.
inline float better_view(const Graph& g, bool sides, Graph* out) {
    float best = share_of_view(g,sides,!sides);
    *out = g;
    const std::array<float,3> views = sides ? std::array<float,3>{.8f,.6f,.4f} : std::array<float,3>{3000,1000,400};
    for (const float at : views) {
        Graph t = g;
        (sides ? t.from_side : t.from_far) = at;
        const float share = share_of_view(t,sides,!sides);
        if (share < best*.8f) best = share, *out = t;
    }
    return best;
}

struct Picture { int w = 0, h = 0; std::vector<float> rgb, alpha; };
struct Fitted {
    Look look;
    Picture picture;
    size_t compared = 0;       // 0: nothing of the picture is seen, and no difference says nothing
    float none = 0;            // the mean difference when nothing is drawn
    float mean = 0, high = 0;  // difference of the frame, in codes of 255: mean and the 95th of 100
};

// `side` x `side` pictures, one after the other `step` seconds apart, in a picture of w x h. With `pick` the four of Look::pick.
// With `steps` they are those of Look::steps, or those of Look::ages for a graph with a `life`.
inline Fitted fit(const Graph& g, int w, int h, int side = 1, float step = 0, bool pick = false, bool steps = false) {
    Measure see(g);
    Fitted out;
    Look& l = out.look;
    l.add = g.blend == MaterialBlend::Additive;
    l.side = side, l.step = step, l.pick = pick, l.steps = steps && g.life.empty(), l.ages = steps && !g.life.empty();
    float faded = 1;  // the alpha of the step that `place` found
    std::array<float,2> off_on{0,1};
    const auto place = [&](size_t i) {
        const float x = (i%w+.5f)/w*side, y = (i/w+.5f)/h*side;
        see.time = (std::floor(y)*side+std::floor(x))*step;
        if (steps) faded = (std::floor(y)*side+std::floor(x))/float(side*side-1);  // the root of the alpha, or the part of the life
        if (l.ages) see.time = faded*g.seconds;
        if (pick) see.chosen = {off_on[size_t(x)],off_on[size_t(y)]};
        return std::pair<float,float>{x-std::floor(x),y-std::floor(y)};
    };
    const size_t texels = size_t(w)*h;
    std::vector<size_t> some;  // about 600 places, over the whole picture
    for (size_t i = 0; i < 600; ++i) some.push_back((i*2654435761u)%texels);
    constexpr Rgb dark{0,0,0}, grey{.5f,.5f,.5f};
    const Rgb lights[] = {{.08f,.08f,.1f},{.2f,.24f,.3f},{.5f,.45f,.4f},{.8f,.8f,.75f}};
    const Rgba white{1,1,1,1};

    // Opacity: which channel fades it, and how.
    if (g.blend == MaterialBlend::Masked) l.clip = std::max(g.program.clip,1e-3f);
    std::vector<Rgba> tints;
    for (const float a : {.95f,.7f,.4f,.15f}) for (const Rgb c : {Rgb{1,1,1},Rgb{.8f,.5f,.3f},Rgb{.3f,.6f,.9f}}) tints.push_back({c[0],c[1],c[2],a});
    const auto cut = [](float a) { return std::min(a,1.f); };
    float best = 1e9f;
    if (steps) l.fade = Fade::Full;
    else for (int from : {3,0,1,2}) if (from == 3 || !g.colour) for (auto fade : {Fade::Once,Fade::Full,Fade::Twice,Fade::Erode}) {
        Rgba full = white;
        if (fade == Fade::Erode) full[from] = .02f;
        Look bare;
        bare.fade = fade;
        float off = 0, shown = 0;
        for (size_t i = 0; i < some.size(); ++i) {
            const auto [u,v] = place(some[i]);
            const float t = see(u,v,full,grey).opacity;
            shown += cut(t);
            for (const auto& p : tints) {
                const auto c = cover(bare,p[from]);
                off += std::abs(std::clamp(t*c.scale+c.offset,0.f,1.f)-cut(see(u,v,p,grey).opacity));
            }
        }
        if (shown < .002f*some.size()) continue;  // nothing to see is no reference
        if (off < best*.98f) best = off, l.fade = fade, l.alpha_from = uint8_t(from);
    }
    Rgba full = white;
    if (l.fade == Fade::Erode) full[l.alpha_from] = .02f;
    const auto whole = [&](float u, float v, const Rgb& behind) {
        if (l.ages) full = g.at_life(faded);
        else if (steps) full[3] = std::max(faded*faded,1e-4f);  // some take 0 to the power of 0
        return see(u,v,full,behind);
    };
    // Its share of the brightness behind.
    double at_dark = 0, at_grey = 0;
    for (const size_t i : some) {
        const auto [u,v] = place(i);
        at_dark += whole(u,v,dark).opacity;
        at_grey += whole(u,v,grey).opacity;
    }
    if (at_grey > 1e-4) {
        l.opacity = float(at_dark/at_grey);
        if (std::abs(l.opacity-1) < .01f) l.opacity = 1;
        l.opacity_behind = (1-l.opacity)/particles::brightness(grey);
    }

    // Colour. The picture holds what the material shows on black; if that is nothing, what it makes of the light behind.
    out.picture = {w,h,std::vector<float>(texels*3),std::vector<float>(texels)};
    std::vector<float> own(texels*3), scene(texels*3);
    double own_sum = 0, weight = 0;
    for (size_t i = 0; i < texels; ++i) {
        const auto [u,v] = place(i);
        l.strength = std::max(l.strength,whole(u,v,grey).opacity);
    }
    Rgb own_most{0,0,0}, scene_mean{0,0,0};
    float scene_least = 1e9f, scene_most = 0;
    for (size_t i = 0; i < texels; ++i) {
        const auto [u,v] = place(i);
        const auto a = whole(u,v,dark), b = whole(u,v,grey);
        out.picture.alpha[i] = b.opacity/l.strength;
        const float cover = l.add ? 1.f : cut(b.opacity);
        weight += cover;
        for (int k = 0; k < 3; ++k) {
            own[3*i+k] = a.light[k];
            scene[3*i+k] = std::max(0.f,b.light[k]-a.light[k])/grey[k];
            own_sum += cover*a.light[k];
            scene_mean[k] += cover*scene[3*i+k];
            if (cover > .02f) own_most[k] = std::max(own_most[k],a.light[k]);
        }
        if (cover > .1f) {
            const float s = std::max({scene[3*i],scene[3*i+1],scene[3*i+2]});
            scene_least = std::min(scene_least,s), scene_most = std::max(scene_most,s);
        }
    }
    weight = std::max(weight,1e-6);
    for (auto& c : scene_mean) c = float(c/weight);
    const bool has_own = std::max({own_most[0],own_most[1],own_most[2]}) > .06f;  // some clamp a dark colour to .05
    const bool has_scene = scene_most > .02f;
    const bool drawn_scene = has_scene && !has_own && scene_most > 1.3f*std::max(scene_least,.01f);
    if (has_own || drawn_scene) {
        const auto& source = has_own ? own : scene;
        Rgb most = own_most;
        if (!has_own) most = {scene_most,scene_most,scene_most};
        for (size_t i = 0; i < texels; ++i) for (int k = 0; k < 3; ++k)
            out.picture.rgb[3*i+k] = most[k] > 0 ? std::min(1.f,source[3*i+k]/most[k]) : 0;
        l.picture = has_own ? most : Rgb{0,0,0};
        if (has_own && has_scene) {
            // scene = behind + own x picture_behind, over the covered texels
            double sw = 0, sx = 0, sy = 0, sxx = 0, sxy = 0;
            for (size_t i = 0; i < texels; ++i) for (int k = 0; k < 3; ++k) {
                const double q = l.add ? 1. : out.picture.alpha[i], x = own[3*i+k], y = scene[3*i+k];
                sw += q; sx += q*x; sy += q*y; sxx += q*x*x; sxy += q*x*y;
            }
            const double spread = sxx*sw-sx*sx;
            const double slope = spread > 1e-6*sw*sw ? (sxy*sw-sx*sy)/spread : 0;
            const double rest = (sy-slope*sx)/sw;
            // `picture_behind` multiplies the bare picture. With colours of different gains it takes their mean.
            l.picture_behind = float(std::max(0.,slope)*(most[0]+most[1]+most[2])/3);
            if (l.picture_behind < .02f) l.picture_behind = 0;
            for (int k = 0; k < 3; ++k) l.behind[k] = l.picture_behind == 0 ? scene_mean[k] : rest > .03 ? float(rest) : 0.f;
        } else if (!has_own) {
            l.picture_behind = scene_most;
        }
    } else {
        std::fill(out.picture.rgb.begin(),out.picture.rgb.end(),1.f);
        if (has_scene) l.behind = scene_mean;
        else l.picture = {float(own_sum/weight/3),float(own_sum/weight/3),float(own_sum/weight/3)};
        if (l.picture[0] < .005f) l.picture = {0,0,0};
    }

    // Which of the two parts takes the colour of the particle, and how far the whole is from the graph.
    const Rgba particles_[] = {{1,1,1,.9f},{.7f,.5f,.3f,.6f},{.25f,.3f,.4f,.8f},{1,.8f,.5f,.3f}};
    std::vector<float> off;
    double nothing = 0;
    off_on = {.2f,.8f};  // other numbers than those that made the picture
    const auto distance = [&](const Look& look) {
        off.clear();
        nothing = 0;
        for (const size_t i : some) {
            const auto [u,v] = place(i);
            Rgba texel{out.picture.rgb[3*i],out.picture.rgb[3*i+1],out.picture.rgb[3*i+2],out.picture.alpha[i]};
            if (steps) {  // half way to the next step, where the console mixes both
                const size_t cell_w = size_t(w/side), cell_h = size_t(h/side), column = i%w/cell_w, row = i/w/cell_h;
                if (column+1 == size_t(side) && row+1 == size_t(side)) continue;
                const size_t next = column+1 < size_t(side) ? i+cell_w : i+cell_h*w-column*cell_w;
                for (int k = 0; k < 3; ++k) texel[k] = .5f*(texel[k]+out.picture.rgb[3*next+k]);
                texel[3] = .5f*(texel[3]+out.picture.alpha[next]);
            }
            if (!steps && texel[3]*l.strength < .02f) continue;
            for (auto p : particles_) for (const auto& s : lights) {
                if (l.ages) {
                    const float between = faded+.5f/float(side*side-1);
                    p = g.at_life(between), see.time = between*g.seconds;
                } else if (steps) p[3] = std::pow(faded+.5f/float(side*side-1),2.f);
                auto want = see(u,v,p,s);
                want.opacity = l.clip > 0 ? want.opacity >= l.clip : cut(want.opacity);
                const auto got = shade(look,texel,g.colour || l.ages ? Rgba{1,1,1,p[3]} : pick ? Rgba{p[2],p[2],p[2],p[3]} : p,s);
                float worst = 0, bare = 0;
                for (int k = 0; k < 3; ++k) {
                    const float pc = l.add ? s[k]+want.opacity*want.light[k] : s[k]*(1-want.opacity)+want.opacity*want.light[k];
                    worst = std::max(worst,std::abs(code(pc)-code(got[k])));
                    bare = std::max(bare,std::abs(code(pc)-code(s[k])));
                }
                off.push_back(worst);
                nothing += bare;
            }
        }
        double sum = 0;
        for (const float x : off) sum += x;
        return off.empty() ? 0.f : float(sum/off.size());
    };
    out.mean = 1e9f;
    Look chosen = l;
    for (const bool a : {true,false}) for (const bool b : {true,false}) {
        Look t = l;
        t.tint_picture = a, t.tint_behind = b;
        if ((g.colour || l.ages) && (a || b)) continue;
        const float d = distance(t);
        if (d < out.mean*.999f) out.mean = d, chosen = t;
    }
    l = chosen;
    distance(l);
    out.compared = off.size();
    out.none = off.empty() ? 0.f : float(nothing/off.size());
    if (!off.empty()) {
        const auto place95 = off.begin()+std::ptrdiff_t(off.size()*95/100);
        std::nth_element(off.begin(),place95,off.end());
        out.high = *place95;
    }
    return out;
}

// The sixteen ages of the particles of one emitter, see Look::ages. Of a sheet of pieces ours all have one, that of the middle when they are
// put in order by how much of them is there: each turns and grows in its own way.
inline Fitted fit_life(Graph g, const std::vector<Rgba>& life, float seconds, int columns, int rows, int each) {
    g.life = life, g.seconds = seconds, g.colour.reset();
    std::vector<std::pair<float,std::array<float,4>>> pieces;
    for (int i = 0; i < columns*rows; ++i) {
        g.piece = {float(i%columns)/columns,float(i/columns)/rows,1.f/columns,1.f/rows};
        Measure see(g);
        float there = 0;
        for (const float t : {.15f,.4f,.65f}) for (uint32_t k = 0; k < 200; ++k) {
            const uint32_t at = k*2654435761u;
            see.time = t*seconds;
            there += std::min(see((at&0xffff)/65536.f,(at>>16)/65536.f,g.at_life(t),{.5f,.5f,.5f}).opacity,1.f);
        }
        pieces.push_back({there,g.piece});
    }
    std::sort(pieces.begin(),pieces.end());
    g.piece = pieces[pieces.size()/2].second;
    return fit(g,4*each,4*each,4,0,false,true);
}

} // namespace amr::me::particle
