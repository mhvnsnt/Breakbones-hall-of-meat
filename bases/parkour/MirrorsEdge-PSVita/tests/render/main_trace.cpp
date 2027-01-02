// Host replay of the main world pass. Pointers identify immutable patched
// programs, textures and geometry shared by both runs in the same process.
#include "me_path_view.h"
#include <array>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <numeric>
#include <sstream>
#define ME_VITA 1
#define private public
#include "vita/render.h"
#undef private

using namespace amr;
using namespace amr::vita;
namespace {
void require(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

struct Draw {
    const SceGxmVertexProgram* vp;
    const SceGxmFragmentProgram* fp;
    const void* stream[2];
    const void* indices;
    const SceGxmTexture* textures[5];
    unsigned water_slots[5];
    unsigned count, primitive, format, depth, sides, cull;
    uint32_t vertex[48], fragment[48];
};
Draw state;
int failure;
bool failed;
std::vector<Draw>* trace;
enum Call { Program, Texture, Stream, Raster, Reserve, Uniform, DrawCall, Count };
std::array<unsigned, Count> calls;
template<class T> T* token(uintptr_t n) { return reinterpret_cast<T*>(n); }
const SceGxmProgramParameter* field(unsigned offset) { return token<SceGxmProgramParameter>(offset+1); }
}
#define SINK __attribute__((noinline))
SINK void sceGxmSetVertexProgram(SceGxmContext*, const SceGxmVertexProgram* p) { ++calls[Program]; state.vp=p; }
SINK void sceGxmSetFragmentProgram(SceGxmContext*, const SceGxmFragmentProgram* p) { ++calls[Program]; state.fp=p; }
SINK int sceGxmSetVertexStream(SceGxmContext*, unsigned i, const void* p) { ++calls[Stream]; state.stream[i]=p; return 0; }
// Water binds a temporary copy. Its address can be reused for all five
// images, so record the source slot and check the requested decode.
static const SceGxmTexture* pending_water;
SINK int sceGxmTextureSetGammaMode(SceGxmTexture* p, SceGxmTextureGammaMode mode) {
    require(p && p->data_addr && mode==SCE_GXM_TEXTURE_GAMMA_BGR && !pending_water, "water gamma");
    pending_water=p;
    return 0;
}
SINK int sceGxmSetFragmentTexture(SceGxmContext*, unsigned i, const SceGxmTexture* p) {
    ++calls[Texture];
    if (pending_water) require(p==pending_water, "water descriptor");
    state.water_slots[i]=pending_water ? p->data_addr : 0;
    state.textures[i]=pending_water ? nullptr : p;
    pending_water=nullptr;
    return 0;
}
SINK void sceGxmSetCullMode(SceGxmContext*, SceGxmCullMode v) { ++calls[Raster]; state.cull=v; }
SINK void sceGxmSetTwoSidedEnable(SceGxmContext*, SceGxmTwoSidedMode v) { ++calls[Raster]; state.sides=v; }
SINK void sceGxmSetFrontDepthWriteEnable(SceGxmContext*, SceGxmDepthWriteMode v) { ++calls[Raster]; state.depth=v; }
SINK int sceGxmReserveVertexDefaultUniformBuffer(SceGxmContext*, void** p) {
    ++calls[Reserve];
    if (failure==1 && !failed) { failed=true; return -1; }
    // A fresh reservation must not inherit the previous draw's uniforms.
    std::memset(state.vertex, 0xa5, sizeof state.vertex);
    *p=state.vertex; return 0;
}
SINK int sceGxmReserveFragmentDefaultUniformBuffer(SceGxmContext*, void** p) {
    ++calls[Reserve];
    std::memset(state.fragment, 0x5a, sizeof state.fragment);
    *p=state.fragment; return 0;
}
SINK int sceGxmSetUniformDataF(void* p, const SceGxmProgramParameter* param, unsigned offset, unsigned n, const float* f) {
    ++calls[Uniform];
    size_t i = uintptr_t(param)-1+offset;
    if (!param || i+n>48) throw std::runtime_error("invalid uniform");
    if (p==state.vertex && !failed && ((failure==2 && n==16) || (failure==3 && n==1))) {
        failed=true;
        return -1;
    }
    std::memcpy(static_cast<uint32_t*>(p)+i, f, n*sizeof(float));
    return 0;
}
SINK int sceGxmDraw(SceGxmContext*, SceGxmPrimitiveType prim, SceGxmIndexFormat fmt, const void* first, unsigned count) {
    ++calls[DrawCall];
    state.indices=first; state.count=count; state.primitive=prim; state.format=fmt;
    if (trace) trace->push_back(state);
    return 0;
}
#undef SINK
namespace amr::vita {
#include "methods.inc"
void Renderer::shutdown() {}
void MeScreenFilms::shutdown() {}
void MeLoadingFilm::stop() {}
levels::Resident::~Resident() = default;
levels::Pools::~Pools() = default;
}

namespace {
struct Replay : Renderer {
#include "base_vertex.inc"
    Camera camera;
    unsigned mirror_attempts=0;
    float wvp[16];
    bool audit_white_diffuse=false, audit_no_lightmap=false;
    static constexpr int kVertexStride=sizeof(SceneVertex);
    static constexpr bool consider=false, looks=false, scaled=false, zone_lod=true;
    static constexpr uint64_t t_draw0=1000000;
    const unsigned char* keep=nullptr;
    const particles::VisualFrame* particle_frame=nullptr;
    // No external passes, particle frames, planar targets or gameplay lamps.
    void draw_mirror(const std::vector<SceneDraw>&, const float*, unsigned, unsigned) {}
    void draw_marks(const float*, float) {}
    void draw_body_shadows(const float*, const Camera&) { throw std::runtime_error("body shadow"); }
    bool bind_mirror(MirrorState&, const MirrorLook&, bool, bool, const float*, const Camera&,
                     const float*, bool, const SceGxmTexture*) { ++mirror_attempts; return false; }
    void begin_world(bool) {}
    int lamp_for(size_t i, uint32_t) { return int(i%127); }
    static void* sceGxmTextureGetData(const SceGxmTexture*) { throw std::runtime_error("trail"); }
    static uint64_t sceKernelGetProcessTimeWide() { return 0; }
    void run(bool candidate, std::clock_t* stamps=nullptr) {
        const auto& scene_draws=scene_draws_;
        const auto& draw_centers=draw_centroid_;
        state={}; calls={}; stats_={}; draw_calls_=0;
        failed=false; mirror_attempts=0; mirror_.surfaces.rows.clear();
        if (candidate) {
#include "after.inc"
        } else {
#include "before.inc"
        }
    }
    void programs() {
        int next=0;
        auto vp=[&]{ return token<SceGxmVertexProgram>(++next); };
        auto fp=[&]{ return token<SceGxmFragmentProgram>(++next); };
        vertex_program_=vp(); vertex_program_vc_=vp(); vertex_program_lit_=vp();
        fragment_decal_=fp();
        screen_.fs=fp(); screen_.tint=field(0); screen_.second=1;
        fragment_opaque_=fp(); fragment_blend_=fp(); fragment_additive_=fp(); fragment_modulate_=fp();
        fragment_lit_opaque_=fp(); fragment_lit_blend_=fp(); fragment_lit_additive_=fp(); fragment_lit_modulate_=fp();
        for (auto& d:decal_light_) d.fs=fp();
        for (auto* h:{&hsr_[0],&hsr_[1],&half_[0],&half_[1]}) {
            for (auto& p:h->patched) p=fp();
            h->tint=field(0); h->direction=field(8);
        }
        hsr_[1].lm=field(4);
        wvp_param_=lit_wvp_param_=vc_wvp_param_=field(0); vc_emission_param_=field(16);
        tint_param_=lit_tint_param_=field(0); lm_tint_param_=field(4); dir_tint_param_=field(8);
        alpha_param_=lit_alpha_param_=field(12);
        haze_.vs=vp(); haze_.fs=fp(); haze_.wvp=field(0); haze_.gain=field(16);
        for (auto& a:added_) {
            a.vs=vp(); a.fs=fp(); a.in[0][0]=field(0);
            for (unsigned i=1;i<LightShaders::kConstants;++i) a.in[1][i]=field(4*i);
        }
        for (auto& m:motion_) {
            m.vs=vp(); m.matrix=field(0); m.u=field(16); m.v=field(20); m.emission=field(24);
        }
        emission_.vs=vp(); emission_.base_vs=vp(); emission_.fs=fp();
        emission_.wvp=field(0); emission_.control=field(0); emission_.gain=field(4);
        for (int i=0;i<3;++i) emission_.sampler[i]=i;
        water_.vs=vp(); water_.fs[0]=fp(); water_.matrix=field(0); water_.eye=field(16);
        water_.opacity[0]=field(0); water_.color=field(4);
        for (int i=0;i<5;++i) water_.unit[0][i]=i;
        for (int i=0;i<6;++i) water_.pan[i]=field(20+4*i);
        for (auto& v:lamp_.vertex) {
            v.vs=vp(); v.wvp=field(0); v.place=field(16); v.emission=field(20);
        }
        for (auto& f:lamp_.fragment) {
            f.fs=fp(); f.tint=field(0); f.direction=field(4); f.colour=field(8); f.cone=field(12);
        }
        moving_surfaces=true; npc_draw_=false; hsr_opaque_=half_ready_=true;
    }
};

template<class T> void compare(const std::vector<T>& a, const std::vector<T>& b, const char* name) {
    require(a.size()==b.size(), std::string(name)+" count");
    for (size_t i=0;i<a.size();++i)
        if (std::memcmp(&a[i],&b[i],sizeof(T)))
            throw std::runtime_error(std::string(name)+" difference at "+std::to_string(i));
}

unsigned verify(Replay& r, const char* label) {
    std::vector<Draw> first, second;
    trace=&first;
    r.run(false);
    const auto opaque=r.opaque_order_, masked=r.masked_order_;
    const auto blend=r.blended_order_;
    const auto totals=calls;
    const auto rows=r.mirror_.surfaces.rows;
    const auto attempts=r.mirror_attempts;
    require(!failure || failed,"failure not exercised");
    trace=&second;
    r.run(true);
    trace=nullptr;
    require(!first.empty(),"empty trace");
    require(attempts==r.mirror_attempts && (!failure || failed),"retry lost");
    compare(rows,r.mirror_.surfaces.rows,"mirror rows");
    for (unsigned i=0;i<Count;++i)
        require((i==Uniform || i==Reserve)?calls[i]<=totals[i]:calls[i]==totals[i],"unexpected call count");
    compare(opaque,r.opaque_order_,"opaque");
    compare(masked,r.masked_order_,"masked");
    compare(blend,r.blended_order_,"blended");
    compare(first,second,"GXM draw");
    const unsigned before=std::accumulate(totals.begin(),totals.end(),0u);
    if (!label) return before;
    std::printf("%s buckets=%zu/%zu/%zu draws=%zu calls=%u->%u program/texture/stream/raster/reserve/uniform/draw",
                label,opaque.size(),masked.size(),blend.size(),first.size(),before,
                std::accumulate(calls.begin(),calls.end(),0u));
    for (unsigned n:calls) std::printf(" %u",n);
    std::puts(" differences=0");
    return before;
}

// Equal sort keys need not mean equal materials. Repeated movers use
// distinct transforms and alternate with static geometry in the same run.
void hostile() {
    SceneData scene;
    scene.textures={"first","second","third"};
    scene.materials.resize(9);
    for (auto& m:scene.materials) m.texture_index=0;
    scene.materials[1].opacity_scale=.25f;
    scene.materials[2].flags=kMaterialMasked|kMaterialVertexLight|kMaterialRunnerVision|(42u<<24);
    scene.materials[3].flags=kMaterialTranslucent;
    scene.materials[4].flags=kMaterialModulate;
    auto motion=std::make_shared<SurfaceEffect>();
    motion->motion.u=.25f;
    scene.materials[5].surface=motion;
    auto emission=std::make_shared<SurfaceEffect>();
    emission->emission.rate=.5f; // invalid texture forces fallback
    scene.materials[6].surface=emission;
    scene.materials[7].fade_texture=2; scene.materials[7].fade_weight=.75f;
    scene.materials[8].opacity_scale=NAN;
    scene.lightmaps.resize(2);
    scene.lightmaps[0].texture_index=1;
    scene.lightmaps[1].texture_index=2;
    Replay r;
    r.programs();
    r.textures_.resize(3);
    for (size_t i=0;i<r.textures_.size();++i) r.textures_[i].gxm.data_addr=uint32_t(i+1);
    r.tables_.publish(scene,scene.textures,{0,1,2});
    std::vector<SceneBindingState> movers(2);
    for (int i=0;i<2;++i) {
        auto& m=movers[i];
        m.visible=true; m.delta[0]=m.delta[5]=m.delta[10]=m.delta[15]=1; m.delta[12]=float(i+1);
    }
    r.tables_.set_movers(std::move(movers));
    r.runner_vision_=true;
    r.mirror_.surfaces.begin(0);
    r.lod_options_.enabled=r.lod_options_.index16=true;
    camera_view_projection(r.camera,960.f/544,r.wvp);
    const auto add=[&](int mat,int mover=-1,int light=-1,unsigned flags=0) {
        const unsigned first=unsigned(r.scene_draws_.size())*3;
        r.scene_draws_.push_back({mover,first,3,first,3,mat,flags,light});
        r.draw_centroid_.insert(r.draw_centroid_.end(),{1,2,3});
    };
    for (int mover:{0,0,0,1,1,-1,1,-1}) add(0,mover);
    add(1); add(0,-1,0); add(0,-1,1);
    for (int i:{2,5,6,7,8}) { add(i,0); add(i,0); add(i); }
    add(3); add(4,-1,-1,kSceneDecal|kSceneDecalOnGlass); add(4,-1,-1,kSceneDecal);
    std::vector<SceneVertex> vertices(r.scene_draws_.size()*3);
    std::vector<uint16_t> indices(vertices.size());
    r.vertex_base_=vertices.data(); r.index_base_=indices.data();
    r.prepare_scene_order(r.scene_draws_);
    const auto before=verify(r,"hostile");
    require(before>std::accumulate(calls.begin(),calls.end(),0u),"no mover reuse");
    for (failure=1;failure<=3;++failure) verify(r,"hostile/retry");
    failure=0;
    MirrorLook look;
    r.mirrors_.materials={&look};
    reflections=true;
    verify(r,"hostile/mirror-retry");
    reflections=false;
    r.lamp_.ready=true;
    r.scene_lamps_.resize(127);
    for (auto& light:r.scene_lamps_) light.radius=100;
    verify(r,"hostile/lamps");
    r.audit_no_lightmap=r.audit_white_diffuse=true;
    verify(r,"hostile/audit");

    // Same material, but the second draw has baked light and takes a lamp.
    r.audit_no_lightmap=r.audit_white_diffuse=false;
    r.scene_draws_.clear();
    r.draw_centroid_.clear();
    add(0); add(0,-1,0);
    r.prepare_scene_order(r.scene_draws_);
    verify(r,"hostile/lamp-boundary");
    require(r.opaque_order_.size()==2 && !(r.opaque_order_[0].key >> 57) &&
            (r.opaque_order_[1].key >> 57),"missing lamp boundary");

    // Slot 65535 and no lightmap tie in the 16-bit sort field. Only the
    // second draw can use the screen fade, despite identical material IDs.
    r.lamp_.ready=false;
    r.textures_.resize(65536);
    for (size_t i=0;i<r.textures_.size();++i) r.textures_[i].gxm.data_addr=uint32_t(i+1);
    r.tables_.publish(scene,scene.textures,{0,65535,2});
    r.scene_draws_.clear();
    r.draw_centroid_.clear();
    add(7,-1,0); add(7);
    r.prepare_scene_order(r.scene_draws_);
    verify(r,"hostile/fade-boundary");
    require(r.opaque_order_.size()==2 && r.opaque_order_[0].key==r.opaque_order_[1].key &&
            state.fp==r.screen_.fs,"missing fade boundary");
}

void bench(Replay& r) {
    constexpr double us=1.e6/CLOCKS_PER_SEC;
    for (int b:{0,1}) {
        std::clock_t total[3]{};
        for (int i=0;i<96;++i) {
            std::clock_t mark[2], start=std::clock();
            r.run(b,mark);
            total[0]+=mark[0]-start; total[1]+=mark[1]-mark[0]; total[2]+=std::clock()-mark[1];
        }
        std::printf("profile %c classify/sort/submit us %.3f %.3f %.3f\n",'A'+b,
                    total[0]*us/96,total[1]*us/96,total[2]*us/96);
    }
    for (int round=0;round<12;++round) {
        for (int b:{0,1,1,0}) {
            auto start=std::clock();
            for (int i=0;i<12;++i) r.run(b);
            std::printf("%c %.3f ",'A'+b,(std::clock()-start)*us/12);
        }
        std::puts("");
    }
}

// Keep the real sequence of select/upload calls. Compare all frames and
// aggregate 75 poses per ABBA round, outside the LOD and tracing work.
void route(Replay& r, SceneLodStream& stream, const char* file, int zone, bool timing) {
    std::ifstream in(file,std::ios::binary);
    uint64_t draws=0, commands=0, original=0;
    int frame=0, id;
    std::clock_t elapsed[4]{};
    std::puts("route");
    while (in.read(reinterpret_cast<char*>(&id),sizeof(id))) {
        int64_t tick;
        require(in.read(reinterpret_cast<char*>(&r.camera),sizeof(Camera)) &&
                in.read(reinterpret_cast<char*>(&tick),sizeof(tick)) && id==zone,"bad route");
        constexpr float aspect=960.f/544;
        camera_view_projection(r.camera,aspect,r.wvp);
        stream.select(r.camera,960,aspect,r.lod_options_.bias);
        stream.upload();
        r.scene_draws_=stream.draws(); r.draw_centroid_=stream.centers();
        original+=verify(r,nullptr);
        draws+=calls[DrawCall]; commands+=std::accumulate(calls.begin(),calls.end(),0u);
        if (timing) {
            unsigned leg=0;
            for (int b:{0,1,1,0}) {
                auto start=std::clock();
                for (int i=0;i<12;++i) r.run(b);
                elapsed[leg++]+=std::clock()-start;
            }
            if (frame%75==74) {
                for (int i=0;i<4;++i) {
                    std::printf("%c %.3f ","ABBA"[i],elapsed[i]*1.e6/CLOCKS_PER_SEC/(12*75));
                    elapsed[i]=0;
                }
                std::puts("");
            }
        }
        ++frame;
    }
    require(frame==900,"expected 900 camera records");
    std::printf("poses=%d draws=%llu calls=%llu->%llu differences=0\n",frame,
                (unsigned long long)draws,(unsigned long long)original,(unsigned long long)commands);
}

void scene_test(const std::filesystem::path& path, bool timing, const char* cams, int id) {
    SceneData input;
    SceneLods lods;
    std::string why;
    if (!load_scene_file(path.string(),&input,&why) ||
        !load_scene_lods(path.string()+".vsl",path.string(),input,&lods,&why,false)) throw std::runtime_error(why);
    me::path_view::Zone zone;
    if (!zone.open(std::move(input),std::move(lods),&why)) throw std::runtime_error(why);
    auto& scene=zone.scene;
    Replay r;
    r.programs();
    auto& camera=r.camera;
    float fov;
    require(bool(std::ifstream(path.string()+".views") >> camera.x >> camera.y >> camera.z
                 >> camera.yaw >> camera.pitch >> fov),"missing pose");
    constexpr float aspect=960.f/544;
    camera.yaw*=.01745329252f; camera.pitch*=.01745329252f;
    camera.fov_y=camera_vertical_fov(fov,aspect); camera.zfar=1000000;
    camera_view_projection(camera,aspect,r.wvp);
    const auto dir=std::filesystem::canonical(path).parent_path();
    std::vector<int> slots;
    r.textures_.resize(scene.textures.size());
    for (size_t i=0;i<scene.textures.size();++i) {
        auto file=dir/scene.textures[i];
        if (!std::filesystem::exists(file)) file=dir.parent_path().parent_path()/"textures"/scene.textures[i];
        char h[8];
        require(std::ifstream(file,std::ios::binary).read(h,8) && !std::memcmp(h,"VTX1",4),"missing VTX1");
        slots.push_back(int(i)); r.textures_[i].srgb=h[7]&1;
    }
    for (size_t i=0;i<r.textures_.size();++i) r.textures_[i].gxm.data_addr=uint32_t(i+1);
    r.tables_.publish(scene,scene.textures,slots);
    std::vector<SceneBindingState> movers(scene.bindings.size());
    for (auto& m:movers) {
        m.visible=true;
        m.delta[0]=m.delta[5]=m.delta[10]=m.delta[15]=1; m.delta[12]=7;
    }
    r.tables_.set_movers(std::move(movers));
    r.vertex_base_=scene.vertices.data();
    std::vector<float> centers;
    for (const auto& d:scene.draws) {
        double x=0,y=0,z=0;
        for (unsigned j=0;j<d.vertex_count;++j) {
            const auto& v=scene.vertices.at(d.first_vertex+j);
            x+=v.x; y+=v.y; z+=v.z;
        }
        const unsigned n=d.vertex_count?d.vertex_count:1;
        centers.insert(centers.end(),{float(x/n),float(y/n),float(z/n)});
    }
    r.lod_options_=zone.console_options();
    std::vector<uint16_t> indices(scene.indices.size());
    SceneLodStream stream;
    require(stream.reset(zone.lods,scene.draws,&centers,r.lod_options_,indices.data(),indices.size()*2),"LOD reset");
    r.prepare_scene_order(scene.draws);
    r.index_base_=indices.data();
    if (cams) {
        const auto initial=camera;
        route(r,stream,cams,id,timing);
        camera=initial;
        camera_view_projection(camera,aspect,r.wvp);
        require(stream.reset(zone.lods,scene.draws,&centers,r.lod_options_,indices.data(),indices.size()*2),"reset");
    }
    stream.select(camera,960,aspect,r.lod_options_.bias);
    stream.upload(SIZE_MAX);
    r.scene_draws_=stream.draws(); r.draw_centroid_=stream.centers(); r.index_base_=indices.data();
    verify(r,"view");
    if (timing) bench(r);
    r.scene_draws_=scene.draws; r.draw_centroid_=centers; r.index_base_=scene.indices.data();
    verify(r,"full");
    if (timing) bench(r);
    r.hsr_opaque_=false; r.runner_vision_=true; r.lm_texture_unit_=0; r.scene_cull_flip_=true;
    verify(r,"legacy/shared");
    r.hsr_opaque_=true; r.lamp_.ready=true;
    r.scene_lamps_.resize(127);
    for (unsigned i=0;i<127;++i) r.scene_lamps_[i].radius=100.f+i;
    verify(r,"lamps");
}
}
int main(int argc, char** argv) try {
    hostile();
    const bool timing=argc>1 && std::string(argv[1])!="--check-only";
    for (int i=timing?1:2;i<argc;++i) {
        const bool route=i+3<argc && std::string(argv[i+1])=="--route";
        scene_test(argv[i],timing,route?argv[i+2]:nullptr,route?std::stoi(argv[i+3]):0);
        if (route) i+=3;
    }
} catch (const std::exception& e) {
    std::fprintf(stderr,"%s\n",e.what());
    return 1;
}
