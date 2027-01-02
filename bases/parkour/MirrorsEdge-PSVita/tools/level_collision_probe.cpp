// Real-package seeded query parity against the unmodified global BVH algorithm.
#include "core/level_collision.h"
#include "core/scenario.h"
#include "core/streaming.h"
#include <chrono>
#include <cstdio>
#include <cstring>
using namespace amr;
class Host final:public ScenarioHost {
public:
 double now_ms() override {return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();}
 std::unique_ptr<Package> load_package(const std::string& p,bool,std::string* e) override {return Package::load_file(p,Package::Mode::kStream,e);}
 bool file_exists(const std::string& p) override {auto* f=std::fopen(p.c_str(),"rb");if(!f)return false;std::fclose(f);return true;}
 void log(const std::string& s) override {std::puts(s.c_str());}
 void error(const std::string& s) override {std::fprintf(stderr,"%s\n",s.c_str());}
};
int main(int argc,char** argv) {
 if(argc<2)return 2;
 ScenarioOptions opt;opt.package_dir=argv[1];opt.level_collision=true;opt.ticks=1;opt.start="playerstart";
 unsigned queries=20000;
 for(int i=2;i<argc;++i) {
  if(!std::strcmp(argv[i],"--level")&&i+1<argc)opt.levels.push_back(argv[++i]);
  else if(!std::strcmp(argv[i],"--start")&&i+1<argc)opt.start=argv[++i];
  else if(!std::strcmp(argv[i],"--coalesced")&&i+1<argc)opt.coalesced=argv[++i];
  else if(!std::strcmp(argv[i],"--cache")&&i+1<argc)opt.level_collision_cache_dir=argv[++i];
  else if(!std::strcmp(argv[i],"--queries")&&i+1<argc)queries=unsigned(std::stoul(argv[++i]));
  else return 2;
 }
 size_t mismatch=0,hit_mismatch=0,time_mismatch=0,normal_mismatch=0,owner_mismatch=0,triangle_mismatch=0;
 size_t tested=0,type_tested[4]{},type_mismatch[4]{};bool failed=false;
 opt.frames.begin=[&](const ScenarioFrame& f,float*) {
  CollisionGeometry reference;std::string err;
  auto* forest=level_collision_world();
  if(!forest || !reference.build(*f.linker,streaming_instance()->loaded_levels(),&err) || !reference.triangle_count()){failed=true;return false;}
  uint32_t rng=0x6d2b79f5;
  auto random=[&](){rng=rng*1664525u+1013904223u;return rng;};
  auto uniform=[&](){return float(random()>>8)/float(1u<<24);};
  auto vec_equal=[](const Vec3& a,const Vec3& b){return !std::memcmp(&a,&b,sizeof a);};
  for(unsigned i=0;i<queries;++i) {
   Vec3 corners[3];reference.triangle_vertices(random()%reference.triangle_count(),corners);
   Vec3 center{(corners[0].x+corners[1].x+corners[2].x)/3.f,(corners[0].y+corners[1].y+corners[2].y)/3.f,(corners[0].z+corners[1].z+corners[2].z)/3.f};
   Vec3 start{center.x+(uniform()-.5f)*100,center.y+(uniform()-.5f)*100,center.z+uniform()*150};
   Vec3 end{center.x+(uniform()-.5f)*100,center.y+(uniform()-.5f)*100,center.z-uniform()*150};
   Vec3 extent=i%4==0?Vec3{}:Vec3{24.04163f,24.04163f,78};
   CollisionHit a,b;const char* kind="ray";
   if(i%4==3) {
    kind="overlap";reference.point_check(center,extent,&a);forest->point_check(center,extent,&b);
   } else {
    const bool floor=i%4==2;kind=floor?"floor":i%4==1?"sweep":"ray";
    const Object* component=nullptr;
    // Direct-component filters include disabled world collision owners.
    if(i%11==0)component=reference.line_trace(start,end,extent).component;
    a=reference.line_trace(start,end,extent,component,floor?.7f:-2.f,floor || i%7==0);
    b=forest->trace(start,end,extent,component,floor?.7f:-2.f,floor || i%7==0);
   }
   ++tested;++type_tested[i%4];bool different=a.hit!=b.hit;
   if(a.hit!=b.hit)++hit_mismatch;
   if(a.hit && b.hit) {
    if(std::memcmp(&a.time,&b.time,4)){++time_mismatch;different=true;}
    if(!vec_equal(a.normal,b.normal)){++normal_mismatch;different=true;}
    if(!vec_equal(a.location,b.location))different=true;
    if(a.actor!=b.actor || a.component!=b.component || a.source!=b.source){++owner_mismatch;different=true;}
    Vec3 ac[3],bc[3];reference.triangle_vertices(size_t(a.triangle),ac);forest->triangle_vertices(size_t(b.triangle),bc);
    if(std::memcmp(ac,bc,sizeof ac)){++triangle_mismatch;different=true;}
   }
   if(different) {
    if(mismatch<16)std::printf("parity mismatch %u %s hit %d/%d time %.9g/%.9g normal %.9g,%.9g,%.9g / %.9g,%.9g,%.9g actor %s / %s\n",i,kind,a.hit,b.hit,a.time,b.time,a.normal.x,a.normal.y,a.normal.z,b.normal.x,b.normal.y,b.normal.z,a.actor?a.actor->path().c_str():"-",b.actor?b.actor->path().c_str():"-");
    ++mismatch;++type_mismatch[i%4];
   }
  }
  std::printf("query-parity tested %llu mismatches %llu hit %llu time %llu normal %llu owner %llu triangle %llu seed 0x6d2b79f5\n",(unsigned long long)tested,(unsigned long long)mismatch,(unsigned long long)hit_mismatch,(unsigned long long)time_mismatch,(unsigned long long)normal_mismatch,(unsigned long long)owner_mismatch,(unsigned long long)triangle_mismatch);
  const char* kinds[4]={"ray","sweep","floor","overlap"};
  for(int i=0;i<4;++i)std::printf("query-kind %s tested %llu mismatches %llu\n",kinds[i],(unsigned long long)type_tested[i],(unsigned long long)type_mismatch[i]);
  return false;
 };
 Host host;ScenarioStats stats;int code=run_scenario(host,opt,&stats);
 return code?code:failed?2:mismatch?1:0;
}
