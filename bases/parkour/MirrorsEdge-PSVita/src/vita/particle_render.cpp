#include "vita/render.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <psp2/kernel/processmgr.h>

#include "core/particle_look.h"
#include "vita/particle_residency.h"

namespace amr::vita {
namespace {
using particles::ParticleVertex;
constexpr size_t quads = particles::VisualSimulator::quad_capacity;
// The separate W1 renderer retains its own prewarm and LRU.
constexpr size_t texture_bytes = 2 * 1024 * 1024;
// Prewarm stays within a bounded share of the cache: the rest is left to the
// frame-driven LRU, and prewarmed entries are evicted first (last_use 0).
constexpr size_t prewarm_bytes = 768 * 1024;
constexpr size_t prewarm_entries = 64;
// W1 fight core set, highest priority first (wave1j t5-ui-fx, validated
// against the recooked W1 APT1 materials and VTEX chains): Vorpal Lv01 blade
// trail (pattern, BG light, top edge) and idle FX; Lv01 NPC impact; flesh,
// Grunt damage/death and blood splashes; default hit dust; block deflect.
constexpr const char* prewarm_core[] = {
    "AliceGame/44225.vtex", "AliceGame/44224.vtex", "AliceGame/44227.vtex",
    "AliceGame/44194.vtex",
    "AliceGame/44079.vtex", "AliceGame/44219.vtex", "AliceGame/44223.vtex",
    "AliceGame/44237.vtex", "AliceGame/44240.vtex",
    "AliceGame/44133.vtex", "AliceGame/44135.vtex", "AliceGame/44244.vtex",
    "AliceGame/44096.vtex", "AliceGame/44097.vtex", "AliceGame/44233.vtex",
    "AliceGame/44116.vtex",
    "AliceGame/44140.vtex", "AliceGame/44230.vtex", "AliceGame/44238.vtex",
    "AliceGame/44239.vtex", "AliceGame/44268.vtex",
};
}

bool Renderer::init_particles(const std::string& texture_dir, LogFn log) {
    particle_texture_dir_ = texture_dir;
    const char* programs[] = {"particle_v","particle_f","particle_subuv_f"};
    for (unsigned i = 0; i < 3; ++i)
        if (!load_program(programs[i],"app0:shaders",i==0,&particle_programs_[i],log))
            return false;
    auto find = [&](unsigned program, const char* name) {
        return sceGxmProgramFindParameterByName(particle_programs_[program].gxm,name);
    };
    particle_wvp_ = find(0,"wvp");
    particle_tile_ = find(0,"uTile");
    if (!particle_wvp_ || !particle_tile_ ||
        !create_particle_vertices(particle_programs_[0],&particle_vertex_program_)) return false;

    SceGxmBlendInfo normal{};
    normal.colorFunc = normal.alphaFunc = SCE_GXM_BLEND_FUNC_ADD;
    normal.colorSrc = SCE_GXM_BLEND_FACTOR_ONE;
    normal.alphaSrc = SCE_GXM_BLEND_FACTOR_SRC_ALPHA;
    normal.colorDst = normal.alphaDst = SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    normal.colorMask = SCE_GXM_COLOR_MASK_ALL;
    auto additive = normal;
    additive.colorSrc = additive.alphaSrc = SCE_GXM_BLEND_FACTOR_ONE;
    additive.colorDst = additive.alphaDst = SCE_GXM_BLEND_FACTOR_ONE;
    auto modulate = normal;
    modulate.colorSrc = SCE_GXM_BLEND_FACTOR_DST_COLOR;
    modulate.colorDst = SCE_GXM_BLEND_FACTOR_ZERO;
    const SceGxmBlendInfo blends[] = {normal,additive,modulate};
    for (unsigned i = 0; i < 2; ++i) {
        const auto* sampler = find(i+1,"tex");
        particle_material_[i] = find(i+1,"uMaterial");
        if (!sampler || !particle_material_[i]) return false;
        particle_sampler_[i] = sceGxmProgramParameterGetResourceIndex(sampler);
        for (unsigned mode = 0; mode < 3; ++mode)
            if (sceGxmShaderPatcherCreateFragmentProgram(patcher_,particle_programs_[i+1].id,
                    SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,SCE_GXM_MULTISAMPLE_NONE,&blends[mode],
                    particle_programs_[0].gxm,&particle_fragment_programs_[i][mode]) < 0) return false;
    }
    if (!create_particle_buffers(quads,log)) return false;
    prewarm_particle_textures();
    return true;
}

bool Renderer::create_particle_vertices(const Program& program, SceGxmVertexProgram** out) {
    const char* attributes[] = {"aPosition","aColor","aFrames"};
    SceGxmVertexAttribute attr[3]{};
    unsigned n = 0;
    for (unsigned i = 0; i < 3; ++i) {
        const auto* param = sceGxmProgramFindParameterByName(program.gxm,attributes[i]);
        if (!param) continue;  // the quads of the smoke have no colour
        attr[n].regIndex = sceGxmProgramParameterGetResourceIndex(param);
        attr[n].offset = i==0?0:i==1?12:16;
        attr[n].componentCount = i==0?3:4;
        attr[n++].format = i==0?SCE_GXM_ATTRIBUTE_FORMAT_F32:
                         i==1?SCE_GXM_ATTRIBUTE_FORMAT_U8N:SCE_GXM_ATTRIBUTE_FORMAT_U8;
    }
    SceGxmVertexStream stream{};
    stream.stride = sizeof(ParticleVertex);
    stream.indexSource = SCE_GXM_INDEX_SOURCE_INDEX_16BIT;
    return sceGxmShaderPatcherCreateVertexProgram(patcher_,program.id,attr,n,&stream,1,out) >= 0;
}

bool Renderer::create_particle_buffers(size_t quads, LogFn log) {
    particle_page_ = quads*4*sizeof(ParticleVertex);
    constexpr auto main_memory = SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE;
    if (!alloc_block(&particle_ring_,2*particle_page_,main_memory,SCE_GXM_MEMORY_ATTRIB_READ,"amr_particles",log) ||
        !alloc_block(&particle_indices_,quads*6*sizeof(uint16_t),main_memory,
                     SCE_GXM_MEMORY_ATTRIB_READ,"amr_particle_idx",log)) return false;
    stats_.user_bytes += particle_ring_.size + particle_indices_.size;
    auto* out = static_cast<uint16_t*>(particle_indices_.base);
    for (uint16_t i = 0; i < quads; ++i) {
        const uint16_t k = uint16_t(i*4);
        const uint16_t quad[] = {k,uint16_t(k+1),uint16_t(k+2),
                                uint16_t(k+2),uint16_t(k+1),uint16_t(k+3)};
        std::copy(std::begin(quad),std::end(quad),out+i*6);
    }
    return true;
}

#ifdef ME_VITA
// All that the simulator can give: 2 pages of 327,680 bytes of main memory.
constexpr size_t look_quads = quads+particles::HalfPlan::kMost;
constexpr int kSmoke = 2;  // of LookShaders::fragment: into the small picture

bool Renderer::init_particle_looks(const std::string& texture_dir, const std::vector<std::string>& soon, LogFn log) {
    auto& s = look_shaders_;
    if (s.ready) return true;
    const auto find = [](const Program& p, const char* name) { return sceGxmProgramFindParameterByName(p.gxm,name); };
    for (int mesh = 0; mesh < 2; ++mesh) {
        auto& v = s.vertex[mesh];
        if (!v.program.gxm && !load_program(mesh ? "particle_look_mesh_v" : "particle_look_v","app0:shaders",true,&v.program,log)) return false;
        v.wvp = find(v.program,"wvp"); v.tile = find(v.program,"uTile"); v.picture = find(v.program,"uPicture");
        v.behind = find(v.program,"uBehind"); v.cover = find(v.program,"uCover"); v.flip = find(v.program,"uFlip");
        if (!v.wvp || !v.tile || !v.picture || !v.behind || !v.cover || (mesh && !v.flip) ||
            (!v.vs && !create_particle_vertices(v.program,&v.vs))) return false;
    }
    static const char* const names[2][3] = {{"particle_look_f","particle_look_behind_f","particle_smoke_f"},
                                            {"particle_look2_f","particle_look2_behind_f","particle_smoke2_f"}};
    for (int two = 0; two < 2; ++two) for (int light = 0; light < 3; ++light) {
        auto& program = s.fragment[two][light];
        if (!program.gxm && !load_program(names[two][light],"app0:shaders",false,&program,log)) return false;
        const auto* sampler = find(program,"tex");
        s.mix[two][light] = find(program,"uMix");
        if (!sampler || !s.mix[two][light]) return false;
        s.sampler[two][light] = sceGxmProgramParameterGetResourceIndex(sampler);
        // They read the frame and write the sum in its own format, so there is no blend unit in them.
        for (int mesh = 0; mesh < (light == kSmoke ? 1 : 2); ++mesh)
            if (auto& fs = s.fs[mesh][two][light]; !fs && sceGxmShaderPatcherCreateFragmentProgram(patcher_,program.id,
                    SCE_GXM_OUTPUT_REGISTER_FORMAT_DECLARED,SCE_GXM_MULTISAMPLE_NONE,nullptr,s.vertex[mesh].program.gxm,&fs) < 0) return false;
    }
    if (!particle_ring_.base && !create_particle_buffers(look_quads,log)) return false;
    particle_texture_dir_ = texture_dir;
    publish_particle_textures(soon, log);
    if (particle_half_smoke) {
        half_smoke_.ready = init_half_smoke(log);
        if (!half_smoke_.ready && log) log("particles: smoke surface unavailable, drawing full size");
    }
    s.ready = true;
    return true;
}

static size_t free_particle_video() {
    SceKernelFreeMemorySizeInfo mem{};
    mem.size = sizeof mem;
    if (sceKernelGetFreeMemorySize(&mem) < 0 || mem.size_cdram <= 0) return 0;
    return size_t(mem.size_cdram);
}

void Renderer::publish_particle_textures(const std::vector<std::string>& files, LogFn log) {
    const uint64_t start = sceKernelGetProcessTimeWide();
    const auto result = particle_texture_mem_.arena.preload(files, free_particle_video(),
        [&](const std::string& path) -> size_t {
            auto& item = particle_textures_[path];
            if (item.texture.width || item.failed) return 0;
            if (!item.header.levels.empty()) return item.header.chain_bytes;
            std::string error;
            if (scan_vita_texture_chain(particle_texture_dir_+"/"+path,&item.header,&error)) return item.header.chain_bytes;
            item.failed = true;
            if (log) log(("particles: cannot scan "+path+" "+error).c_str());
            return 0;
        },
        [&](size_t block, size_t bytes, bool contiguous) {
            const auto type = contiguous ? SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_PHYCONT_NC_RW
                                         : SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW;
            if (!alloc_block(&particle_texture_mem_.blocks[block],bytes,type,SCE_GXM_MEMORY_ATTRIB_READ,"amr_particle_tex",log)) return false;
            if (contiguous) stats_.user_bytes += bytes;
            else stats_.cdram_bytes += bytes;
            return true;
        },
        [&](const std::string& path, size_t block, size_t offset) {
            auto& item = particle_textures_.at(path);
            auto* dst = static_cast<uint8_t*>(particle_texture_mem_.blocks[block].base)+offset;
            TextureData data;
            std::string error;
            if (!read_vita_texture(particle_texture_dir_+"/"+path,&data,&error) || data.mips.empty() ||
                !upload_texture_chain(data,item.header,dst,item.header.chain_bytes,nullptr,&item.texture,path.c_str(),log)) {
                item.texture = {};
                item.failed = true;
                if (log) log(("particles: cannot upload "+path+" "+error).c_str());
                return false;
            }
            return true;
        });
    if (log) {
        size_t loaded = 0;
        for (const auto& path : files) loaded += particle_textures_.at(path).texture.width != 0;
        char line[240];
        std::snprintf(line,sizeof line,"particles: %u/%u resident, %u B added, %llu B requested, +%u B %s, %u B total in %.1f ms%s",
                      unsigned(loaded),unsigned(files.size()),unsigned(result.used),
                      static_cast<unsigned long long>(result.requested),unsigned(result.reserved),
                      result.contiguous ? "PHYCONT_NC" : "CDRAM",unsigned(particle_texture_mem_.arena.reserved),
                      double(sceKernelGetProcessTimeWide()-start)/1000,
                      loaded < files.size() ? " (degraded: missing or out of room)" : "");
        log(line);
    }
}

// Puts the corners of the frame where the GPU reads them. Then draw_particle_looks can go through the batches in parts.
bool Renderer::stage_particle_looks(const particles::VisualFrame& frame, const Camera& camera) {
    particle_batch_ = frame.batches.size();
    const unsigned slot = frame_index_ & 1u;
    // What the page does not hold is left out, the far batches first: they come first.
    const size_t held = quads, all = frame.vertices.size()/4;
    const size_t skipped = particle_quads_skipped_ = all > held ? all-held : 0;
    if (skipped && !particle_skip_logged_ && log_) particle_skip_logged_ = true, log_("render: more particles than the page holds");
    half_smoke_.plan.parts.clear();
    half_smoke_.next = 0;
    if (!all || particle_slot_serial_[slot] > finished_frames_) return false;
    auto* base = static_cast<uint8_t*>(particle_ring_.base)+slot*particle_page_;
    std::memcpy(base,frame.vertices.data()+4*skipped,(all-skipped)*4*sizeof(ParticleVertex));
    if (half_smoke_.ready && !skipped) {
        const auto view = particle_view(camera);
        auto& plan = half_smoke_.plan;
        plan.make(frame,view);
        const auto* from = plan.sorted.data();
        for (const auto& span : plan.taken) {
            std::memcpy(base+4*span.first*sizeof(ParticleVertex),from,4*span.count*sizeof(ParticleVertex));
            from += 4*span.count;
        }
        for (size_t i = 0; i < plan.parts.size(); ++i) {
            ParticleVertex corners[4];
            join_corners(plan.parts[i],view,corners);
            std::memcpy(base+4*(quads+i)*sizeof(ParticleVertex),corners,sizeof corners);
        }
    }
    particle_slot_serial_[slot] = frame_index_+1;
    particle_batch_ = 0;
    return true;
}

// Draws the batches that are farther than `distance` (squared) and not drawn yet. True when it drew, so the caller sets its state again.
bool Renderer::draw_particle_looks(const particles::VisualFrame& frame, const float wvp[16], float distance) {
    if (particle_batch_ >= frame.batches.size() || frame.batches[particle_batch_].distance < distance) return false;
    const auto& s = look_shaders_;
    const size_t skipped = particle_quads_skipped_;
    int bound = -1;
    sceGxmSetCullMode(context_,SCE_GXM_CULL_NONE);
    sceGxmSetTwoSidedEnable(context_,SCE_GXM_TWO_SIDED_DISABLED);
    sceGxmSetFrontDepthFunc(context_,SCE_GXM_DEPTH_FUNC_LESS_EQUAL);
    sceGxmSetFrontDepthWriteEnable(context_,SCE_GXM_DEPTH_WRITE_DISABLED);
    sceGxmSetVertexStream(context_,0,static_cast<uint8_t*>(particle_ring_.base)+(frame_index_&1u)*particle_page_);
    for (; particle_batch_ < frame.batches.size() && frame.batches[particle_batch_].distance >= distance; ++particle_batch_) {
        const auto& batch = frame.batches[particle_batch_];
        const auto* look = batch.material->look.get();
        const auto it = particle_textures_.find(batch.material->texture);
        if (!look || !batch.count || it == particle_textures_.end() || !it->second.texture.width) continue;
        if (batch.first < skipped) continue;
        auto& half = half_smoke_;
        while (half.next < half.plan.parts.size() && half.plan.parts[half.next].batch < particle_batch_) ++half.next;
        if (half.next < half.plan.parts.size() && half.plan.parts[half.next].batch == particle_batch_) {
            const size_t first = half.next;
            while (half.next < half.plan.parts.size() && half.plan.parts[half.next].batch == particle_batch_) ++half.next;
            for (size_t i = first; i < half.next; ++i) draw_half_smoke(half.join,quads+i,wvp,&half.plan.parts[i],look);
            bound = -1;
            continue;
        }
        if (bound != int(batch.mesh)) sceGxmSetVertexProgram(context_,s.vertex[batch.mesh].vs), bound = int(batch.mesh);
        if (!bind_particle_look(batch,it->second.texture,wvp,look->reads_light())) break;
        sceGxmDraw(context_,SCE_GXM_PRIMITIVE_TRIANGLES,SCE_GXM_INDEX_FORMAT_U16,
                   static_cast<const uint16_t*>(particle_indices_.base)+6*(batch.first-skipped),6*batch.count);
        ++draw_calls_;
        ++effect_batches_;
    }
    return true;
}

// The vertex program is set already. `kind`: 0 its own light, 1 the light behind too, kSmoke.
bool Renderer::bind_particle_look(const particles::VisualBatch& batch, const Texture& texture, const float wvp[16], int kind, float bright) {
        const auto& s = look_shaders_;
        const auto* look = batch.material->look.get();
        const auto& v = s.vertex[batch.mesh];
        sceGxmSetFragmentProgram(context_,s.fs[batch.mesh][batch.two_tap][kind]);
        void *vertex = nullptr, *fragment = nullptr;
        if (sceGxmReserveVertexDefaultUniformBuffer(context_,&vertex) < 0 || !vertex ||
            sceGxmReserveFragmentDefaultUniformBuffer(context_,&fragment) < 0 || !fragment) return false;
        const float tile[] = {1.f/float(batch.columns),1.f/float(batch.rows)};
        float picture[] = {look->picture[0]*exposure_,look->picture[1]*exposure_,look->picture[2]*exposure_,look->tint_picture?1.f:0.f};
        const float behind[] = {look->behind[0],look->behind[1],look->behind[2],look->tint_behind?1.f:0.f};
        const auto steps = particles::cover_steps(*look,batch.peak);
        // The frame holds light times the exposure.
        float mix[] = {look->add?0.f:1.f,look->opacity,look->opacity_behind/exposure_,look->picture_behind};
        if (kind == kSmoke) {  // before any light, see core/particle_half.h
            const auto half = particles::half_look(*look,bright);
            picture[0] = picture[1] = picture[2] = 1/bright, picture[3] = half.tint;
            mix[1] = half.opacity;
        }
        sceGxmSetUniformDataF(vertex,v.wvp,0,16,wvp);
        sceGxmSetUniformDataF(vertex,v.tile,0,2,tile);
        sceGxmSetUniformDataF(vertex,v.picture,0,4,picture);
        sceGxmSetUniformDataF(vertex,v.behind,0,4,behind);
        sceGxmSetUniformDataF(vertex,v.cover,0,4,steps.data());
        const float moment[] = {float(batch.flip.first),float(batch.flip.second),batch.flip.blend};
        if (batch.mesh) sceGxmSetUniformDataF(vertex,v.flip,0,3,moment);
        sceGxmSetUniformDataF(fragment,s.mix[batch.two_tap][kind],0,4,mix);
        sceGxmSetFragmentTexture(context_,s.sampler[batch.two_tap][kind],&texture.gxm);
        return true;
}

bool Renderer::init_half_smoke(LogFn log) {
    auto& h = half_smoke_;
    if (h.target) return true;
    constexpr unsigned side = particles::HalfPlan::kSide;
    constexpr size_t bytes = size_t(side)*side*4;
    if (particle_video_room(free_particle_video()) < bytes) return false;
    h.plan.reserve(quads);
    const auto find = [](const Program& p, const char* name) { return sceGxmProgramFindParameterByName(p.gxm,name); };
    if (!load_program("particle_join_v","app0:shaders",true,&h.vertex,log) || !load_program("particle_join_f","app0:shaders",false,&h.pixels[0],log) ||
        !load_program("particle_clear_f","app0:shaders",false,&h.pixels[1],log) || !create_particle_vertices(h.vertex,&h.vs)) return false;
    h.wvp = find(h.vertex,"wvp");
    const auto* sampler = find(h.pixels[0],"tex");
    static const char* const constants[] = {"uOwn","uScene","uBehind","uShare"};
    for (int i = 0; i < 4; ++i) if (!(h.constant[i] = find(h.pixels[0],constants[i]))) return false;
    if (!h.wvp || !sampler) return false;
    h.unit = sceGxmProgramParameterGetResourceIndex(sampler);
    for (int i = 0; i < 2; ++i)
        if (sceGxmShaderPatcherCreateFragmentProgram(patcher_,h.pixels[i].id,SCE_GXM_OUTPUT_REGISTER_FORMAT_DECLARED,SCE_GXM_MULTISAMPLE_NONE,
                                                     nullptr,h.vertex.gxm,i ? &h.clear : &h.join) < 0) return false;
    if (particle_video_room(free_particle_video()) < bytes ||
        !alloc_block(&h.memory,bytes,SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW,
                     SCE_GXM_MEMORY_ATTRIB_READ | SCE_GXM_MEMORY_ATTRIB_WRITE,"me_half_smoke",log)) return false;
    std::memset(h.memory.base,0,h.memory.size);
    if (sceGxmTextureInitLinear(&h.picture,h.memory.base,SCE_GXM_TEXTURE_FORMAT_A8B8G8R8,side,side,1) < 0 ||
        sceGxmColorSurfaceInit(&h.surface,SCE_GXM_COLOR_FORMAT_A8B8G8R8,SCE_GXM_COLOR_SURFACE_LINEAR,SCE_GXM_COLOR_SURFACE_SCALE_NONE,
                               SCE_GXM_OUTPUT_REGISTER_SIZE_32BIT,side,side,side,h.memory.base) < 0) return false;
    sceGxmTextureSetMinFilter(&h.picture,SCE_GXM_TEXTURE_FILTER_LINEAR);
    sceGxmTextureSetMagFilter(&h.picture,SCE_GXM_TEXTURE_FILTER_LINEAR);
    sceGxmTextureSetUAddrMode(&h.picture,SCE_GXM_TEXTURE_ADDR_CLAMP);
    sceGxmTextureSetVAddrMode(&h.picture,SCE_GXM_TEXTURE_ADDR_CLAMP);
    SceGxmRenderTargetParams size{};
    size.width = size.height = side;
    size.scenesPerFrame = 1;
    size.multisampleMode = SCE_GXM_MULTISAMPLE_NONE;
    size.driverMemBlock = -1;
    if (sceGxmCreateRenderTarget(&size,&h.target) < 0) return h.target = nullptr, false;
    stats_.cdram_bytes += h.memory.size;
    return true;
}

// The quads of the parts, `quad` in the page of this frame: they empty a place of the picture, or put it into the frame.
void Renderer::draw_half_smoke(const SceGxmFragmentProgram* fs, size_t quad, const float wvp[16], const particles::HalfPart* part, const particles::Look* look) {
    const auto& h = half_smoke_;
    void* vertex = nullptr;
    sceGxmSetVertexProgram(context_,h.vs);
    sceGxmSetFragmentProgram(context_,fs);
    if (sceGxmReserveVertexDefaultUniformBuffer(context_,&vertex) < 0 || !vertex) return;
    sceGxmSetUniformDataF(vertex,h.wvp,0,16,wvp);
    if (part) {
        // The frame holds light times the exposure.
        const auto l = particles::half_look(*look,part->bright);
        const float own[] = {l.own[0]*exposure_,l.own[1]*exposure_,l.own[2]*exposure_}, share[] = {l.share,l.share_behind/exposure_,l.keep};
        void* fragment = nullptr;
        if (sceGxmReserveFragmentDefaultUniformBuffer(context_,&fragment) < 0 || !fragment) return;
        sceGxmSetUniformDataF(fragment,h.constant[0],0,3,own);
        sceGxmSetUniformDataF(fragment,h.constant[1],0,3,l.scene.data());
        sceGxmSetUniformDataF(fragment,h.constant[2],0,3,l.behind.data());
        sceGxmSetUniformDataF(fragment,h.constant[3],0,3,share);
        sceGxmSetFragmentTexture(context_,h.unit,&h.picture);
    }
    sceGxmDraw(context_,SCE_GXM_PRIMITIVE_TRIANGLES,SCE_GXM_INDEX_FORMAT_U16,static_cast<const uint16_t*>(particle_indices_.base)+6*quad,6);
    ++draw_calls_;
}

// A scene of its own, before the world. Without broad smoke in view there is none.
void Renderer::draw_smoke_picture(const particles::VisualFrame& frame, const float wvp[16]) {
    const auto& h = half_smoke_;
    if (h.plan.parts.empty()) return;
    const auto view_w = float(scene_target_ ? scene_width_ : width_), view_h = float(scene_target_ ? scene_height_ : height_);
    sceGxmBeginScene(context_,0,h.target,nullptr,nullptr,nullptr,&h.surface,nullptr);
    sceGxmSetCullMode(context_,SCE_GXM_CULL_NONE);
    sceGxmSetTwoSidedEnable(context_,SCE_GXM_TWO_SIDED_DISABLED);
    sceGxmSetFrontDepthFunc(context_,SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetFrontDepthWriteEnable(context_,SCE_GXM_DEPTH_WRITE_DISABLED);
    sceGxmSetVertexStream(context_,0,static_cast<uint8_t*>(particle_ring_.base)+(frame_index_&1u)*particle_page_);
    for (size_t i = 0; i < h.plan.parts.size(); ++i) {
        const auto& p = h.plan.parts[i];
        const auto& batch = frame.batches[p.batch];
        const auto it = particle_textures_.find(batch.material->texture);
        if (it == particle_textures_.end() || !it->second.texture.width) continue;  // draw_particle_looks leaves it out too
        // The place of the frame, at half its size, moved to the place in the picture.
        sceGxmSetViewport(context_,view_w*.25f+float(p.at_x-p.x),view_w*.25f,view_h*.25f+float(p.at_y-p.y),view_h*-.25f,.5f,.5f);
        sceGxmSetRegionClip(context_,SCE_GXM_REGION_CLIP_OUTSIDE,unsigned(p.at_x),unsigned(p.at_y),unsigned(p.at_x+p.w-1),unsigned(p.at_y+p.h-1));
        draw_half_smoke(h.clear,quads+i,wvp);
        sceGxmSetVertexProgram(context_,look_shaders_.vertex[0].vs);
        if (!bind_particle_look(batch,it->second.texture,wvp,kSmoke,p.bright)) break;
        sceGxmDraw(context_,SCE_GXM_PRIMITIVE_TRIANGLES,SCE_GXM_INDEX_FORMAT_U16,static_cast<const uint16_t*>(particle_indices_.base)+6*p.first,6*p.count);
        ++draw_calls_;
    }
    end_scene(GpuScene::Smoke);
}
#endif

void Renderer::prewarm_particle_textures() {
    // init_particles runs before the first particle frame: nothing on the GPU
    // samples the cache yet, so uploads need no retirement.
    std::vector<std::string> paths;
    if (std::FILE* file = std::fopen((particle_texture_dir_ + "/prewarm.txt").c_str(), "r")) {
        char line[256];
        while (paths.size() < prewarm_entries && std::fgets(line, sizeof line, file)) {
            std::string path(line);
            while (!path.empty() && std::isspace(static_cast<unsigned char>(path.back())))
                path.pop_back();
            if (!path.empty() && path[0] != '#') paths.push_back(path);
        }
        std::fclose(file);
    } else {
        paths.assign(std::begin(prewarm_core), std::end(prewarm_core));
    }
    const uint64_t start = sceKernelGetProcessTimeWide();
    size_t bytes = 0;
    unsigned loaded = 0, over = 0, failed = 0;
    std::vector<ParticleTexture*> warmed;
    for (const auto& path : paths) {
        auto& item = particle_textures_[path];
        if (item.texture.width || item.failed) continue;
        std::string error;
        if (item.header.levels.empty() &&
            !scan_vita_texture_chain(particle_texture_dir_ + "/" + path, &item.header, &error)) {
            // Same silent-after-first-log fallback as a frame admission.
            item.failed = true;
            ++failed;
            if (log_) log_(("render: particle texture " + particle_texture_dir_ + "/" + path +
                            " skipped: " + error).c_str());
            continue;
        }
        if (bytes + item.header.chain_bytes > prewarm_bytes) {
            ++over;
            continue;
        }
        admit_particle_texture(path);
        if (!item.texture.width) {
            ++failed;
            continue;
        }
        bytes += item.header.chain_bytes;
        ++loaded;
        warmed.push_back(&item);
    }
    // Unpinned: the frame LRU may reclaim them first if a fight needs room.
    for (auto* item : warmed) item->last_use = 0;
    if (log_) {
        char line[200];
        std::snprintf(line, sizeof line,
                      "render: particle prewarm %u/%u textures, %u B of %u B cache (cap %u), "
                      "%u over cap, %u failed, %.2f ms",
                      loaded, unsigned(paths.size()), unsigned(bytes), unsigned(texture_bytes),
                      unsigned(prewarm_bytes), over, failed,
                      double(sceKernelGetProcessTimeWide() - start) / 1000.0);
        log_(line);
    }
}

particles::VisualView Renderer::particle_view(const Camera& c) const {
    particles::VisualView view;
    const auto axes = camera_axes(c);  // with the roll of the wall run: the places on the screen must be those of the projection
    view.camera.origin = {c.x,c.y,c.z};
    view.camera.axes[0] = axes.forward;
    view.camera.axes[1] = axes.right;
    view.camera.axes[2] = axes.up;
    view.tan_half_vertical = std::tan(c.fov_y*.5f);
    view.aspect = float(width_)/float(height_);
    view.near = c.znear;
    view.far = c.zfar;
    view.width = unsigned(scene_target_ ? scene_width_ : width_);
    view.height = unsigned(scene_target_ ? scene_height_ : height_);
    return view;
}

void Renderer::prepare_particle_textures(const particles::VisualFrame& frame) {
#ifdef ME_VITA
    // Only a level publication may add pictures. A miss here skips the batch.
    (void)frame;
#else
    // Keep in-flight textures pinned as well. Admit the textures most
    // important to this frame first and keep them pinned through submission.
    auto& order = particle_upload_order_;
    order.clear();
    for (const auto& batch : frame.batches) order.push_back(&batch);
    std::stable_sort(order.begin(),order.end(),[](const auto* a,const auto* b) {
        return a->priority > b->priority;
    });
    for (const auto* batch : order) admit_particle_texture(batch->material->texture);
    order.clear();
#endif
}

void Renderer::admit_particle_texture(const std::string& relative_path) {
    if (relative_path.empty()) return;
#ifdef ME_VITA
    const bool pipeline = pipelined();
#else
    constexpr bool pipeline = false;
#endif
    auto& item = particle_textures_[relative_path];
    if (item.failed || item.last_use == frame_index_+1) return;
    item.last_use = frame_index_+1;
    if (item.texture.width) return;
    const std::string path = particle_texture_dir_ + "/" + relative_path;
    std::string error;
    if (item.header.levels.empty() && !scan_vita_texture_chain(path,&item.header,&error)) {
        item.failed = true;
        if (log_) log_(("render: particle texture " + path + " skipped: " + error).c_str());
        return;
    }
    const size_t need = item.header.chain_bytes;
    if (need > texture_bytes) {
        item.failed = true;
        if (log_) log_(("render: particle texture exceeds the arena: " + path).c_str());
        return;
    }
    if (!particle_texture_mem_.cache.base) {
        if (!alloc_block(&particle_texture_mem_.cache,texture_bytes,SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW,
                         SCE_GXM_MEMORY_ATTRIB_READ,"amr_particle_tex",log_)) {
            item.failed = true;
            return;
        }
        stats_.cdram_bytes += particle_texture_mem_.cache.size;
    }

    auto& resident = particle_resident_;
    resident.clear();
    for (auto& kv : particle_textures_)
        if (kv.second.texture.width) resident.push_back(&kv.second);
    std::sort(resident.begin(),resident.end(),[](const auto* a,const auto* b) {
        return a->offset < b->offset;
    });
    for (;;) {
        size_t offset = 0;
        bool hole = false;
        auto oldest = resident.end();
        for (auto it = resident.begin(); it != resident.end(); ++it) {
            const auto& used = **it;
            if (used.offset-offset >= need) {
                hole = true;
                break;
            }
            offset = used.offset+used.header.chain_bytes;
            if (PipelineSerial::evictable(used.last_use, frame_index_+1, finished_frames_, pipeline) &&
                (oldest == resident.end() || used.last_use < (*oldest)->last_use)) oldest = it;
        }
        if (hole || texture_bytes-offset >= need) {
            TextureData data;
            auto* dst = static_cast<uint8_t*>(particle_texture_mem_.cache.base)+offset;
            if (!read_vita_texture(path,&data,&error) || data.mips.empty() ||
                !upload_texture_chain(data,item.header,dst,need,nullptr,&item.texture,path.c_str(),log_)) {
                item.failed = true;
                item.texture = {};
                if (log_) log_(("render: particle texture upload skipped: " + path + " " + error).c_str());
            } else {
                item.offset = offset;
            }
            break;
        }
        if (oldest == resident.end()) {
#ifdef ME_VITA
            if (pipeline && frame_index_ > finished_frames_) {
                wait_serial(frame_index_);
                continue;
            }
#endif
            break;
        }
        (*oldest)->texture = {};
        resident.erase(oldest);
    }
    resident.clear();
}

void Renderer::draw_particles(const particles::VisualFrame& frame, const float wvp[16], bool probe) {
#ifdef ME_VITA
    if (look_shaders_.ready) {
        draw_particle_looks(frame,wvp,0);  // what is nearer than all glass and beams
        return;
    }
#endif
    const unsigned slot = frame_index_ & 1u;
    const size_t bytes = frame.vertices.size()*sizeof(ParticleVertex);
    if (!particle_ring_.base || bytes > particle_page_ || particle_slot_serial_[slot] > finished_frames_) return;
    auto* base = static_cast<uint8_t*>(particle_ring_.base)+slot*particle_page_;
    const uint64_t start = probe ? sceKernelGetProcessTimeWide() : 0;
    std::memcpy(base,frame.vertices.data(),bytes);
    if (probe) {
        particle_copy_us_ = sceKernelGetProcessTimeWide()-start;
        particle_probe_bytes_ = bytes;
        particle_probe_pixels_ = frame.pixels;
    }
    particle_slot_serial_[slot] = frame_index_+1;
    if (probe && frame.pixels == 0) return;
    sceGxmSetVertexProgram(context_,particle_vertex_program_);
    sceGxmSetCullMode(context_,SCE_GXM_CULL_NONE);
    sceGxmSetTwoSidedEnable(context_,SCE_GXM_TWO_SIDED_DISABLED);
    sceGxmSetFrontDepthFunc(context_,probe?SCE_GXM_DEPTH_FUNC_ALWAYS:SCE_GXM_DEPTH_FUNC_LESS_EQUAL);
    sceGxmSetFrontDepthWriteEnable(context_,SCE_GXM_DEPTH_WRITE_DISABLED);
    sceGxmSetVertexStream(context_,0,base);
    for (const auto& batch : frame.batches) {
        const unsigned shader = unsigned(batch.two_tap);
        const unsigned blend = unsigned(batch.material->blend);
        if (!batch.count) continue;
        const auto it = particle_textures_.find(batch.material->texture);
        if (it == particle_textures_.end() || !it->second.texture.width) {
            // Missing or not resident this frame: drawn without the batch. A
            // failed file already logged once on admission; log the first skip.
            if (!particle_skip_logged_ && log_) {
                particle_skip_logged_ = true;
                log_(("render: particle batch skipped, texture not resident: " +
                      batch.material->texture).c_str());
            }
            continue;
        }
        const auto* texture = &it->second.texture.gxm;
        const auto format = TextureFormat(it->second.header.format);
        const bool rgb_mask = blend != 1 && (format == TextureFormat::DXT1 || format == TextureFormat::G8);
        sceGxmSetFragmentProgram(context_,particle_fragment_programs_[shader][blend]);
        void* uniforms = nullptr;
        if (sceGxmReserveVertexDefaultUniformBuffer(context_,&uniforms) < 0) break;
        sceGxmSetUniformDataF(uniforms,particle_wvp_,0,16,wvp);
        const float tile[] = {1.f/float(batch.columns),1.f/float(batch.rows)};
        sceGxmSetUniformDataF(uniforms,particle_tile_,0,2,tile);
        if (sceGxmReserveFragmentDefaultUniformBuffer(context_,&uniforms) < 0) break;
        const float material[] = {blend==2 ? 1.f : 0.f, rgb_mask ? 1.f : 0.f, blend==1 ? 1.f : 0.f};
        sceGxmSetUniformDataF(uniforms,particle_material_[shader],0,3,material);
        sceGxmSetFragmentTexture(context_,particle_sampler_[shader],texture);
        sceGxmDraw(context_,SCE_GXM_PRIMITIVE_TRIANGLES,SCE_GXM_INDEX_FORMAT_U16,
                   static_cast<const uint16_t*>(particle_indices_.base)+6*batch.first,6*batch.count);
        ++draw_calls_;
        ++effect_batches_;
    }
}

} // namespace amr::vita
