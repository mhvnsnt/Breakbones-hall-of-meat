// Host-only streaming lifetime proof. View points are streamwalk/--stream-view
// coordinates, held for --hold ticks each; this does not claim a physical walk.
#include <chrono>
#include <cstdio>
#include <cstring>
#include <vector>
#ifdef __APPLE__
#include <malloc/malloc.h>
#endif
#include "core/scenario.h"
#include "core/streaming.h"
#include "core/world.h"
#include "core/kismet.h"
#include "core/movement.h"
using namespace amr;
class Host : public ScenarioHost {
public:
    double now_ms() override {
        return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    std::unique_ptr<Package> load_package(const std::string& p, bool, std::string* e) override {
        return Package::load_file(p, Package::Mode::kStream, e);
    }
    bool file_exists(const std::string& p) override {
        auto* f = std::fopen(p.c_str(), "rb"); if (!f) return false; std::fclose(f); return true;
    }
    void log(const std::string& s) override { std::puts(s.c_str()); }
    void error(const std::string& s) override { std::fprintf(stderr,"%s\n",s.c_str()); }
    HeapSample heap() override {
        HeapSample h;
#ifdef __APPLE__
        malloc_statistics_t s{}; malloc_zone_statistics(nullptr,&s); h.valid=true; h.used=s.size_in_use;
#endif
        return h;
    }
};
int main(int argc, char** argv) {
    if (argc < 6) { std::fprintf(stderr,"usage: %s DIR --level P --view X,Y,Z [--view ...] [--hold N] [--release NAME] [--coalesced FILE]\n",argv[0]); return 2; }
    ScenarioOptions opt; opt.package_dir=argv[1]; opt.start="playerstart"; opt.release_packages=true;
    std::vector<Vec3> points; std::vector<std::string> release; int hold=120;
    for(int i=2;i<argc;++i) {
        if (!std::strcmp(argv[i],"--level") && i+1<argc) opt.levels.push_back(argv[++i]);
        else if (!std::strcmp(argv[i],"--keep-packages")) opt.release_packages=false;
        else if (!std::strcmp(argv[i],"--begin-route") && i+1<argc) opt.begin_route=argv[++i];
        else if (!std::strcmp(argv[i],"--async-load")) opt.async_load=1;
        else if (!std::strcmp(argv[i],"--async-load2")) opt.async_load=2;
        else if (!std::strcmp(argv[i],"--level-collision-cache") && i+1<argc) {opt.level_collision=true;opt.level_collision_cache_dir=argv[++i];}
        else if (!std::strcmp(argv[i],"--cook-level-collision") && i+1<argc) {opt.level_collision=true;opt.level_collision_cook_dir=argv[++i];}
        else if (!std::strcmp(argv[i],"--coalesced") && i+1<argc) opt.coalesced=argv[++i];
        else if (!std::strcmp(argv[i],"--release") && i+1<argc) release.push_back(argv[++i]);
        else if (!std::strcmp(argv[i],"--hold") && i+1<argc) hold=std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i],"--view") && i+1<argc) {
            Vec3 p{}; if(std::sscanf(argv[++i],"%f,%f,%f",&p.x,&p.y,&p.z)!=3) return 2; points.push_back(p);
        } else return 2;
    }
    if(points.empty() || opt.levels.empty() || hold<2) return 2;
    opt.have_stream_view=true; opt.stream_view=points.front(); opt.ticks=int(points.size())*hold;
    Host host; bool bad=false;
    opt.frames.begin=[&](const ScenarioFrame& f,float*) {
        auto* s=streaming_instance(); s->set_view_location(points[size_t(f.frame/hold)]);
        if(f.frame==0) for(const auto& name:release) s->release_request(name);
        return true;
    };
    opt.frames.end=[&](const ScenarioFrame& f,double) {
        if((f.frame+1)%hold) return true;
        auto* s=streaming_instance(); auto m=f.linker->memory_report();
        size_t resident=0,wanted=0;
        for(const auto& l:s->state().levels()) {
            if(s->state().wants_loaded(l.name)) ++wanted;
            if(s->level_loaded(l.name)) ++resident;
            if(s->level_loaded(l.name)!=s->state().wants_loaded(l.name) && !l.failed) bad=true;
        }
        // Every Kismet native owner and actor must still belong to this linker.
        for(Object* a:f.world->actors()) if(a && a->package && f.linker->object(a->id)!=a) bad=true;
        const auto* k=f.world->kismet();
        const auto* c=collision_world();
        std::printf("unload-step %d view %.3f,%.3f,%.3f wanted %zu resident %zu heap %llu accounted %llu objects %zu triangles %llu sequences %zu errors %zu\n",
            f.frame/hold,points[f.frame/hold].x,points[f.frame/hold].y,points[f.frame/hold].z,wanted,resident,
            host.heap().used,(unsigned long long)m.accounted()+(c?c->stats().bytes:0),m.object_count,
            (unsigned long long)(c?c->stats().triangles:0),k?k->sequences().size():0,f.world->event_errors().size());
        if(!f.world->event_errors().empty()) bad=true;
        return true;
    };
    ScenarioStats stats; const int code=run_scenario(host,opt,&stats);
    std::printf("unload-proof %s\n", code==0 && !bad?"PASS":"FAIL");
    return code?code:bad?1:0;
}
