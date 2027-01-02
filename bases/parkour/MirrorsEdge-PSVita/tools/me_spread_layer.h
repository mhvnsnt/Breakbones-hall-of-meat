#pragma once
// The renderer shows one picture on one UV, times the light of the surface. A PC material may have two: a pattern
// that repeats (floor tiles, bricks) times something spread once over the surface (which tiles are yellow, dirt,
// shade). One image of the whole surface holds neither of them well: on a bridge of 5,000 units a texel is 40 units.
// So keep the pattern as the picture, on its own UV, and multiply the light chart of the surface by the rest.
// This works where the colour is close to a product. fit() says how close.
#include <memory>

#include "me_diffuse_material.h"
#include "me_lightmaps.h"

namespace amr::me::graph {

struct Spread {
    Program pattern;        // what repeats, with the rest as it is at the brightest place
    Stain stain;            // the rest, over the light chart of the surface. Without `paint`, there is none
    float error = 0;        // RMS of what the product misses, as a share of the RMS of the colour
};

// The chart is filtered and the mask of the tiles is not: so many texels for each of its own keep the edge narrow.
constexpr int kSharp = 4;

// `p` with every layer that `fixed` names held at the value it has in `reg`.
inline Program hold(const Program& p, const std::vector<Vec>& reg, const std::vector<char>& fixed) {
    Program q = p;
    q.code.clear();
    for (size_t i=0;i<p.code.size();++i)
        q.emit(fixed[i] ? Node{Op::Constant,0,0,0,reg[i],p.code[i].width} : p.code[i]);
    for (int i=int(q.textures.size());i-- > 0;) {
        if (std::any_of(q.code.begin(),q.code.end(),[&](const Node& n) { return n.op == Op::Sample && n.b == i; })) continue;
        q.textures.erase(q.textures.begin()+i);
        for (auto& n : q.code) if (n.op == Op::Sample && n.b > i) --n.b;
    }
    return q;
}

// `load` gives a texture at its full size: the spread layers cost texels of the chart, not their own.
template<class Load>
std::optional<Spread> spread(Program p, Load load, const RenderMesh& mesh, unsigned first, unsigned count) {
    const int channels = mesh.num_tex_coords, lit = mesh.lightmap_channel;
    if (!p.complete() || p.color < 0 || p.alpha >= 0 || p.glow >= 0 || p.fades || p.film || lit < 0 || lit >= std::min(channels,4)) return {};
    const unsigned used = streams(p,channels);
    const bool vertex = used & vertex_input;
    if ((used & view_input) || !(used & (used-1)) || (vertex && mesh.vertex_colors.size() != mesh.vertices.size())) return {};
    const int keep = detail_channel(p,mesh,first,count,channels);
    if (keep < 0) return {};

    std::vector<char> fixed(p.code.size());
    for (size_t i=0;i<p.code.size();++i) {
        const auto& n = p.code[i];
        if (n.op == Op::Vertex) fixed[i] = 1;
        else if (n.op == Op::Coord) fixed[i] = stream(n.a,channels) != keep;
        else if (n.op == Op::Sample) fixed[i] = !(p.code[n.a].streams & (1u<<keep)) && (p.code[n.a].streams & 15);
    }
    struct State {
        Program p;
        std::vector<ads::Plane> images;
        RenderMesh mesh;
        unsigned first, count;
        int lit, keep, channels;
        bool vertex;
        std::vector<UV> places;   // of the pattern, where the product is fitted
        std::vector<Vec> shown;   // the pattern there
        size_t few = 0;           // that many of them are enough to paint, the brightest
        Vec at(Streams uv, const Vec& colour, const UV& place, std::vector<Vec>& reg, const Program* other = nullptr) const {
            for (int k=0;k<4;++k) if (stream(k,channels) == keep) uv[k]=place;
            const auto& q = other ? *other : p;
            if (!q.evaluate(uv,images,reg,-1,colour)) return scalar(NAN);
            return reg[q.color];
        }
        Vec rest(const Streams& uv, const Vec& colour, std::vector<Vec>& reg, size_t used) const {
            Vec sum{}, square{};
            for (size_t i=0;i<used;++i) {
                const auto c = at(uv,colour,places[i],reg);
                for (int k=0;k<3;++k) sum[k]+=std::max(0.f,c[k])*shown[i][k], square[k]+=shown[i][k]*shown[i][k];
            }
            for (int k=0;k<3;++k) sum[k]=square[k] > 0 ? sum[k]/square[k] : 0;
            return sum;
        }
    };
    auto s = std::make_shared<State>();
    s->mesh=mesh; s->first=first; s->count=count; s->lit=lit; s->keep=keep; s->channels=channels; s->vertex=vertex;
    for (auto* t : p.textures) s->images.emplace_back(load(t));

    // The texels of each spread picture for one unit of the light UV, on the middle triangle of the surface. One that
    // needs more than a page repeats too: it keeps its mean, and the pattern of the other UV is what shows.
    const Program whole = p;
    std::array<float,2> density{};
    for (size_t i=0;i<p.code.size();++i) {
        const auto& n=p.code[i];
        if (n.op != Op::Sample || !fixed[i]) continue;
        const auto l=lines(p,n.a);
        if (!l) continue;
        const auto& image=s->images.at(n.b);
        std::array<std::vector<std::pair<float,float>>,2> rates;  // rate and area
        for (unsigned j=first;j+2<first+count;j+=3) {
            const auto a=vertex_uv(mesh,mesh.indices[j]), b=vertex_uv(mesh,mesh.indices[j+1]), c=vertex_uv(mesh,mesh.indices[j+2]);
            const float dx=b[lit][0]-a[lit][0], dy=b[lit][1]-a[lit][1], ex=c[lit][0]-a[lit][0], ey=c[lit][1]-a[lit][1], det=dx*ey-dy*ex;
            if (std::abs(det) < 1e-12f) continue;
            float step[2]={};
            for (int k=0;k<2;++k) {
                const auto& line=(*l)[k];
                if (line.channel < 0) continue;
                const int ch=stream(line.channel,channels);
                const float f=line.u*(b[ch][0]-a[ch][0])+line.v*(b[ch][1]-a[ch][1]), g=line.u*(c[ch][0]-a[ch][0])+line.v*(c[ch][1]-a[ch][1]);
                const float size=float(k ? image.h : image.w);
                step[0]=std::hypot(step[0],size*(f*ey-g*dy)/det);
                step[1]=std::hypot(step[1],size*(g*dx-f*ex)/det);
            }
            for (int d=0;d<2;++d) rates[d].push_back({step[d],std::abs(det)});
        }
        float middle[2]={};
        for (int d=0;d<2;++d) {
            auto& r=rates[d];
            std::sort(r.begin(),r.end());
            float half=0, sum=0;
            for (const auto& [rate,area] : r) half+=area/2;
            for (const auto& [rate,area] : r) if ((sum+=area) >= half) { middle[d]=rate; break; }
        }
        if (std::max(middle[0],middle[1]) > 1024) {
            std::array<double,4> sum{};
            for (int y=0;y<image.h;++y) for (int x=0;x<image.w;++x) for (int k=0;k<4;++k) sum[k]+=image.at(x,y,k);
            Vec mean;
            for (int k=0;k<4;++k) mean[k]=float(sum[k]/image.w/image.h);
            p.code[i]={Op::Constant,0,0,0,mean,4};
            continue;
        }
        for (int d=0;d<2;++d) density[d]=std::max(density[d],middle[d]*(n.nearest ? kSharp : 1));
    }
    s->p=p;

    constexpr int side = 64;
    std::vector<Vec> colours;
    const auto table = chart(mesh,first,count,lit,side,side,vertex ? &colours : nullptr);
    if (table.empty()) return {};
    const auto colour = [&](size_t i) { return vertex ? colours[i] : scalar(1); };
    // Places all over the surface, the same in every run.
    std::vector<size_t> some;
    for (size_t i=0;i<96;++i) some.push_back(i*2654435761u % table.size());
    for (size_t i=0;i<48;++i) {
        const float u=(i+.5f)/48, v=std::fmod(i*.61803399f+.5f,1.f);
        const auto& uv = table[some[i]][keep];
        s->places.push_back({uv[0]+u,uv[1]+v});
    }
    std::vector<Vec> reg;
    float most=-1;
    size_t bright=0;
    for (size_t i : some) {
        float sum=0;
        for (size_t j=0;j<s->places.size();j+=4) {
            const auto c=s->at(table[i],colour(i),s->places[j],reg);
            if (!std::isfinite(c[0]+c[1]+c[2])) return {};
            sum+=std::max(0.f,std::min({c[0],c[1],c[2]}))+.1f*(c[0]+c[1]+c[2]);
        }
        if (sum > most) { most=sum; bright=i; }
    }
    for (const auto& place : s->places) {
        const auto c=s->at(table[bright],colour(bright),place,reg);
        s->shown.push_back(c);
    }
    {
        std::vector<size_t> order(s->places.size());
        for (size_t i=0;i<order.size();++i) order[i]=i;
        const auto sum=[&](size_t i) { return s->shown[i][0]+s->shown[i][1]+s->shown[i][2]; };
        std::stable_sort(order.begin(),order.end(),[&](size_t a, size_t b) { return sum(a) > sum(b); });
        const auto places=s->places;
        const auto shown=s->shown;
        for (size_t i=0;i<order.size();++i) s->places[i]=places[order[i]], s->shown[i]=shown[order[i]];
        s->few=6;
    }
    Spread out;
    std::copy(density.begin(),density.end(),out.stain.density);
    s->at(table[bright],colour(bright),s->places[0],reg);
    out.pattern=hold(p,reg,fixed);
    if (streams(out.pattern,channels) != 1u<<keep) return {};
    double missed=0, all=0;
    for (size_t i : some) {
        const auto rest=s->rest(table[i],colour(i),reg,s->few);
        for (size_t j=0;j<s->places.size();j+=3) {
            const auto c=s->at(table[i],colour(i),s->places[j],reg,&whole);
            for (int k=0;k<3;++k) {
                missed+=std::pow(c[k]-rest[k]*s->shown[j][k],2);
                all+=c[k]*c[k];
            }
        }
    }
    out.error=all > 0 ? float(std::sqrt(missed/all)) : 0;

    // Nothing is left to paint when the rest is one everywhere: the usual chart does.
    float most_off=0;
    for (size_t i : some) {
        const auto rest=s->rest(table[i],colour(i),reg,s->few);
        for (int k=0;k<3;++k) if (s->shown[0][k] > 0) most_off=std::max(most_off,std::abs(rest[k]-1));
    }
    if (most_off < .01f) return out;
    out.stain.paint=[s](int w, int h, UV origin, UV size) {
        std::vector<Vec> colours;
        auto table=chart(s->mesh,s->first,s->count,s->lit,w,h,s->vertex ? &colours : nullptr,origin,size,true);
        // A piece so thin that no texel has its middle on it: the middle of its nearest triangle.
        if (table.empty()) {
            float least=INFINITY;
            table.resize(1);
            colours.resize(1);
            for (unsigned j=s->first;j+2<s->first+s->count;j+=3) {
                Streams middle{};
                Vec colour{};
                for (int c=0;c<3;++c) {
                    const auto id=s->mesh.indices[j+c];
                    const auto uv=vertex_uv(s->mesh,id);
                    for (int k=0;k<4;++k) for (int d=0;d<2;++d) middle[k][d]+=uv[k][d]/3;
                    if (s->vertex) for (int k=0;k<4;++k) colour[k]+=float((s->mesh.vertex_colors[id]>>(k==3 ? 24 : 16-8*k))&255)/765;
                }
                const float far=std::hypot(middle[s->lit][0]-origin[0]-size[0]/2,middle[s->lit][1]-origin[1]-size[1]/2);
                if (far < least) least=far, table[0]=middle, colours[0]=colour;
            }
            table.assign(size_t(w)*h,table[0]);
            colours.assign(size_t(w)*h,colours[0]);
        }
        std::vector<std::array<float,3>> out;
        std::vector<Vec> reg;
        for (size_t i=0;i<table.size();++i) {
            const auto c=s->rest(table[i],s->vertex ? colours[i] : scalar(1),reg,s->few);
            out.push_back({c[0],c[1],c[2]});
        }
        return out;
    };
    return out;
}

// How far a baked image is from its material, all over the surface: the mean difference of the encoded colours.
// `linear` is what bake() gives, `stain` the rest that multiplies the light, if there is one.
template<class Load>
float distance(const Program& p, Load load, const RenderMesh& mesh, unsigned first, unsigned count, const Result& image,
               const std::vector<float>& linear, const Stain* stain = nullptr) {
    constexpr int side = 128;
    const int channels = mesh.num_tex_coords;
    const bool vertex = streams(p,channels) & vertex_input;
    std::vector<Vec> colours;
    const auto table = chart(mesh,first,count,mesh.lightmap_channel,side,side,vertex ? &colours : nullptr);
    if (table.empty() || !image.valid) return INFINITY;
    std::vector<ads::Plane> planes;
    for (auto* t : p.textures) planes.emplace_back(load(t));
    std::vector<std::array<float,3>> rest;
    if (stain && stain->paint) rest = stain->paint(side,side,UV{0,0},UV{1,1});
    const int w = image.image.mips.empty() ? 0 : image.image.mips[0].width, h = w ? image.image.mips[0].height : 0;
    std::vector<Vec> reg;
    double sum = 0;
    for (size_t i=0;i<table.size();++i) {
        if (!p.evaluate(table[i],planes,reg,-1,vertex ? colours[i] : scalar(1))) return INFINITY;
        const auto& uv = table[i][stream(image.uv.channel,channels)];
        const float x=uv[0]*image.uv.u*w-.5f, y=uv[1]*image.uv.v*h-.5f, fx=x-std::floor(x), fy=y-std::floor(y);
        for (int k=0;k<3;++k) {
            float shown = image.solid[k];
            if (w) {
                const auto texel = [&](int dx, int dy) {
                    const auto wrap = [](float at, int size) { return int(at-std::floor(at/size)*size) % size; };
                    return linear[(size_t(wrap(std::floor(y)+dy,h))*w+wrap(std::floor(x)+dx,w))*3+k];
                };
                shown = (texel(0,0)*(1-fx)+texel(1,0)*fx)*(1-fy)+(texel(0,1)*(1-fx)+texel(1,1)*fx)*fy;
            }
            if (!rest.empty()) shown *= rest[i][k];
            const auto code = [](float v) { return std::pow(std::max(v,0.f),1/2.2f); };
            sum += std::abs(code(shown)-code(reg[p.color][k]));
        }
    }
    return float(sum/(3*table.size()));
}

}  // namespace amr::me::graph
