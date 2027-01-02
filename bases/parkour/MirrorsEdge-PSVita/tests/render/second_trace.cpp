// Host sink for second_trace.py. Tokens stand for immutable patched programs
// (including blend), textures and stream addresses. No GPU or game data here.
#include "vita/decal.h"
#include "vita/scene_materials.h"
#include "vita/scene_draw_order.h"
#include "vita/render_surfaces.h"
#include "vita/camera.h"
#include <ctime>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <filesystem>
#include <numeric>
#include <stdexcept>
using namespace amr;
using namespace amr::vita;
namespace {
enum { SCE_GXM_CULL_NONE, SCE_GXM_DEPTH_WRITE_DISABLED, SCE_GXM_DEPTH_WRITE_ENABLED,
       SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16 };
using SceGxmTexture = int;
using SceGxmCullMode = int;
enum class GpuScene { Mirror, Small };
struct State {
    const void *vp, *fp, *stream, *indices;
    int texture[2], cull, depth, target, primitive, format;
    unsigned count;
    float vertex[18], fragment[14];
};
struct Sink {
    State state{};
    unsigned calls[7]{};
    bool fail_reserve = false;
    int fail_sampler = -1;
    std::vector<State>* trace = nullptr;
    __attribute__((noinline)) void sceGxmSetVertexProgram(int, const void* p) {
        ++calls[0]; state.vp=p; std::memset(state.vertex,0,sizeof state.vertex);
    }
    __attribute__((noinline)) void sceGxmSetFragmentProgram(int, const void* p) {
        ++calls[1]; state.fp=p; std::memset(state.fragment,0,sizeof state.fragment);
    }
    __attribute__((noinline)) void sceGxmSetCullMode(int,int c) { ++calls[2]; state.cull=c; }
    __attribute__((noinline)) int sceGxmSetVertexStream(int,int,const void* p) {
        ++calls[3]; state.stream=p; return 0;
    }
    __attribute__((noinline)) int sceGxmSetFragmentTexture(int,int i,const int* t) {
        ++calls[4];
        if (fail_sampler == i) { fail_sampler = -1; return -1; }
        state.texture[i]=*t; return 0;
    }
    __attribute__((noinline)) void sceGxmSetFrontDepthWriteEnable(int,int d) { ++calls[5]; state.depth=d; }
    __attribute__((noinline)) int sceGxmReserveVertexDefaultUniformBuffer(int,void** p) {
        if (fail_reserve) { fail_reserve = false; *p = nullptr; return -1; }
        *p=state.vertex; return 0;
    }
    __attribute__((noinline)) int sceGxmSetUniformDataF(void* p,int param,int,int n,const float* f) {
        ++calls[6]; std::memcpy(static_cast<float*>(p)+param,f,n*sizeof(float)); return 0;
    }
    __attribute__((noinline)) void sceGxmDraw(int,int prim,int fmt,const void* ptr,unsigned n) {
        state.indices=ptr; state.count=n; state.primitive=prim; state.format=fmt;
        if (trace) trace->push_back(state);
    }
    bool set_vertex_matrix(const float* m,bool,bool vc,float emission) {
        void* b;
        if (sceGxmReserveVertexDefaultUniformBuffer(0,&b) < 0 || !b) return false;
        sceGxmSetUniformDataF(b,0,0,16,m);
        if (vc) sceGxmSetUniformDataF(b,16,0,1,&emission);
        return true;
    }
    bool active_hsr_=false, hsr_opaque_=true;
    void set_fragment_tint(const float* t,bool masked) {
        sceGxmSetUniformDataF(state.fragment,0,0,4,t);
        const float cutoff=masked?.5f:-1.f;
        if (!active_hsr_) sceGxmSetUniformDataF(state.fragment,12,0,1,&cutoff);
    }
    void set_fragment_tints(const float* t,const float* l,const float* d,bool masked) {
        set_fragment_tint(t,masked);
        sceGxmSetUniformDataF(state.fragment,4,0,4,l);
        sceGxmSetUniformDataF(state.fragment,8,0,4,d);
    }
};
struct Replay : Sink {
    SceneData scene;
    SceneTables tables_;
    struct { const std::vector<SceneDraw>& draws; const uint16_t* indices; } list{scene.draws,nullptr};
    struct { float matrix[16]{}; bool people=true, turned=false; } view;
    struct { unsigned draws,triangles; } p{};
    struct { int second,second_vp,second_fp; } surface_counts_{};
    struct Texture { int gxm; bool srgb; };
    std::vector<Texture> textures_;
    int white_texture_=-1, texture_unit_=0, lm_texture_unit_=1, context_=0, front=2;
    int tokens[64]{};
    const int *vertex_program_vc_=tokens, *vertex_program_lit_=tokens+1, *fragment_decal_=tokens+2;
    struct { const int* fs; } decal_light_[2]{{tokens+3},{tokens+4}};
    struct { const int *vs,*fs; int wvp,gain; } haze_{tokens+5,tokens+6,0,16};
    Camera eye;
    float projection[2][16];
    bool runner_vision_=false, srgb_=false;
    float exposure_=1, vertex_exposure_=1, seconds=0;
    unsigned draw_calls_=0;
    size_t still=0;
    void* vertex_base_=nullptr;
    const uint16_t* index_base_=nullptr;
    std::vector<SceneBindingState> movers;
    std::vector<int> crowd_groups_;
    std::vector<SceneDrawOrder> opaque_order_,masked_order_;
    std::vector<SceneBlendOrder> blended_order_;
    void choose_lit(bool srgb,bool) { srgb_=srgb; }
    const int* material_fragment_program(int family,bool masked,int blend) {
        const bool hsr=hsr_opaque_ && !masked;
        return tokens+10+family*16+hsr*8+(hsr && family==1 && srgb_)*4+blend;
    }
    // Foreign passes deliberately clobber bindings, even between like materials.
    void draw_npcs(const float*,Camera,int kind,bool) {
        state.vp=tokens+50; state.fp=tokens+51; state.stream=nullptr;
        state.texture[0]=state.texture[1]=-9; state.cull=9;
        sceGxmDraw(0,0,0,nullptr,kind);
    }
    void draw_crowd(const float*,int,bool) {}
    bool bind_added_light(const SceneMaterial&,int slot,const float* m,const float* delta,Camera,float) {
        sceGxmSetVertexProgram(0,tokens+7); sceGxmSetFragmentProgram(0,tokens+8);
        state.texture[0]=slot;
        return set_vertex_matrix(delta?delta:m,true,false,0);
    }
#include "tint.inc"
    void before(GpuScene id) {
#include "before.inc"
    }
    void after(GpuScene id) {
#include "after.inc"
    }
    Replay() = default;
    explicit Replay(const char* path) {
        std::string why;
        if (!load_scene_file(path,&scene,&why)) throw std::runtime_error(why);
        float fov;
        if (!(std::ifstream(std::string(path)+".views") >> eye.x >> eye.y >> eye.z >> eye.yaw >> eye.pitch >> fov))
            throw std::runtime_error("missing scene pose");
        eye.yaw*=.01745329252f; eye.pitch*=.01745329252f;
        eye.zfar=1000000;
        for (int i=0;i<2;++i) {
            float aspect=i?960.f/544:480.f/320;
            eye.fov_y=camera_vertical_fov(fov,aspect);
            camera_view_projection(eye,aspect,projection[i]);
        }
        const auto dir=std::filesystem::canonical(path).parent_path();
        vertex_base_=scene.vertices.data(); index_base_=list.indices=scene.indices.data();
        still=scene.draws.size();
        std::vector<int> slots;
        for (size_t i=0;i<scene.textures.size();++i) {
            auto file=dir/scene.textures[i];
            if (!std::filesystem::exists(file)) file=dir.parent_path().parent_path()/"textures"/scene.textures[i];
            char header[8];
            if (!std::ifstream(file,std::ios::binary).read(header,8) || std::memcmp(header,"VTX1",4))
                throw std::runtime_error("missing VTX1 "+file.string());
            slots.push_back(int(i)); textures_.push_back({int(i),bool(header[7]&1)});
        }
        tables_.publish(scene,scene.textures,slots);
        movers.resize(scene.bindings.size());
        for (auto& m:movers) {
            m.delta[0]=m.delta[5]=m.delta[10]=m.delta[15]=1; m.delta[12]=7;
        }
        for (uint32_t i=0;i<still;++i) {
            const auto& d=scene.draws[i];
            const auto [mat,s,l]=tables_.picture(d);
            const auto f=mat?mat->flags:0;
            if (f & (kMaterialTranslucent|kMaterialAdditive|kMaterialModulate)) {
                float c[3]{};
                for (unsigned j=0;j<d.vertex_count;++j) {
                    const auto& v=scene.vertices[d.first_vertex+j];
                    c[0]+=v.x; c[1]+=v.y; c[2]+=v.z;
                }
                float dist=0;
                for (float x:{c[0]/d.vertex_count-eye.x,c[1]/d.vertex_count-eye.y,c[2]/d.vertex_count-eye.z}) dist+=x*x;
                blended_order_.push_back({d.flags&kSceneDecal?INFINITY:dist,i,d.binding_index});
            } else {
                uint64_t key=uint64_t(bool(f&kMaterialVertexLight))<<55 | uint64_t(bool(f&kMaterialTwoSided))<<54 |
                             uint64_t(l+1)<<20 | uint64_t(s+1)<<4;
                (f&kMaterialMasked?masked_order_:opaque_order_).push_back({key,i,d.binding_index});
            }
        }
        sort_world_draws(opaque_order_); sort_world_draws(masked_order_); sort_world_draws(blended_order_);
    }
    void run(bool candidate) {
        for (int target=0;target<2;++target) {
            state={}; state.target=target; state.depth=SCE_GXM_DEPTH_WRITE_ENABLED;
            std::copy_n(projection[target],16,view.matrix);
            view.turned=target; front=target+1;
            auto id=target?GpuScene::Small:GpuScene::Mirror;
            if (candidate) after(id); else before(id);
        }
    }
};
// Fail the first update of an otherwise reusable binding. The next draw
// must retry it, even when the program, samplers and transform are unchanged.
void synthetic() {
    Replay r;
    SceneVertex vertices[3]{};
    uint16_t indices[] = {0, 1, 2};
    r.vertex_base_ = vertices;
    r.index_base_ = r.list.indices = indices;
    r.view.people = false;
    r.view.matrix[0] = r.view.matrix[5] = r.view.matrix[10] = r.view.matrix[15] = 1;
    r.eye.znear = 10;
    r.runner_vision_ = true;
    r.textures_ = {{17, false}, {23, false}};
    r.scene.textures = {"base", "light"};
    r.scene.lightmaps.resize(1);
    r.scene.lightmaps[0].texture_index = 1;
    r.scene.materials.resize(3);
    for (auto& m : r.scene.materials) m.texture_index = 0;
    r.scene.materials[1].flags = kMaterialVertexLight | kMaterialRunnerVision;
    r.scene.materials[2].flags = r.scene.materials[1].flags | (75u << 24);
    r.tables_.publish(r.scene, r.scene.textures, {0, 1});
    for (int material : {0, 0, 1, 2, 2, 2}) {
        SceneDraw d;
        d.index_count = d.vertex_count = 3;
        d.material_index = material;
        d.lightmap_index = 0;
        r.opaque_order_.push_back({0, uint32_t(r.scene.draws.size()), -1});
        r.scene.draws.push_back(d);
    }
    r.scene.draws[4].flags = kSceneDecal;
    r.still = r.scene.draws.size();
    std::vector<State> trace;
    r.trace = &trace;
    for (int failure : {-1, 0, 1}) {
        trace.clear();
        r.state = {};
        r.fail_reserve = failure < 0;
        r.fail_sampler = failure;
        r.after(GpuScene::Mirror);
        if (trace.size() != 6 || r.fail_reserve || r.fail_sampler != -1)
            throw std::runtime_error("fault not exercised");
        if (trace[0].vertex[0] != (failure < 0 ? 0.f : 1.f) || trace[1].vertex[0] != 1.f)
            throw std::runtime_error("vertex reservation retry");
        for (int i : {0, 1}) {
            const int expected = r.textures_[i].gxm;
            if (trace[0].texture[i] != (failure == i ? 0 : expected) || trace[1].texture[i] != expected)
                throw std::runtime_error(i ? "lightmap retry" : "diffuse retry");
        }
        if (trace[2].vertex[16] != 0 || trace[3].vertex[16] != .75f)
            throw std::runtime_error("emission change");
        float pulled[16];
        pull_decal(r.view.matrix, r.eye.znear, pulled);
        if (std::memcmp(trace[4].vertex, pulled, sizeof pulled) ||
            std::memcmp(trace[5].vertex, r.view.matrix, sizeof pulled))
            throw std::runtime_error("decal and static matrix");
    }
    std::puts("PASS reservation, diffuse, lightmap, emission, decal");
}

void test(const char* path) {
    Replay r(path);
    std::vector<State> reference,actual;
    unsigned totals[2]{};
    for (int b=0;b<2;++b) {
        r.trace=b?&actual:&reference;
        std::fill_n(r.calls,7,0);
        r.run(b);
        totals[b]=std::accumulate(r.calls,r.calls+7,0u);
        std::printf("%c draws=%zu calls=%u vp fp cull stream texture depth uniform",'A'+b,r.trace->size(),totals[b]);
        for (auto n:r.calls) std::printf(" %u",n);
        std::puts("");
    }
    if (reference.empty() || reference.size()!=actual.size()) throw std::runtime_error("draw count");
    for (size_t i=0;i<actual.size();++i)
        if (std::memcmp(&actual[i],&reference[i],sizeof(State))) throw std::runtime_error("state at draw "+std::to_string(i));
    if (totals[1]>=totals[0]) throw std::runtime_error("no elision");
    r.hsr_opaque_=false;
    r.view.people=false;
    r.lm_texture_unit_=0;
    reference.clear(); actual.clear();
    r.trace=&reference; r.run(false);
    r.trace=&actual; r.run(true);
    if (reference.size()!=actual.size() || std::memcmp(reference.data(),actual.data(),actual.size()*sizeof(State)))
        throw std::runtime_error("shared sampler or legacy pass");
    r.trace=nullptr;
    r.hsr_opaque_=true;
    r.view.people=true;
    r.lm_texture_unit_=1;
    // This executable has a single thread. Exclude time descheduled by the OS.
    for (int trial=0;trial<12;++trial) {
        for (int b:{0,1,1,0}) {
            auto start=std::clock();
            for (int i=0;i<12;++i) r.run(b);
            double us=1e6*double(std::clock()-start)/CLOCKS_PER_SEC/12;
            std::printf("%c %.3f ",'A'+b,us);
        }
        std::puts("");
    }
}
}
int main(int argc,char** argv) try {
    synthetic();
    for (int i=1;i<argc;++i) test(argv[i]);
} catch (const std::exception& e) { std::fprintf(stderr,"%s\n",e.what()); return 1; }
