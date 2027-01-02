// ray_cases MODELS COUNT OUT SEED : rays near the faces of the level models, answered by the walk of the tree, for emu.py
#define main judge_main
#include "judge.cpp"
#undef main
struct Ray {  // 0x00f0af50
    const Model& m; Vec3 met{}; int at = -1;
    Vec3 n(int k) const { return {m.at<float>(k,0),m.at<float>(k,4),m.at<float>(k,8)}; }
    bool go(int parent, int node, Vec3 to, Vec3 from, bool outside) {
        while (node != -1) {
            const Vec3 p = n(node); const float w = m.at<float>(node,12);
            const float d0 = ((p.z*from.z+p.x*from.x)+p.y*from.y)-w, d1 = ((p.y*to.y+p.x*to.x)+p.z*to.z)-w;
            const bool divides = m.nodes[size_t(node)*64+54] > 0 && !(m.nodes[size_t(node)*64+55] & 0x21);
            const auto child = [&](int k) { return m.at<int32_t>(node,0x24+4*k); };
            if (d0 > -.001f && d1 > -.001f) { outside = outside || divides; node = child(1); continue; }
            if (d0 < .001f && d1 < .001f) { outside = outside && !divides; node = child(0); continue; }
            const float t = d0/(d1-d0); const Vec3 mid{(from.x-to.x)*t+from.x,(from.y-to.y)*t+from.y,(from.z-to.z)*t+from.z};
            const int side = d0 > 0.f; const bool open[2] = {outside && !divides, outside || divides};
            if (!go(parent,child(side),mid,from,open[side])) return false;
            outside = open[1-side]; parent = node; node = child(1-side); from = mid;
        }
        if (outside) return true;
        met = from; at = parent; return false;
    }
};
int main(int, char** argv) {
    std::vector<Model> models; std::ifstream f(argv[1],std::ios::binary); char name[64]; uint32_t c[4];
    while (f.read(name,64) && f.read(reinterpret_cast<char*>(c),16)) { Model m; m.name=name; m.nodes.resize(c[0]*64u); m.hulls.resize(c[1]); m.tri.resize(c[2]); m.outside=c[3];
        f.read(reinterpret_cast<char*>(m.nodes.data()),c[0]*64); f.read(reinterpret_cast<char*>(m.hulls.data()),c[1]*4); f.read(reinterpret_cast<char*>(m.tri.data()),c[2]*36); models.push_back(std::move(m)); }
    std::ofstream out(argv[3],std::ios::binary); std::mt19937 rng(uint32_t(atoi(argv[4]))); std::uniform_real_distribution<float> u(-1,1);
    const int count = atoi(argv[2]); long hits=0,inside=0; const Vec3 h{};
    for (int i = 0; i < count; ++i) {
        const int mi = int(rng()%models.size()); const Model& m = models[size_t(mi)]; const auto& t = m.tri[rng()%m.tri.size()];
        const float a = std::fabs(u(rng)), b = std::fabs(u(rng))*(1-a), off = i%4==0 ? .01f : i%4==1 ? 5.f : 120.f; Vec3 s;
        for (int k=0;k<3;++k) (&s.x)[k]=(&t[0].x)[k]*(1-a-b)+(&t[1].x)[k]*a+(&t[2].x)[k]*b+off*u(rng);
        const float l = std::pow(10.f,-1.f+4.f*std::fabs(u(rng))); Vec3 d{u(rng),u(rng),u(rng)}; const int kind=i%5; if(kind==0)d={0,0,1}; if(kind==1)d={0,0,-1}; if(kind==2)d.z=0;
        const float n=std::sqrt(dt(d,d)); Vec3 e{s.x+d.x*l/n,s.y+d.y*l/n,s.z+d.z*l/n};
        Ray r{m}; const int hit = !r.go(0,0,e,s,m.outside); float time = 2.f; Vec3 normal{};
        if (hit) { const Vec3 g=sub(e,s), k=sub(r.met,s); const float q=(g.z*g.z+g.y*g.y)+g.x*g.x, raw=((k.z*g.z+k.y*g.y)+k.x*g.x)/q;
            time = std::clamp(float(.5L/std::sqrt((long double)q)*-1+raw),0.f,1.f); normal=r.n(r.at); if (((normal.z*-g.z+normal.y*-g.y)+normal.x*-g.x)<0) normal={-normal.x,-normal.y,-normal.z}; inside+=raw==0; }
        hits+=hit;
        out.write(reinterpret_cast<const char*>(&mi),4); out.write(reinterpret_cast<const char*>(&s),12); out.write(reinterpret_cast<const char*>(&e),12); out.write(reinterpret_cast<const char*>(&h),12);
        out.write(reinterpret_cast<const char*>(&hit),4); out.write(reinterpret_cast<const char*>(&time),4); out.write(reinterpret_cast<const char*>(&normal),12);
    }
    std::printf("%d rays, %ld hits, %ld start in solid\n",count,hits,inside);
}
