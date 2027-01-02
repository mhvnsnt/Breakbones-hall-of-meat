#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>
#include <thread>
#include "vita/frame_pipeline.h"
#include <psp2/display.h>
#define private public
#include "vita/render.h"
#include "vita/scene_batch.h"
#undef private
using namespace amr;
using namespace amr::vita;
namespace {
template<class T> T* token(int n) { return reinterpret_cast<T*>(uintptr_t(n)); }
void check_at(bool b,int line) { if (!b) { std::fprintf(stderr,"render command contract failed at line %d\n",line); std::abort(); } }
#define check(b) check_at((b),__LINE__)
const SceGxmVertexProgram* vp;
const SceGxmFragmentProgram* fp;
float matrix[16];
int draws, lit_draws, unlit_draws, post_draws, begins, ends;
const SceGxmTexture* scene_texture;
bool vertex_reserved, fragment_reserved;
bool current_no_discard = false, trace_hsr = false, trace_lod = false, trace_lod16 = false;
SceGxmDepthFunc depth_func;
SceGxmDepthWriteMode depth_write;
std::vector<int> material_classes;
const SceGxmTexture *samplers[3], *diffuse, *lightmap, *directional, *white;
unsigned expected_phase;
float alpha_cutoff;
SceGxmCullMode current_cull;
bool expect_cull = true, expect_flip = false;
float lm_uniform[4], dir_uniform[4];
float char_ambient[4], char_dir[4], char_tint[4], char_transfer[4];
float char_alpha, post_gamma;
const void* scale_stream_seen=nullptr;
const void* vertex_stream_seen=nullptr;
const void* expected_lod_vertex=nullptr;
void (*present_callback)(const void*);
SceGxmSyncObject* expected_display_sync;
const SceGxmColorSurface* expected_display_surface;
std::thread::id context_owner;
unsigned finish_calls=0;
void context_owned() { check(std::this_thread::get_id()==context_owner); }
unsigned vcount=100, set_calls=0, wait_calls=0;
unsigned queue_drains=0, gpu_finishes=0;
uint64_t clock_us=0;
std::vector<std::string> present_lines;
void slow_log(const char* line) { present_lines.emplace_back(line); clock_us += 5000; }
bool delay_callbacks=false;
void enqueue_callback(SceGxmSyncObject*, SceGxmSyncObject*, const void*);
void drain_callbacks();
SceGxmSyncObject* scanning=nullptr;
std::vector<char> retirement_order;
SceDisplaySetBufSync last_mode;
void* last_address;

}
extern "C" {
void sceGxmSetVertexProgram(SceGxmContext*,const SceGxmVertexProgram* p) { context_owned(); vp=p; vertex_reserved=false; }
void sceGxmSetFragmentProgram(SceGxmContext*,const SceGxmFragmentProgram* p) { context_owned(); current_no_discard = uintptr_t(p) >= 120 && uintptr_t(p) < 132;
    if (current_no_discard) {
        const int family=(uintptr_t(p)-120)/4, blend=(uintptr_t(p)-120)%4;
        p=token<SceGxmFragmentProgram>(family==0?(blend?22:20):family==1?(blend?23:21):(blend?25:24));
    }
    fp=p; fragment_reserved=false; }
int sceGxmReserveVertexDefaultUniformBuffer(SceGxmContext*,void** b) { context_owned(); *b=token<void>(1); vertex_reserved=true; return 0; }
int sceGxmReserveFragmentDefaultUniformBuffer(SceGxmContext*,void** b) { context_owned(); *b=token<void>(2); fragment_reserved=true; return 0; }
int sceGxmSetUniformDataF(void* b,const SceGxmProgramParameter* p,unsigned,unsigned n,const float* data) {
    uintptr_t id=reinterpret_cast<uintptr_t>(p);
    if (b==token<void>(2) && fp!=token<SceGxmFragmentProgram>(26)) {
        check(current_no_discard == (id>=100));
        if (id>=100) id-=100;
        check(!current_no_discard || (id!=35 && id!=36 && id!=45));
    }
    if(b==token<void>(1)) {
        check(vertex_reserved);
        if (vp==token<SceGxmVertexProgram>(12)) {
            check(id==40 || id==41 || id==42);
            if (id==40) { check(n==16); std::memcpy(matrix,data,sizeof matrix); }
            else if (id==41) std::memcpy(char_ambient,data,sizeof char_ambient);
            else std::memcpy(char_dir,data,sizeof char_dir);
        } else {
            check(id==(vp==token<SceGxmVertexProgram>(10)?30:31));
            check(n==16); std::memcpy(matrix,data,sizeof matrix);
        }
    } else {
        check(fragment_reserved);
        const bool lit=fp==token<SceGxmFragmentProgram>(21) || fp==token<SceGxmFragmentProgram>(23);
        const bool chr=fp==token<SceGxmFragmentProgram>(24) || fp==token<SceGxmFragmentProgram>(25);
        if (fp==token<SceGxmFragmentProgram>(26)) {
            check(id==46 && n==1); post_gamma=*data;
        } else if (chr) {
            check(id==43 || id==44 || id==45);
            if (id==43) std::memcpy(char_tint,data,sizeof char_tint);
            else if (id==44) std::memcpy(char_transfer,data,sizeof char_transfer);
            else char_alpha=*data;
        } else {
            check(lit ? (id==33 || id==34 || id==37 || id==36) : (id==32 || id==35));
            if(id==35 || id==36) alpha_cutoff=*data;
            if(id==34) std::memcpy(lm_uniform,data,sizeof lm_uniform);
            if(id==37) std::memcpy(dir_uniform,data,sizeof dir_uniform);
        }
    }
    return 0;
}
int sceGxmDraw(SceGxmContext*,SceGxmPrimitiveType,SceGxmIndexFormat format,const void* index_data,unsigned count) { context_owned();
    if (fp==token<SceGxmFragmentProgram>(26)) {
        check(vertex_reserved && fragment_reserved);
        check(std::fabs(post_gamma - 1.f/3.2752f)<1.e-6f);
        check(vp==token<SceGxmVertexProgram>(10) && samplers[0]==scene_texture);
        ++draws; ++post_draws; return 0;
    }
    check(vertex_reserved && fragment_reserved);
    const bool chr=fp==token<SceGxmFragmentProgram>(24) || fp==token<SceGxmFragmentProgram>(25);
    if (trace_hsr && (chr || fp==token<SceGxmFragmentProgram>(21) || fp==token<SceGxmFragmentProgram>(23))) {
        check(depth_func==SCE_GXM_DEPTH_FUNC_LESS_EQUAL);
        const bool blended=depth_write==SCE_GXM_DEPTH_WRITE_DISABLED;
        material_classes.push_back(blended?2:current_no_discard?0:1);
        if (!blended && !current_no_discard) check(chr?char_alpha==.5f:alpha_cutoff==.5f);
        if (blended) check(current_no_discard);
    }
    if (chr) {
        // Character draws: the probe-light program pair, one sampler, no
        // lightmap, and the ambient/direction uniforms written before the draw.
        check(vp==token<SceGxmVertexProgram>(12));
        check(samplers[0]==diffuse || samplers[0]==white);
        check(char_ambient[0]>=0.0f && char_dir[3]>=0.0f && char_dir[3]<=0.55f+1e-6f);
        check(char_tint[0]>0.0f);
        ++draws; ++unlit_draws; return 0;
    }
    const bool lit=fp==token<SceGxmFragmentProgram>(21) || fp==token<SceGxmFragmentProgram>(23);
    check(vp==token<SceGxmVertexProgram>(lit?11:10));
    if (lit) {
        if(trace_lod16) {check(vertex_stream_seen==expected_lod_vertex);check(format==SCE_GXM_INDEX_FORMAT_U16 && count==3);const auto*p=static_cast<const uint16_t*>(index_data);check(p[0]==0 && p[1]==1 && p[2]==2);}
        else if(trace_lod) { check(format==SCE_GXM_INDEX_FORMAT_U32 && count==3);const auto*p=static_cast<const uint32_t*>(index_data);check(p[0]==70000 && p[1]==70001 && p[2]==70002); }
        else check(format==SCE_GXM_INDEX_FORMAT_U16);
        check(scale_stream_seen==nullptr);
        check(samplers[0]==(expected_phase==2 || expected_phase==4 ? white : diffuse));
        check(samplers[1]==(expected_phase==1 || expected_phase==2 ? white : lightmap));
        const bool audit=expected_phase==1 || expected_phase==2;
        check(lm_uniform[3]==((expected_phase==2 || expected_phase==4)?0:1));
        check(current_cull==(!expect_cull?SCE_GXM_CULL_NONE:expect_flip?SCE_GXM_CULL_CCW:SCE_GXM_CULL_CW));
        check(dir_uniform[3]==(audit?0:1));
    }
    ++draws; if(lit) ++lit_draws; else ++unlit_draws; return 0;
}
int sceGxmBeginScene(SceGxmContext*,unsigned,const SceGxmRenderTarget*,const SceGxmValidRegion*,SceGxmSyncObject* vertex,SceGxmSyncObject* fragment,const SceGxmColorSurface* color,const SceGxmDepthStencilSurface*) { context_owned();
    check(!vertex);
    check(fragment == (color == expected_display_surface ? expected_display_sync : nullptr));
    if (delay_callbacks && fragment) {
        // Model the final-scene sync waiting for queued callbacks to release
        // this target. The offscreen scene must not acquire a display owner.
        drain_callbacks();
        check(fragment != scanning);
    }
    ++begins; return 0;
}
int sceGxmEndScene(SceGxmContext*,const SceGxmNotification*,const SceGxmNotification*) { context_owned(); ++ends; return 0; }
int sceGxmMidSceneFlush(SceGxmContext*,unsigned,SceGxmSyncObject*,const SceGxmNotification*) { context_owned(); return 0; }
void sceGxmSetDefaultRegionClipAndViewport(SceGxmContext*,unsigned,unsigned) { context_owned();}
void sceGxmSetCullMode(SceGxmContext*,SceGxmCullMode mode) { context_owned(); current_cull=mode; }
void sceGxmSetTwoSidedEnable(SceGxmContext*,SceGxmTwoSidedMode) { context_owned();}
void sceGxmSetFrontDepthFunc(SceGxmContext*,SceGxmDepthFunc f) { context_owned(); depth_func=f; }
void sceGxmSetFrontDepthWriteEnable(SceGxmContext*,SceGxmDepthWriteMode m) { context_owned(); depth_write=m; }
int sceGxmSetFragmentTexture(SceGxmContext*,unsigned unit,const SceGxmTexture* t) { context_owned(); check(unit<3); samplers[unit]=t; return 0; }
int sceGxmSetVertexStream(SceGxmContext*,unsigned stream,const void* data) { context_owned(); if(stream==1)scale_stream_seen=data;else if(stream==0)vertex_stream_seen=data;return 0; }
int sceGxmDisplayQueueAddEntry(SceGxmSyncObject* old,SceGxmSyncObject* next,const void* data) {
    check(old != next && next == expected_display_sync);
    if (delay_callbacks) enqueue_callback(old, next, data);
    else present_callback(data);
    return 0;
}
int sceDisplaySetFrameBuf(const SceDisplayFrameBuf* fb,SceDisplaySetBufSync mode) {
    check(fb->pitch==960 && fb->width==960 && fb->height==544);
    last_address=fb->base; last_mode=mode; ++set_calls; return 0;
}
int sceDisplayWaitSetFrameBufMulti(unsigned count) {
    check(last_mode==SCE_DISPLAY_SETBUF_NEXTFRAME && count>1);
    ++wait_calls; vcount+=count; return 0;
}
int sceDisplayWaitSetFrameBuf() { check(last_mode==SCE_DISPLAY_SETBUF_NEXTFRAME); ++wait_calls; ++vcount; return 0; }
int sceDisplayGetVcount() { return int(vcount); }
uint64_t sceKernelGetProcessTimeWide() { return ++clock_us; }
int sceGxmDisplayQueueFinish() { ++queue_drains; retirement_order.push_back('D'); drain_callbacks(); return 0; }
void sceGxmFinish(SceGxmContext*) { context_owned(); ++finish_calls; ++gpu_finishes; retirement_order.push_back('G'); }
}
namespace amr {
// The command trace submits no UI movies, particles or contact meshes. Fail
// if the fixture accidentally starts exercising any of these stubbed paths.
struct UiStaging::Worker {};
UiStaging::~UiStaging() = default;
void scene_matrix_multiply(const float a[16],const float b[16],float out[16]) {
    for(int c=0;c<4;++c) for(int r=0;r<4;++r) { out[c*4+r]=0; for(int k=0;k<4;++k) out[c*4+r]+=a[k*4+r]*b[c*4+k]; }
}
namespace vita {
void Renderer::prepare_ui(const std::vector<UiView>* u,const std::string* lang,size_t) {
    check(!u && !lang && !ui_staging_);
}
void Renderer::draw_native_ui() { check(ui_draws_.empty()); }
void Renderer::prepare_particle_textures(const particles::VisualFrame&) { check(false); }
void Renderer::draw_particles(const particles::VisualFrame&,const float*,bool) { check(false); }
void Renderer::draw_contacts(const ContactFrame&,const float*) { check(false); }
void Renderer::free_block(MemBlock* b) { context_owned(); std::free(b->base); *b={}; }
bool Renderer::alloc_block(MemBlock* b,size_t bytes,SceKernelMemBlockType,unsigned int,const char*,LogFn) {
    context_owned(); b->size=(bytes+4095)&~size_t(4095); b->base=std::calloc(1,b->size); return b->base;
}
AliceDrawVertex* Renderer::npc_vertices(size_t i) { return npc_instance_vertices_[i]; }
size_t Renderer::npc_vertex_capacity(size_t i) const { return npc_meshes_[npc_instance_mesh_[i]].vertex_count; }
bool GpuTiming::init() { return false; }
void GpuTiming::begin() {}
void GpuTiming::submitted() {}
void GpuTiming::collect() { clock_us += 100; }
void GpuTiming::shutdown() {}
namespace {
constexpr int kMaxUiQuads=512,kGlyphFirst=32,kGlyphLast=90,kAtlasCols=16,kAtlasW=128,kAtlasH=32,kVertexStride=24;
constexpr float kSkyR=.12f,kSkyG=.14f,kSkyB=.10f;
struct UiVertex { float x,y,z; uint16_t u,v; uint8_t a,b,c,d; uint16_t e,f; };
#include "display_contract.inc"
uint16_t half_bits(float) { return 0; } // Font UV content is outside this command contract.
}
// The skinned-normal rule lives in alice_file.cpp (core-linked); the trace draws no
// normals of its own, so the reference rule npc_light.cpp names is inert here.
void mesh_smooth_normals(const float*, size_t, const uint16_t*, const std::vector<AliceSection>&,
                         float*) {}
#include "render_methods.inc"
}}
namespace {
struct PendingPresent {
    SceGxmSyncObject *old, *next;
    amr::vita::DisplayData data;
};
std::vector<PendingPresent> pending_presents;
void enqueue_callback(SceGxmSyncObject* old, SceGxmSyncObject* next, const void* data) {
    pending_presents.push_back({old, next, *static_cast<const amr::vita::DisplayData*>(data)});
}
void drain_callbacks() {
    for (const auto& pending : pending_presents) {
        check(pending.old == scanning);
        present_callback(&pending.data);
        scanning = pending.next;
    }
    pending_presents.clear();
}
}
int run_trace() {
    context_owner=std::this_thread::get_id();
    {
    auto& ring = *new Renderer; // inert SDK fixture intentionally retained, like the original trace
    AliceDrawVertex body[4]{}, part[3]{}, rows[2][2]{};
    ring.context_=token<SceGxmContext>(1); ring.character_vertex_base_=body; ring.character_vertex_count_=4;
    Renderer::CharacterPart piece; piece.vertices=part; piece.vertex_count=3; ring.character_parts_.push_back(piece);
    Renderer::NpcMesh mesh; mesh.vertex_count=2; ring.npc_meshes_.push_back(mesh);
    ring.npc_instance_mesh_={0,0}; ring.npc_instance_vertices_={rows[0],rows[1]};
    const auto before_finish=finish_calls;
    check(ring.prepare_skin_slot(0)); check(ring.character_vertices()==body);
    ring.frame_index_=1;
    check(ring.prepare_skin_slot(1)); auto alternate=ring.character_vertices();
    check(finish_calls==before_finish); // skin opposite slot overlaps GPU
    ring.frame_index_=2;
    check(ring.prepare_skin_slot(0)); check(finish_calls==before_finish+1);
    check(ring.finished_frames_==2); // busy reuse must retire the GPU
    check(ring.prepare_skin_slot(1));
    check(alternate!=body && ring.character_parts_[0].vertices!=part && ring.npc_vertices(0)!=rows[0]);
    check(ring.npc_vertices(0)!=ring.npc_vertices(1));
    check(ring.skin_ring_mem_.size==4096);
    for(unsigned i=0;i<12;++i) { check(ring.prepare_skin_slot(i&1)); check(ring.character_vertices()==((i&1)?alternate:body)); }
    std::puts("PASS pipeline ring: disjoint body/outfit/NPC slots, Finish before reuse, 0/1 rotation on GXM owner");
    }
    PresentationOptions options;
    check(options.sync==PresentationOptions::Sync::Gpu && options.log==PresentationOptions::Log::Summary);
    check(options.set("present_sync","queue") && options.set("present_log","summary"));
    check(!options.set("present_sync","0") && !options.set("present_log","") && !options.set("other","gpu"));
    check(options.sync==PresentationOptions::Sync::Queue && options.log==PresentationOptions::Log::Summary);
    std::puts("PASS strict presentation options, defaults and invalid-value retention");
    PresentTiming timing;
    for (unsigned i=1;i<=17;++i) timing.record(i,i%3,100+i,true,0,0);
    check(timing.dropped()==1);
    PresentSample sample;
    for (unsigned i=1;i<=16;++i) {
        check(timing.take(sample) && sample.frame==i && sample.vcount==100+i);
        check(sample.valid==unsigned(i!=1) && sample.delta==(i==1?0u:1u));
    }
    check(!timing.take(sample));
    timing.record(18,0,118,false,0,0);
    check(timing.take(sample) && sample.frame==18 && sample.delta==1 && sample.vsync==0);
    std::puts("PASS present ring order, first sample, wrap, overflow and interval continuity");
    // Leak this inert fixture deliberately: shutdown would free fake SDK handles.
    auto& r=*new Renderer;
    r.context_=token<SceGxmContext>(1); r.render_target_=token<SceGxmRenderTarget>(2);
    r.deferred_presents_.reserve(Renderer::kDeferredPresents); // init() normally does this.
    r.width_=960; r.height_=544;
    r.vertex_program_=token<SceGxmVertexProgram>(10); r.vertex_program_lit_=token<SceGxmVertexProgram>(11);
    r.fragment_opaque_=token<SceGxmFragmentProgram>(20); r.fragment_lit_opaque_=token<SceGxmFragmentProgram>(21);
    r.fragment_blend_=token<SceGxmFragmentProgram>(22); r.fragment_lit_blend_=token<SceGxmFragmentProgram>(23);
    r.vertex_program_char_=token<SceGxmVertexProgram>(12);
    r.fragment_char_opaque_=token<SceGxmFragmentProgram>(24);
    r.fragment_char_blend_=token<SceGxmFragmentProgram>(25);
    r.wvp_param_=token<SceGxmProgramParameter>(30); r.lit_wvp_param_=token<SceGxmProgramParameter>(31);
    r.tint_param_=token<SceGxmProgramParameter>(32); r.lit_tint_param_=token<SceGxmProgramParameter>(33); r.lm_tint_param_=token<SceGxmProgramParameter>(34);
    r.dir_tint_param_=token<SceGxmProgramParameter>(37);
    r.alpha_param_=token<SceGxmProgramParameter>(35); r.lit_alpha_param_=token<SceGxmProgramParameter>(36);
    r.char_wvp_param_=token<SceGxmProgramParameter>(40); r.char_ambient_param_=token<SceGxmProgramParameter>(41);
    r.char_dir_param_=token<SceGxmProgramParameter>(42); r.char_tint_param_=token<SceGxmProgramParameter>(43);
    r.char_transfer_param_=token<SceGxmProgramParameter>(44); r.char_alpha_param_=token<SceGxmProgramParameter>(45);
    r.char_texture_unit_=0;
    uint16_t indices[6]{}; SceneVertex vertices[3]{};
    r.vertex_base_=vertices; r.index_base_=indices;
    SceneDraw d; d.index_count=3; d.vertex_count=3; d.material_index=0;
    r.scene_draws_={d,d}; r.scene_draws_[1].material_index=1;
    r.scene_materials_.resize(2); r.scene_materials_[1].flags=kMaterialTranslucent;
    r.draw_centroid_.resize(6);
    r.texture_unit_=0; r.lm_texture_unit_=1;
    r.textures_.resize(3); r.material_texture_={0,0}; r.lightmap_texture_={1}; r.scene_lightmaps_.resize(1);
    r.textures_[0].srgb=true;
    r.scene_lightmaps_[0].color_scale[0]=2;
    for(int k=0;k<3;++k)r.scene_lightmaps_[0].directional_scale[k]=3.f*(k+1);
    r.scene_draws_[0].lightmap_index=r.scene_draws_[1].lightmap_index=0;
    directional=&r.textures_[2].gxm; diffuse=&r.textures_[0].gxm; lightmap=&r.textures_[1].gxm; white=&r.white_texture_;
    r.character_vertex_base_=vertices; r.character_index_base_=indices; r.character_visible_=true;
    // No probe file here: the fixture pins the light the uniforms must carry.
    r.character_light_.ambient[0]=0.3f; r.character_light_.ambient[1]=0.25f;
    r.character_light_.ambient[2]=0.2f; r.character_light_.direction[0]=1.0f;
    r.character_light_.direction[2]=0.0f; r.character_light_.strength=0.4f;
    AliceSection section; section.index_count=3; section.material=0;
    r.character_sections_={section}; r.character_materials_.resize(1);
    Renderer::CharacterPart part; part.vertices=reinterpret_cast<AliceDrawVertex*>(vertices); part.indices=indices; part.sections={section}; part.materials.resize(1);
    r.character_parts_={part};
    unsigned char ui[512*4*24]{}; r.ui_vertices_[0]=ui; r.ui_vertices_[1]=ui; r.ui_indices_=indices;
    present_callback=display_callback;
    for (int i=0;i<3;++i) {
        r.display_sync_[i]=token<SceGxmSyncObject>(100+i);
        r.display_buffer_[i]=token<void>(200+i);
    }
    auto draw=[&](const Camera& c,const char* overlay) {
        expected_display_sync=r.display_sync_[r.back_];
        expected_display_surface=&r.color_surface_[r.back_];
        r.draw_frame(c,overlay);
    };
    Camera camera; camera_at_player_start(&camera);
    draw(camera,"A"); check(draws==6 && lit_draws==2 && unlit_draws==4);
    // Row-vector ortho maps top-left and bottom-right exactly, with w=1.
    check(std::fabs(matrix[12]+1)<1e-6 && std::fabs(matrix[13]-1)<1e-6);
    check(std::fabs(960*matrix[0]+matrix[12]-1)<1e-6);
    check(std::fabs(544*matrix[5]+matrix[13]+1)<1e-6 && matrix[15]==1);
    // A real NPC row exercises its independent draw gate, including every
    // combination of the unlit fallback and Alice/NPC omission switches.
    Renderer::NpcMesh npc;
    npc.indices=indices; npc.vertex_count=3; npc.sections={section}; npc.materials.resize(1);
    r.npc_meshes_={npc};
    r.npc_instance_vertices_={reinterpret_cast<AliceDrawVertex*>(vertices)};
    r.npc_instance_mesh_={0}; r.npc_instance_visible_={1};
    for (bool light : {false,true}) for (bool alice : {false,true})
        for (bool npcs : {false,true}) {
            r.set_bisect(light,true,npcs,alice);
            draws=lit_draws=unlit_draws=0;
            draw(camera,"A");
            check(draws==4+(alice?2:0)+(npcs?1:0) && lit_draws==2);
        }
    r.set_bisect(true,true,true,true);
    r.npc_instance_vertices_.clear();
    std::puts("PASS all character program/draw gate combinations (NPC/body/outfit)");
    r.character_visible_=false; draws=lit_draws=unlit_draws=0;
    draw(camera,"A"); check(draws==4 && lit_draws==2 && unlit_draws==2);
    r.audit_enabled_=true;
    for (unsigned frame : {179u,180u,239u,240u,299u,300u,359u,360u}) {
        r.audit_frame_=frame;
        expected_phase=frame>=180 && frame<360 ? (frame-180)/60+1 : 0;
        draw(camera,"A");
    }
    r.audit_enabled_=false;
    for (const std::string mode : {"normal", "diffuse", "light", "white"})
        for (bool cull : {true, false}) for (bool flip : {true, false}) {
            expected_phase=mode=="diffuse"?1:mode=="white"?2:mode=="light"?4:0;
            expect_cull=cull; expect_flip=flip;
            r.set_scene_audit(mode,cull,flip);
            draw(camera,"A");
        }
    r.set_scene_audit("normal",true); expect_cull=true; expect_flip=false;
    std::puts("PASS persistent normal/diffuse/light/white and scene culling controls");
    // Post uses the scene target at both full and reduced resolution, exactly
    // one quad, its own inverse-gamma uniform, then the ordinary UI program.
    r.audit_enabled_=false; expected_phase=0;
    r.scene_target_=token<SceGxmRenderTarget>(3);
    r.fragment_post_=token<SceGxmFragmentProgram>(26);
    r.post_gamma_param_=token<SceGxmProgramParameter>(46);
    r.set_display_gamma(3.2752f);
    r.set_display_gamma(0.f); r.set_display_gamma(5.f); // Invalid values retain it.
    r.upscale_vertices_=ui; scene_texture=&r.scene_texture_;
    for (float scale : {1.f,.85f}) {
        r.render_scale_=scale; r.scene_width_=int(960*scale); r.scene_height_=int(544*scale);
        draws=post_draws=begins=ends=0;
        draw(camera,"A");
        check(post_draws==1 && begins==2 && ends==2 && draws==5);
        check(fp==r.fragment_opaque_); // Overlay follows post, never graded.
    }
    r.set_post_impl("lut","test.vsc");r.post_lut_unit_=1;r.post_lut_.rebuild(3.2752f);
    draws=post_draws=0;draw(camera,"A");
    check(post_draws==1 && samplers[1]==&r.post_lut_texture_);
    r.set_post_impl("math","test.vsc");
    std::puts("PASS LUT quad: independent sampler, exact gamma uniform, one post draw");
    r.scene_target_=nullptr; r.fragment_post_=nullptr;
    std::puts("PASS post at scale1/.85: two scenes, one quad, sampler and overlay ownership");
    // Both direct and scaled final scenes protect the rotating display target.
    for (int buffers : {2,3}) for (bool vsync : {false,true}) {
        r.set_presentation(vsync,buffers); r.front_=0; r.back_=1;
        set_calls=wait_calls=0;
        for (int i=0;i<12;++i) {
            const int target=(i+1)%buffers;
            check(r.back_==target && r.front_!=target);
            draw(camera,"A");
            check(last_address==r.display_buffer_[target]);
            check(last_mode==(vsync?SCE_DISPLAY_SETBUF_NEXTFRAME:SCE_DISPLAY_SETBUF_IMMEDIATE));
        }
        r.collect_presents();
        check(r.present_timing_.dropped()==0);
        check(set_calls==12 && wait_calls==(vsync?12u:0u));
    }
    std::puts("PASS 2/3 buffer rotation, distinct old/new sync, final-scene scanout sync, NEXTFRAME/update-relative wait and IMMEDIATE/no wait");
    // Delayed display completion: compare CPU queue retirement with the GPU
    // sync protecting reuse. Exercise direct and scaled/post display writes.
    delay_callbacks=true;
    for (int buffers : {2,3}) for (bool scaled : {false,true})
        for (const char* sync : {"queue","gpu"}) {
            r.set_presentation(true,buffers); r.front_=0; r.back_=1;
            r.present_options_.set("present_sync",sync);
            r.scene_target_=scaled?token<SceGxmRenderTarget>(3):nullptr;
            scanning=r.display_sync_[0]; queue_drains=gpu_finishes=0;
            r.waited_previous_frame_=false; retirement_order.clear();
            for (int i=0;i<12;++i) draw(camera,"A");
            check(gpu_finishes==12 && queue_drains==(std::string(sync)=="queue"?12u:0u));
            if (queue_drains) for (unsigned i=0;i<12;++i)
                check(retirement_order[2*i]=='D' && retirement_order[2*i+1]=='G');
            drain_callbacks(); r.collect_presents();
        }
    delay_callbacks=false; r.scene_target_=nullptr;
    std::puts("PASS delayed scanout ownership, both sync modes, queue-before-GPU order, direct/scaled and 2/3 buffers");
    // The real collect/report methods, with a 5 ms log sink: no file/stdout
    // calls during deferred/summary collection. Bounded recording cannot grow.
    for (const char* mode : {"immediate","deferred","summary"}) {
        auto& telemetry=*new Renderer;
        telemetry.context_=token<SceGxmContext>(1); telemetry.log_=slow_log;
        telemetry.present_options_.set("present_log",mode);
        telemetry.deferred_presents_.reserve(Renderer::kDeferredPresents);
        const auto capacity=telemetry.deferred_presents_.capacity();
        present_lines.clear();
        for (unsigned i=1;i<=900;++i) {
            telemetry.present_timing_.record(i,i%3,100+i*2,true,0,0);
            telemetry.wait_previous_frame();
        }
        const bool immediate=std::string(mode)=="immediate", summary=std::string(mode)=="summary";
        check(present_lines.size()==(immediate?900u:0u));
        check(std::fabs(telemetry.present_collect_ms_-(immediate?4500.9:.9))<1.e-6);
        check(telemetry.observer_collect_ms_>90 && telemetry.observer_collect_ms_<92);
        check(telemetry.present_count_==900 && telemetry.present_deltas_[2]==899);
        check(telemetry.deferred_presents_.capacity()==capacity);
        check(telemetry.deferred_presents_.size()==(!immediate&&!summary?900u:0u));
        telemetry.report_presents();
        check(present_lines.size()==(summary?3u:903u));
        if (!summary) {
            check(present_lines.front().find("render present frame 1 buffer")==0);
            check(present_lines[899].find("render present frame 900 buffer")==0);
        }
        if (!immediate&&!summary) {
            // Optional production-format artifact for the histogram contract.
            if (const char* path=std::getenv("AMR_TRACE_PRESENT_LOG")) {
                std::FILE* output=std::fopen(path,"w"); check(output);
                for (const auto& line : present_lines) std::fprintf(output,"%s\n",line.c_str());
                check(std::fclose(output)==0);
            }
            for (unsigned i=901;i<=4100;++i) {
                telemetry.present_timing_.record(i,0,100+i*2,true,i==4100?-1:0,0);
                telemetry.collect_presents();
            }
            check(telemetry.deferred_presents_.size()==Renderer::kDeferredPresents);
            check(telemetry.deferred_dropped_==4 && telemetry.present_errors_==1);
            check(telemetry.deferred_presents_.capacity()==capacity);
        }
    }
    std::puts("PASS 900 deferred presents, summary/immediate controls, measured logging cost, errors and bounded overflow");
    {
        auto& telemetry=*new Renderer;
        check(telemetry.present_options_.set("present_log","cadence"));
        check(std::string(telemetry.present_options_.log_name())=="cadence");
        telemetry.cadence_.reserve(Renderer::kCadenceFrames);
        const auto capacity=telemetry.cadence_.capacity();
        telemetry.log_=slow_log;
        present_lines.clear();
        const auto initial=clock_us;
        clock_us=5000000000ULL;
        const unsigned before=vcount;
        for (unsigned i=1;i<=Renderer::kCadenceFrames;++i) {
            DisplayData data{token<void>(1),true,i,i%3,&telemetry.present_timing_,true};
            display_callback(&data);
            telemetry.collect_presents();
        }
        check(present_lines.empty() && telemetry.present_errors_==0 && telemetry.deferred_dropped_==0);
        check(telemetry.cadence_.size()==Renderer::kCadenceFrames);
        check(telemetry.cadence_.front().us==5000000001ULL);
        check(telemetry.cadence_[6569].frame==6570 && telemetry.cadence_[6569].vcount==before+6570);
        check(telemetry.cadence_[6569].us==5000006570ULL);
        telemetry.report_presents();
        const size_t batches=(Renderer::kCadenceFrames+23)/24;
        check(present_lines.size()==batches+3);
        check(present_lines[0].find("render cadence 1,"+std::to_string(before+1)+",5000000001 ")==0);
        check(present_lines[1].find("render cadence 25,")==0);
        check(present_lines[batches-1].find(" 8192,"+std::to_string(before+8192)+",5000008192")!=std::string::npos);
        check(present_lines[batches+1]=="render present dropped 0");
        if (const char* path=std::getenv("AMR_TRACE_CADENCE_LOG")) {
            std::FILE* output=std::fopen(path,"w"); check(output);
            std::fprintf(output,"render: vsync 1 display_buffers 3 maxQueuedSwaps 2\n");
            std::fprintf(output,"render: present_sync gpu present_log cadence\n");
            for (const auto& line : present_lines) std::fprintf(output,"%s\n",line.c_str());
            check(std::fclose(output)==0);
        }
        telemetry.present_timing_.record(8193,0,vcount+1,true,0,0,5000008193ULL);
        telemetry.collect_presents();
        check(telemetry.deferred_dropped_==1 && telemetry.cadence_.capacity()==capacity);
        clock_us=initial;
    }
    std::puts("PASS 8192 post-wait callback stamps, 64-bit time, deferred batches and bounded overflow");
    {
        auto& replay=*new Renderer;
        PresentationOptions options;
        options.log=PresentationOptions::Log::Cadence;
        constexpr unsigned frames=17965;
        replay.set_present_options(options,frames);
        replay.cadence_.reserve(replay.cadence_frames_);
        replay.log_=slow_log;
        for (unsigned i=1;i<=frames+1;++i) {
            replay.present_timing_.record(i,0,vcount+i,true,0,0,5000000000ULL+i);
            replay.collect_presents();
        }
        check(replay.cadence_.size()==frames && replay.deferred_dropped_==1);
        check(replay.cadence_.back().frame==frames && replay.cadence_.back().us==5000000000ULL+frames);
    }
    std::puts("PASS whole-chapter replay cadence, bounded to remaining pad samples");
    {
        const auto initial=vcount;
        PresentTiming paced;
        DisplayData data{token<void>(1),true,1,0,&paced,false,2u};
        display_callback(&data);
        data.frame=2;
        display_callback(&data);
        check(paced.take(sample) && sample.vcount==initial+2);
        check(paced.take(sample) && sample.vcount==initial+4 && sample.delta==2);
    }
    const float tint[4]={1,1,1,1};
    sceGxmSetFragmentProgram(r.context_,r.fragment_lit_opaque_);
    r.set_fragment_tints(tint,tint,tint,false); check(alpha_cutoff<0 && !(0.f<alpha_cutoff));
    r.set_fragment_tints(tint,tint,tint,true); check(alpha_cutoff==.5f && .25f<alpha_cutoff);
    sceGxmSetFragmentProgram(r.context_,r.fragment_opaque_);
    r.set_fragment_tint(tint,false); check(alpha_cutoff<0);
    r.set_fragment_tint(tint,true); check(alpha_cutoff==.5f);
    // Projection endpoints and handedness, translated away from the origin.
    float vp_matrix[16]; camera_view_projection(camera,960.f/544.f,vp_matrix);
    auto project=[&](float distance) {
        float xyz[3]={camera.x+std::cos(camera.yaw)*distance,
                      camera.y+std::sin(camera.yaw)*distance,camera.z};
        float clip[4];
        for(int c=0;c<4;++c) clip[c]=xyz[0]*vp_matrix[c]+xyz[1]*vp_matrix[4+c]+xyz[2]*vp_matrix[8+c]+vp_matrix[12+c];
        check(clip[3]>0 && std::fabs(clip[0]/clip[3])<.002f && std::fabs(clip[1]/clip[3])<.002f);
        return clip[2]/clip[3];
    };
    check(std::fabs(project(camera.znear)+1)<.003f);
    check(std::fabs(project(camera.zfar)-1)<.0001f);
    std::puts("PASS audit sampler boundaries and camera near/far/translated center");
    // HSR fixtures deliberately interleave masked/opaque/blended materials;
    // all families use different uniform handles from their legacy programs.
    for (int f=0;f<3;++f) {
        for(int b=0;b<4;++b) r.hsr_[f].patched[b]=token<SceGxmFragmentProgram>(120+f*4+b);
        r.hsr_[f].tint=token<SceGxmProgramParameter>(100+(f==0?32:f==1?33:43));
    }
    r.hsr_[1].lm=token<SceGxmProgramParameter>(134);
    r.hsr_[1].direction=token<SceGxmProgramParameter>(137);
    r.hsr_[2].transfer=token<SceGxmProgramParameter>(144);
    r.scene_materials_.push_back(r.scene_materials_[0]);r.scene_materials_.back().flags=kMaterialMasked;
    r.scene_draws_.insert(r.scene_draws_.begin(),r.scene_draws_[0]);r.scene_draws_[0].material_index=2;
    r.material_texture_.push_back(0);r.draw_centroid_.resize(9);
    r.character_visible_=true;
    r.character_materials_.resize(3);r.character_materials_[1].flags=kAliceMasked;r.character_materials_[2].flags=kAliceTranslucent;
    r.character_sections_={section,section,section};
    for(int i=0;i<3;++i)r.character_sections_[i].material=i;
    r.character_parts_[0].materials=r.character_materials_;r.character_parts_[0].sections=r.character_sections_;
    r.npc_meshes_[0].materials=r.character_materials_;r.npc_meshes_[0].sections=r.character_sections_;
    r.npc_instance_vertices_={reinterpret_cast<AliceDrawVertex*>(vertices)};
    r.set_hsr_opaque(true); trace_hsr=true;material_classes.clear();
    expected_phase=0;expect_cull=true;expect_flip=false;
    r.set_scene_audit("normal",true,false);
    draw(camera,"A");
    check(material_classes==std::vector<int>({0,0,0,0,1,1,1,1,2,2,2,2}));
    trace_hsr=false;
    // Also exercise the unlit fallback and the copy quad under the switch.
    r.set_bisect(false,true,true,true);draw(camera,"A");
    r.fragment_post_=nullptr;r.scene_target_=token<SceGxmRenderTarget>(3);
    draw(camera,"A");
    std::puts("PASS HSR draw_frame: scene/body/outfit/NPC opaque -> masked -> blended, own uniform handles, depth, font, plain/copy");
    // Actual production LOD draw path: U32 preserves indices above 65535,
    // all material classes still use the same programs/depth/sampler gates.
    uint32_t lod_buffer[9]{};r.index_mem_.base=lod_buffer;r.index_base_=reinterpret_cast<uint16_t*>(lod_buffer);
    r.lod_options_.enabled=true;
    r.lods_.groups={0,1,2};r.lods_.levels={"test"};
    for(unsigned i=0;i<3;++i){SceneLodCluster c;c.draw=i;c.group=i;c.bounds={{100,-1,-1},{102,1,1}};for(int l=0;l<3;++l){c.first[l]=unsigned(r.lods_.indices.size());c.count[l]=3;r.lods_.indices.insert(r.lods_.indices.end(),{70000,70001,70002});}r.lods_.clusters.push_back(c);}
    check(r.lod_stream_.reset(r.lods_,r.scene_draws_,&r.draw_centroid_,r.lod_options_,lod_buffer,sizeof lod_buffer));
    Camera lod_camera;trace_lod=true;auto finish_before=finish_calls;draw(lod_camera,"A");
    check(finish_calls>finish_before && r.stats_.scene_draws==3 && r.stats_.scene_triangles==3);
    lod_camera.yaw=3.14159265f;draw(lod_camera,"A");check(r.stats_.scene_draws==0);
    r.lod_options_.index16=true;r.lod_options_.merge=true;
    std::memset(lod_buffer,0xa5,sizeof lod_buffer);
    check(r.lod_stream_.reset(r.lods_,r.scene_draws_,&r.draw_centroid_,r.lod_options_,lod_buffer,sizeof lod_buffer));
    expected_lod_vertex=static_cast<const uint8_t*>(r.vertex_base_)+70000*24;
    trace_lod16=true;lod_camera.yaw=0;draw(lod_camera,"A");
    check(r.stats_.scene_draws==3 && r.stats_.scene_triangles==3);
    for(const auto& d:r.lod_stream_.draws())check(d.first_vertex==70000);
    const auto* packed=reinterpret_cast<const uint16_t*>(lod_buffer);
    for(unsigned i=0;i<9;++i)check(packed[i]==i%3);
    for(unsigned i=9;i<18;++i)check(packed[i]==0xa5a5);
    trace_lod16=false;trace_lod=false;r.lod_options_.enabled=false;
    std::puts("PASS actual LOD U16 draw_frame: compact U16 contents, canary, merged groups and rebased vertex streams");
    std::puts("PASS actual LOD draw_frame: fenced U32 indices, opaque/masked/blended states, frustum removal");
    std::puts("PASS actual draw_frame: lit/static/blended, body/outfit, overlay, second-frame transitions and row-vector ortho");
    return 0;
}
int main() {
    amr::vita::FramePipeline owner(true);
    return owner.call([] { return run_trace(); });
}
