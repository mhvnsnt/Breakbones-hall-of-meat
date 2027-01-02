// judge.cpp : the PC box check of the level BSP on real leaf hulls, against the same clip on the triangles of our cooks.
#include "bsp_check.h"
#include <array>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <fstream>
#include <map>
#include <random>
#include <string>
#include <vector>
#include <algorithm>
using namespace amr;
struct Model {
    std::string name; std::vector<uint8_t> nodes; std::vector<int32_t> hulls; std::vector<std::array<Vec3,3>> tri; uint32_t outside;
    std::vector<std::array<Vec3,2>> tb; Vec3 low{1e9f,1e9f,1e9f}, high{-1e9f,-1e9f,-1e9f};
    template<class T> T at(int n, int o) const { T v; std::memcpy(&v,&nodes[size_t(n)*64+o],sizeof v); return v; }
};
struct Walk {  // 0x00f0b460
    const Model& m; Vec3 s,e,h; float limit = 2.f; bool found = false; Vec3 normal{}; int leaf = -1;
    void hull(int node) {
        const int at = m.at<int32_t>(node,0x30); if (at < 0) return;
        std::vector<BspPlane> p; int i = at;
        for (; m.hulls[i] != -1 && p.size() < 64; ++i) {
            const uint32_t v = uint32_t(m.hulls[i]); const int n = int(v & 0xbfffffff);
            BspPlane q{{m.at<float>(n,0),m.at<float>(n,4),m.at<float>(n,8)},m.at<float>(n,12)};
            if (v & 0x40000000) q = {{-q.normal.x,-q.normal.y,-q.normal.z},-q.w};
            p.push_back(q);
        }
        float b[6]; std::memcpy(b,&m.hulls[i+1],24);
        const auto a = box_bsp_check({p.data(),uint32_t(p.size()),{b[0],b[1],b[2]},{b[3],b[4],b[5]}},s,e,h,limit);
        if (a.kind == BspAnswer::Entry) { found = true; limit = a.time; normal = a.normal; leaf = at; }
    }
    void go(int parent, int node, bool outside) {
        while (node != -1) {
            const Vec3 n{m.at<float>(node,0),m.at<float>(node,4),m.at<float>(node,8)}; const float w = m.at<float>(node,12);
            const float d0 = n.x*s.x+n.y*s.y+n.z*s.z-w, d1 = n.x*e.x+n.y*e.y+n.z*e.z-w;
            const float r = 1.1f*(std::fabs(n.x*h.x)+std::fabs(n.y*h.y)+std::fabs(n.z*h.z));
            const bool on[2] = {d0 <= r || d1 <= r, d0 >= -r || d1 >= -r};
            const bool csg = m.nodes[size_t(node)*64+54] > 0 && !(m.nodes[size_t(node)*64+55] & 0x21);
            const auto child = [&](int k) { return m.at<int32_t>(node,0x24+4*k); };
            const auto side = [&](int k) { return k ? outside || csg : outside && !csg; };
            const int first = d0 >= d1;
            if (on[first]) go(node,child(first),side(first));
            if (!on[1-first]) return;
            parent = node; outside = side(1-first); node = child(1-first);
        }
        if (!outside && parent >= 0) hull(parent);
    }
};
// Whether the point is in solid (the walk of a ray, 0x00f0af50), and whether a leaf hull is there.
bool solid(const Model& m, Vec3 p, int* hull = nullptr) {
    bool out = m.outside; int node = 0, last = -1;
    while (node != -1) { const float d = m.at<float>(node,0)*p.x+m.at<float>(node,4)*p.y+m.at<float>(node,8)*p.z-m.at<float>(node,12);
        const bool csg = m.nodes[size_t(node)*64+54] > 0 && !(m.nodes[size_t(node)*64+55] & 0x21); const int k = d >= 0;
        out = k ? out || csg : out && !csg; last = node; node = m.at<int32_t>(node,0x24+4*k); }
    if (hull) *hull = out ? -1 : m.at<int32_t>(last,0x30);
    return !out;
}
struct Tri { bool found = false; float time = 2.f; Vec3 normal{}; };
Vec3 sub(Vec3 a, Vec3 b){return {a.x-b.x,a.y-b.y,a.z-b.z};} Vec3 cr(Vec3 a, Vec3 b){return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}
float dt(Vec3 a, Vec3 b){return a.x*b.x+a.y*b.y+a.z*b.z;} Vec3 un(Vec3 a){const float l=std::sqrt(dt(a,a)); return l>1e-12f?Vec3{a.x/l,a.y/l,a.z/l}:Vec3{};}
void triangle(const std::array<Vec3,3>& t, Vec3 s, Vec3 e, Vec3 h, Tri& best) {  // the solid behind one face
    BspClip c{s,e,h}; c.leave = best.time; const Vec3 n = un(cr(sub(t[1],t[0]),sub(t[2],t[0])));
    if (!c.plane({n,dt(n,t[0])})) return;
    Vec3 lo = t[0], hi = t[0]; for (auto& v : t) { lo = {std::min(lo.x,v.x),std::min(lo.y,v.y),std::min(lo.z,v.z)}; hi = {std::max(hi.x,v.x),std::max(hi.y,v.y),std::max(hi.z,v.z)}; }
    // Sides only bound the face. The bounds across its own direction would close the solid behind it.
    const Vec3 ax[3] = {{1,0,0},{0,1,0},{0,0,1}};
    for (int k = 0; k < 3; ++k) { if (std::fabs((&n.x)[k]) > .999f) continue;
        const float f = (&n.x)[k];
        if (f <= 1e-3f && !c.plane({ax[k],(&hi.x)[k]})) return;
        if (f >= -1e-3f && !c.plane({{-ax[k].x,-ax[k].y,-ax[k].z},-(&lo.x)[k]})) return; }
    for (int i = 0; i < 3; ++i) for (auto& a : ax) {
        Vec3 m = un(cr(sub(t[(i+1)%3],t[i]),a)); if (dt(m,m) < .25f) continue;
        if (dt(m,sub(t[(i+2)%3],t[i])) > 0) m = {-m.x,-m.y,-m.z};
        if (dt(m,n) < -1e-3f) continue;  // bounds the far side of the face, which the solid does not end at
        if (!c.plane({m,dt(m,t[i])})) return; }
    if (c.hit()) best = {true,c.enter,c.normal};
}
int main(int argc, char** argv) {
    std::vector<Model> models; std::ifstream f(argv[1],std::ios::binary); char name[64]; uint32_t c[4];
    while (f.read(name,64) && f.read(reinterpret_cast<char*>(c),16)) {
        Model m; m.name = name; m.nodes.resize(c[0]*64u); m.hulls.resize(c[1]); m.tri.resize(c[2]); m.outside = c[3];
        f.read(reinterpret_cast<char*>(m.nodes.data()),c[0]*64); f.read(reinterpret_cast<char*>(m.hulls.data()),c[1]*4); f.read(reinterpret_cast<char*>(m.tri.data()),c[2]*36);
        for (auto& t : m.tri) { Vec3 lo = t[0], hi = t[0]; for (auto& v : t) for (int k=0;k<3;++k) { (&lo.x)[k]=std::min((&lo.x)[k],(&v.x)[k]); (&hi.x)[k]=std::max((&hi.x)[k],(&v.x)[k]); }
            m.tb.push_back({lo,hi}); for (int k=0;k<3;++k) { (&m.low.x)[k]=std::min((&m.low.x)[k],(&lo.x)[k]); (&m.high.x)[k]=std::max((&m.high.x)[k],(&hi.x)[k]); } }
        models.push_back(std::move(m));
    }
    const bool drop = argc > 3;
    for (auto& m : models) { size_t open=0,nohull=0,front=0; std::vector<std::array<Vec3,3>> t2; std::vector<std::array<Vec3,2>> b2;
        for (size_t i=0;i<m.tri.size();++i) { auto& t=m.tri[i]; const Vec3 n=un(cr(sub(t[1],t[0]),sub(t[2],t[0]))), c{(t[0].x+t[1].x+t[2].x)/3,(t[0].y+t[1].y+t[2].y)/3,(t[0].z+t[1].z+t[2].z)/3};
            int h=0; const bool back=solid(m,{c.x-n.x*.1f,c.y-n.y*.1f,c.z-n.z*.1f},&h), fr=solid(m,{c.x+n.x*.1f,c.y+n.y*.1f,c.z+n.z*.1f}); open+=!back; nohull+=back&&h<0; front+=fr;
            if (!drop || (back && h>=0)) { t2.push_back(t); b2.push_back(m.tb[i]); } }
        std::printf("%-20s %5zu triangles, %4zu with nothing solid behind, %3zu in solid without a hull, %4zu with solid in front\n",m.name.c_str(),m.tri.size(),open,nohull,front); m.tri=t2; m.tb=b2; }
    std::vector<Vec3> places; std::ifstream p(argv[2]); Vec3 v; while (p >> v.x >> v.y >> v.z) places.push_back(v);
    std::mt19937 rng(1); std::uniform_real_distribution<float> u(-1,1);
    struct Kind { const char* name; float half; Vec3 (*move)(std::mt19937&); };
    const Kind kinds[] = {{"up 58, crouched box",61,[](std::mt19937&){return Vec3{0,0,58};}},{"up 58, tall box",90,[](std::mt19937&){return Vec3{0,0,58};}},
        {"level, 1 to 25",90,[](std::mt19937& r){std::uniform_real_distribution<float> a(0,6.283f),l(1,25);const float x=a(r),y=l(r);return Vec3{y*std::cos(x),y*std::sin(x),0};}},
        {"down 1 to 60",90,[](std::mt19937& r){std::uniform_real_distribution<float> l(1,60);return Vec3{0,0,-l(r)};}}};
    for (auto& k : kinds) for (float jitter : {0.f,12.f,40.f}) {
        long n=0,hits=0,other=0,late=0,neg=0; int shown=0;
        for (auto& at : places) for (auto& m : models) {
            Vec3 s = at; if (k.half==61.f) s.z -= 29; s = {s.x+jitter*u(rng),s.y+jitter*u(rng),s.z+.5f*jitter*u(rng)}; const Vec3 d = k.move(rng), e{s.x+d.x,s.y+d.y,s.z+d.z}, h{30,30,k.half};
            if (s.x<m.low.x-60||s.y<m.low.y-60||s.z<m.low.z-160||s.x>m.high.x+60||s.y>m.high.y+60||s.z>m.high.z+160) continue;
            Walk w{m,s,e,h}; w.go(-1,0,m.outside); Tri t;
            for (size_t i=0;i<m.tri.size();++i) { auto& b=m.tb[i]; bool in=true; for(int a=0;a<3;++a){const float lo=std::min((&s.x)[a],(&e.x)[a])-(&h.x)[a]-1,hi=std::max((&s.x)[a],(&e.x)[a])+(&h.x)[a]+1; in&=(&b[1].x)[a]>=lo&&(&b[0].x)[a]<=hi;} if(in) triangle(m.tri[i],s,e,h,t); }
            const float len = std::sqrt(dt(d,d)); ++n;
            const float pc = w.found ? box_bsp_time(w.limit,len) : 1.f, us = t.found ? box_bsp_time(t.time,len) : 1.f; hits += pc<1; neg += w.found && w.limit<0;
            if ((pc<1)!=(us<1)) { ++other; if (shown++<3) std::printf("    %s at %.3f %.3f %.3f by %.2f %.2f %.2f: PC %s %.4f n %.2f %.2f %.2f, triangles %.4f n %.2f %.2f %.2f\n",m.name.c_str(),s.x,s.y,s.z,d.x,d.y,d.z,pc<1?"hit":"free",w.limit,w.normal.x,w.normal.y,w.normal.z,t.time,t.normal.x,t.normal.y,t.normal.z); }
            else late += std::fabs(pc-us)*len > .01f;
        }
        std::printf("%-20s jitter %2.0f: %ld checks, PC hits %ld (%ld entered before the move), other answer %ld, other time by >.01 unit %ld\n",k.name,jitter,n,hits,neg,other,late);
    }
    return 0;
}
