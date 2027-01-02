// cases.cpp : boxes near the faces of the real level models, answered by our function. For emu.py, which asks the PC code.
#define main judge_main
#include "judge.cpp"
#undef main
int main(int, char** argv) {
    std::vector<Model> models; std::ifstream f(argv[1],std::ios::binary); char name[64]; uint32_t c[4];
    while (f.read(name,64) && f.read(reinterpret_cast<char*>(c),16)) { Model m; m.name=name; m.nodes.resize(c[0]*64u); m.hulls.resize(c[1]); m.tri.resize(c[2]); m.outside=c[3];
        f.read(reinterpret_cast<char*>(m.nodes.data()),c[0]*64); f.read(reinterpret_cast<char*>(m.hulls.data()),c[1]*4); f.read(reinterpret_cast<char*>(m.tri.data()),c[2]*36); models.push_back(std::move(m)); }
    std::ofstream out(argv[3],std::ios::binary); std::mt19937 rng(uint32_t(atoi(argv[4]))); std::uniform_real_distribution<float> u(-1,1);
    const int count = atoi(argv[2]); long hits=0,neg=0,zero=0;
    for (int i = 0; i < count; ++i) {
        const int mi = int(rng()%models.size()); const Model& m = models[size_t(mi)]; const auto& t = m.tri[rng()%m.tri.size()];
        float a = std::fabs(u(rng)), b = std::fabs(u(rng))*(1-a); Vec3 h{30,30,i%3==0?90.f:i%3==1?61.f:30.f}; if (i%7==0) h={2,2,2}; if (i%11==0) h={48,48,60};
        Vec3 s; for (int k=0;k<3;++k) (&s.x)[k]=(&t[0].x)[k]*(1-a-b)+(&t[1].x)[k]*a+(&t[2].x)[k]*b+1.2f*(&h.x)[k]*u(rng);
        const float l = std::pow(10.f,-1.f+3.f*std::fabs(u(rng))); Vec3 d{u(rng),u(rng),u(rng)}; const int kind=i%5; if(kind==0)d={0,0,1}; if(kind==1)d={0,0,-1}; if(kind==2)d.z=0;
        const float n=std::sqrt(dt(d,d)); Vec3 e{s.x+d.x*l/n,s.y+d.y*l/n,s.z+d.z*l/n};
        Walk w{m,s,e,h}; w.go(-1,0,m.outside); const Vec3 mv=sub(e,s); const float len=std::sqrt(dt(mv,mv));
        float time = w.found ? box_bsp_time(w.limit,len) : 2.f; const int hit = w.found && time != 1.f;
        hits+=hit; neg+=w.found&&w.limit<0; zero+=hit&&time==0;
        out.write(reinterpret_cast<const char*>(&mi),4); out.write(reinterpret_cast<const char*>(&s),12); out.write(reinterpret_cast<const char*>(&e),12); out.write(reinterpret_cast<const char*>(&h),12);
        out.write(reinterpret_cast<const char*>(&hit),4); out.write(reinterpret_cast<const char*>(&time),4); out.write(reinterpret_cast<const char*>(&w.normal),12);
    }
    std::printf("%d cases, %ld hits, %ld at time 0, %ld entered before the move\n",count,hits,zero,neg);
}
