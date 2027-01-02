#ifdef ME_VITA
#include "vita/render.h"
#include "vita/scene_batch.h"
#include "core/me_beam.h"
#include <cstdlib>
#include <cstring>

namespace amr::vita {

bool Renderer::create_water(LogFn log) {
    auto& p = water_;
    if (!load_program("tex_water_v", "app0:shaders", true, &p.vertex, log)) return false;
    const auto vs = [&](const char* name) { return sceGxmProgramFindParameterByName(p.vertex.gxm, name); };
    p.matrix = vs("wvp");
    p.eye = vs("uEye");
    if (!p.matrix || !p.eye) return false;
    SceGxmVertexAttribute attrs[4]{};
    const char* names[] = {"aPosition", "aUV", "aNormal", "aSecond"};
    const unsigned offsets[] = {offsetof(SceneVertex,x),offsetof(SceneVertex,u),offsetof(SceneVertex,nx),offsetof(SceneVertex,u2)};
    for (int i = 0; i < 4; ++i) {
        const auto* a = vs(names[i]);
        if (!a) return false;
        attrs[i].regIndex = sceGxmProgramParameterGetResourceIndex(a);
        attrs[i].offset = offsets[i];
        attrs[i].format = i == 0 ? SCE_GXM_ATTRIBUTE_FORMAT_F32 : i == 2 ? SCE_GXM_ATTRIBUTE_FORMAT_U8N : SCE_GXM_ATTRIBUTE_FORMAT_F16;
        attrs[i].componentCount = (i & 1) ? 2 : 3;
    }
    SceGxmVertexStream stream{};
    stream.stride = sizeof(SceneVertex);
    stream.indexSource = SCE_GXM_INDEX_SOURCE_INDEX_16BIT;
    if (sceGxmShaderPatcherCreateVertexProgram(patcher_,p.vertex.id,attrs,4,&stream,1,&p.vs)<0) return false;
    SceGxmBlendInfo sum{};
    sum.colorMask = SCE_GXM_COLOR_MASK_ALL;
    sum.colorFunc = sum.alphaFunc = SCE_GXM_BLEND_FUNC_ADD;
    sum.colorSrc = sum.colorDst = sum.alphaSrc = sum.alphaDst = SCE_GXM_BLEND_FACTOR_ONE;
    const char* images[] = {"foam","maskE","maskC","maskB","maskA"};
    const char* pans[] = {"uFirst","uSecond","uE","uC","uB","uA"};
    for (int i = 0; i < 6; ++i)
        if (!(p.pan[i] = vs(pans[i]))) return false;
    for (int pass = 0; pass < 2; ++pass) {
        auto& f = p.fragment[pass];
        if (!load_program(pass ? "tex_water_distort_f" : "tex_water_f", "app0:shaders", false, &f, log)) return false;
        const auto find = [&](const char* name) { return sceGxmProgramFindParameterByName(f.gxm, name); };
        if (!pass && !(p.color = find("uColor"))) return false;
        if (!(p.opacity[pass] = find("uOpacity"))) return false;
        for (int i = pass; i < 5; ++i) {
            const auto* sampler = find(images[i]);
            if (!sampler) return false;
            p.unit[pass][i] = sceGxmProgramParameterGetResourceIndex(sampler);
        }
        const auto format = pass ? SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4 : SCE_GXM_OUTPUT_REGISTER_FORMAT_DECLARED;
        if (sceGxmShaderPatcherCreateFragmentProgram(patcher_,f.id,format,SCE_GXM_MULTISAMPLE_NONE,
                                                    pass ? &sum : nullptr,p.vertex.gxm,&p.fs[pass]) < 0) return false;
    }
    return true;
}

bool Renderer::bind_water(const SceneMaterial& material, const float* wvp, const float* delta,
                          const Camera& camera, bool displace) {
    const auto& p = water_;
    const auto& sheet = *material.surface->water;
    const float opacity = material.opacity();
    if (!opacity || !p.fs[displace]) return false;
    for (int id : sheet.image) if (size_t(id) >= textures_.size()) return false;
    sceGxmSetVertexProgram(context_,p.vs);
    sceGxmSetFragmentProgram(context_,p.fs[displace]);
    void *vs = nullptr, *fs = nullptr;
    if (sceGxmReserveVertexDefaultUniformBuffer(context_,&vs) < 0 || !vs ||
        sceGxmReserveFragmentDefaultUniformBuffer(context_,&fs) < 0 || !fs) return false;
    me::beam::V3 eye{camera.x, camera.y, camera.z};
    float moved[16];
    if (delta) {
        scene_matrix_multiply(wvp, delta, moved);
        eye = me::beam::eye_before(delta, eye);
    }
    sceGxmSetUniformDataF(vs,p.matrix,0,16,delta ? moved : wvp);
    sceGxmSetUniformDataF(vs,p.eye,0,3,eye.data());
    for (int i = int(displace); i < 5; ++i) {
        // Other materials can still decode this shared image in their shader.
        SceGxmTexture image = textures_[size_t(sheet.image[i])].gxm;
        if (sceGxmTextureSetGammaMode(&image, SCE_GXM_TEXTURE_GAMMA_BGR) < 0 ||
            sceGxmSetFragmentTexture(context_, p.unit[displace][i], &image) < 0) return false;
    }
    for (int i = int(displace)*2; i < 6; ++i)
        sceGxmSetUniformDataF(vs,p.pan[i],0,4,sheet.at(i,float(surface_time_)).data());
    sceGxmSetUniformDataF(fs,p.opacity[displace],0,1,&opacity);
    if (!displace) {
        const float color[] = {sheet.color[0],sheet.color[1],sheet.color[2],exposure_};
        sceGxmSetUniformDataF(fs,p.color,0,4,color);
    }
    return true;
}

bool Renderer::create_motion(LogFn log) {
    for (int vc=0;vc<2;++vc) {
        auto& m=motion_[vc];
        if (!load_program(vc ? "tex_move_vc_v" : "tex_move_lit_v","app0:shaders",true,&m.program,log)) return false;
        const auto find=[&](const char* name){ return sceGxmProgramFindParameterByName(m.program.gxm,name); };
        m.matrix=find("wvp");
        m.u=find("uRowU");
        m.v=find("uRowV");
        if (vc) m.emission=find("uEmission");
        if (!m.matrix || !m.u || !m.v || (vc && !m.emission)) return false;
        SceGxmVertexAttribute a[3]{};
        for (int i=0;i<3;++i) {
            const auto* p=find(i==0 ? "aPosition" : i==1 ? "aTexcoord" : vc ? "aColor" : "aLightmap");
            if (!p) return false;
            a[i].offset=i==0 ? 0 : i==1 ? 12 : 16;
            a[i].format=i==1 || (i==2 && vc) ? SCE_GXM_ATTRIBUTE_FORMAT_F16 : SCE_GXM_ATTRIBUTE_FORMAT_F32;
            a[i].componentCount=i==0 ? 3 : i==2 && vc ? 4 : 2;
            a[i].regIndex=sceGxmProgramParameterGetResourceIndex(p);
        }
        SceGxmVertexStream stream{};
        stream.stride=sizeof(SceneVertex);
        stream.indexSource=SCE_GXM_INDEX_SOURCE_INDEX_16BIT;
        if (sceGxmShaderPatcherCreateVertexProgram(patcher_,m.program.id,a,3,&stream,1,&m.vs)<0) return false;
    }
    return true;
}

void Renderer::move_surface(MotionUniforms& last, const SurfaceMotion& motion, bool vertex, float emission, const float* wvp, int mover) {
    ++surface_counts_.moving;
    if (last.matches(motion, mover, emission)) return;
    last = {};
    const auto& shader=motion_[vertex];
    void* buffer=nullptr;
    if (sceGxmReserveVertexDefaultUniformBuffer(context_,&buffer)<0 || !buffer) return;
    float moved[16];
    if (mover>=0) scene_matrix_multiply(wvp,tables_.movers()[size_t(mover)].delta,moved);
    const auto rows=motion.rows(surface_time_);
    sceGxmSetUniformDataF(buffer,shader.matrix,0,16,mover>=0 ? moved : wvp);
    sceGxmSetUniformDataF(buffer,shader.u,0,4,rows.data());
    sceGxmSetUniformDataF(buffer,shader.v,0,4,rows.data()+4);
    if (vertex) sceGxmSetUniformDataF(buffer,shader.emission,0,1,&emission);
    ++surface_counts_.move_uploads;
    last = {&motion, mover, emission};
}

// The stream keeps movers outside its spatial tree and expands the static
// frustum for camera reuse. Test the entire source group against the actual
// projection. It also covers LOD changes pending in the upload queue.
bool Renderer::surface_visible(size_t index, int mover, const float* wvp) {
    if (!lod_options_.enabled) return true;
    const auto source = levels_ ? levels_->source(index) : std::make_pair(&lod_stream_, index);
    const auto& box = source.first->group_box(source.second);
    if (mover < 0) return scene_bounds_visible(box, wvp);
    float moved[16];
    scene_matrix_multiply(wvp, tables_.movers()[size_t(mover)].delta, moved);
    return scene_bounds_visible(box, moved);
}

// Load on material publication. Only a visible field submits the two extra scenes.
// A separate render target leaves the ordinary world's scenesPerFrame and memory unchanged.
bool Renderer::create_distortion() {
    auto& d=bend_;
    if (d.attempted) return d.target!=nullptr;
    d.attempted=true;
    if (!load_program("distort_add_v","app0:shaders",true,&d.vertex,log_) ||
        !load_program("particle_clear_f","app0:shaders",false,&d.zero,log_) ||
        !load_program("distort_add_f","app0:shaders",false,&d.add,log_) ||
        !load_program("distort_apply_f","app0:shaders",false,&d.apply,log_)) return false;
    const auto sampler=[](const Program& prog,const char* name,unsigned& unit){
        const auto* p=sceGxmProgramFindParameterByName(prog.gxm,name);
        if (!p) return false;
        unit=sceGxmProgramParameterGetResourceIndex(p);
        return true;
    };
    const auto vs=[&](const char* name){ return sceGxmProgramFindParameterByName(d.vertex.gxm,name); };
    const auto* position=vs("aPosition");
    const auto* texcoord=vs("aTexcoord");
    d.matrix=vs("wvp");
    d.uv=vs("uField");
    d.scale=sceGxmProgramFindParameterByName(d.add.gxm,"uScale");
    if (!position || !texcoord || !d.matrix || !d.uv || !d.scale || !sampler(d.add,"field",d.field) || !sampler(d.apply,"scene",d.scene) ||
        !sampler(d.apply,"offsets",d.offsets)) return false;
    SceGxmVertexAttribute attrs[2]{};
    attrs[0].regIndex=sceGxmProgramParameterGetResourceIndex(position);
    attrs[0].offset=offsetof(SceneVertex,x);
    attrs[0].format=SCE_GXM_ATTRIBUTE_FORMAT_F32;
    attrs[0].componentCount=3;
    attrs[1].regIndex=sceGxmProgramParameterGetResourceIndex(texcoord);
    attrs[1].offset=offsetof(SceneVertex,u);
    attrs[1].format=SCE_GXM_ATTRIBUTE_FORMAT_F16;
    attrs[1].componentCount=2;
    SceGxmVertexStream stream{};
    stream.stride=sizeof(SceneVertex);
    stream.indexSource=SCE_GXM_INDEX_SOURCE_INDEX_16BIT;
    if (sceGxmShaderPatcherCreateVertexProgram(patcher_,d.vertex.id,attrs,2,&stream,1,&d.vs)<0) return false;
    SceGxmBlendInfo blend{};
    blend.colorMask=SCE_GXM_COLOR_MASK_ALL;
    blend.colorFunc=blend.alphaFunc=SCE_GXM_BLEND_FUNC_ADD;
    blend.colorSrc=blend.colorDst=blend.alphaSrc=blend.alphaDst=SCE_GXM_BLEND_FACTOR_ONE;
    if (sceGxmShaderPatcherCreateFragmentProgram(patcher_,d.add.id,SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
            SCE_GXM_MULTISAMPLE_NONE,&blend,d.vertex.gxm,&d.accumulate)<0 ||
        sceGxmShaderPatcherCreateFragmentProgram(patcher_,d.zero.id,SCE_GXM_OUTPUT_REGISTER_FORMAT_DECLARED,
            SCE_GXM_MULTISAMPLE_NONE,nullptr,prog_tex_v_.gxm,&d.clear)<0 ||
        sceGxmShaderPatcherCreateFragmentProgram(patcher_,d.apply.id,SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
            SCE_GXM_MULTISAMPLE_NONE,nullptr,prog_tex_v_.gxm,&d.resolve)<0) return false;
    if (!create_distortion_bank(d.bank[0])) {
        if (log_) log_("render: distortion disabled, intermediate targets unavailable");
        return false;
    }
    SceGxmRenderTargetParams params{};
    params.width=scene_width_;
    params.height=scene_height_;
    params.scenesPerFrame=2;
    params.multisampleMode=SCE_GXM_MULTISAMPLE_NONE;
    params.driverMemBlock=-1;
    if (sceGxmCreateRenderTarget(&params,&d.target)<0) {
        release_distortion_bank(d.bank[0]);
        d.target=nullptr;
        return false;
    }
    return true;
}

void Renderer::release_distortion_bank(DistortionPass::Bank& bank) {
    for (auto* block : {&bank.opaque.block, &bank.sum.block, &bank.fields}) {
        if (block->uid >= 0) stats_.user_bytes -= block->size;
        free_block(block);
    }
    bank = {};
}

bool Renderer::create_distortion_bank(DistortionPass::Bank& d) {
    const auto rollback=[&] {
        free_block(&d.opaque.block);
        free_block(&d.sum.block);
        free_block(&d.fields);
        return false;
    };
    const unsigned w=scene_width_, h=scene_height_;
    for (auto* p : {&d.opaque,&d.sum}) {
        if (!alloc_block(&p->block,w*h*4,SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
                         SCE_GXM_MEMORY_ATTRIB_READ|SCE_GXM_MEMORY_ATTRIB_WRITE,"distortion",log_)) return rollback();
        if (sceGxmColorSurfaceInit(&p->color,SCE_GXM_COLOR_FORMAT_A8B8G8R8,SCE_GXM_COLOR_SURFACE_LINEAR,
                SCE_GXM_COLOR_SURFACE_SCALE_NONE,SCE_GXM_OUTPUT_REGISTER_SIZE_32BIT,w,h,w,p->block.base)<0 ||
            sceGxmTextureInitLinear(&p->texture,p->block.base,SCE_GXM_TEXTURE_FORMAT_A8B8G8R8,w,h,1)<0) return rollback();
        sceGxmTextureSetMinFilter(&p->texture,SCE_GXM_TEXTURE_FILTER_LINEAR);
        sceGxmTextureSetMagFilter(&p->texture,SCE_GXM_TEXTURE_FILTER_LINEAR);
        sceGxmTextureSetUAddrMode(&p->texture,SCE_GXM_TEXTURE_ADDR_CLAMP);
        sceGxmTextureSetVAddrMode(&p->texture,SCE_GXM_TEXTURE_ADDR_CLAMP);
    }
    if (!alloc_block(&d.fields,distortion_fields*SurfaceEffect::bytes,SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
                     SCE_GXM_MEMORY_ATTRIB_READ,"surface_fields",log_)) return rollback();
    stats_.user_bytes+=d.opaque.block.size+d.sum.block.size+d.fields.size;
    return true;
}

void Renderer::draw_distortion(const std::vector<SceneDraw>& draws,const Camera& camera,const float* wvp,SceGxmCullMode front,bool wide) {
    auto& d=bend_;
    auto& bank=d.bank[d.active];
    sceGxmMidSceneFlush(context_,SCE_GXM_MEMORY_ATTRIB_READ,nullptr,nullptr);
    end_scene(GpuScene::Opaque);
    auto depth=scene_depth_;
    sceGxmDepthStencilSurfaceSetForceLoadMode(&depth,SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_ENABLED);
    const auto begin=[&](SceGxmRenderTarget* target,SceGxmColorSurface* color,SceGxmDepthStencilSurface* z){
        sceGxmBeginScene(context_,0,target,nullptr,nullptr,nullptr,color,z);
        sceGxmSetDefaultRegionClipAndViewport(context_,unsigned(scene_width_),unsigned(scene_height_));
        sceGxmSetFrontDepthFunc(context_,SCE_GXM_DEPTH_FUNC_ALWAYS);
        sceGxmSetFrontDepthWriteEnable(context_,SCE_GXM_DEPTH_WRITE_DISABLED);
        sceGxmSetTwoSidedEnable(context_,SCE_GXM_TWO_SIDED_DISABLED);
        sceGxmSetCullMode(context_,SCE_GXM_CULL_NONE);
        sceGxmSetVertexProgram(context_,vertex_program_);
        set_identity_wvp();
        sceGxmSetVertexStream(context_,0,upscale_vertices_);
    };
    const auto quad=[&]{
        sceGxmDraw(context_,SCE_GXM_PRIMITIVE_TRIANGLES,SCE_GXM_INDEX_FORMAT_U16,clear_indices_,6);
        ++draw_calls_;
        sceGxmSetFrontDepthFunc(context_,SCE_GXM_DEPTH_FUNC_LESS_EQUAL);
    };
    // Both passes load opaque depth. The accumulation pass only tests
    // depth, with writes disabled and stencil kept. Leave the original
    // store policy in place for translucency and post-processing.
    auto read_only = depth;
    sceGxmDepthStencilSurfaceSetForceStoreMode(&read_only, SCE_GXM_DEPTH_STENCIL_FORCE_STORE_DISABLED);
    begin(d.target,&bank.sum.color,&read_only);
    // The smoke clear also writes four zero bytes, without a sampler or a tint.
    sceGxmSetFragmentProgram(context_,d.clear);
    quad();
    // The selected bank has retired. Only adjacent draws with the same
    // field can reuse its sampler and constants. Movers only change the VP.
    const SurfaceEffect* bound = nullptr;
    int previous_mover = -2;
    const SurfaceEffect* fields[distortion_fields]{};
    unsigned used=0;
    for (const auto& entry : d.draws) {
        const auto& draw=draws[entry.index];
        const auto* mat=tables_.picture(draw).material;
        const auto& effect=*mat->surface;
        if (effect.water) {
            const float* delta = entry.mover < 0 ? nullptr : tables_.movers()[size_t(entry.mover)].delta;
            bound = nullptr;
            previous_mover = -2;
            if (!bind_water(*mat, wvp, delta, camera, true)) continue;
        } else if (!same_field(bound, effect, d.draws.size())) {
            sceGxmSetVertexProgram(context_, d.vs);
            previous_mover = -2;  // A new field also changes vertex uniforms.
            sceGxmSetFragmentProgram(context_, d.accumulate);
            bound = nullptr;
            unsigned i=0;
            while (i<used && fields[i]!=&effect) ++i;
            if (i==distortion_fields) continue;
            auto* data=static_cast<uint8_t*>(bank.fields.base)+i*SurfaceEffect::bytes;
            if (i==used) {
                fields[used++]=&effect;
                if (bank.uploads.upload(i, mat->surface)) {
                    std::memcpy(data,effect.field.data(),SurfaceEffect::bytes);
                    ++surface_counts_.field_uploads;
                }
            }
            SceGxmTexture field{};
            if (sceGxmTextureInitLinear(&field,data,SCE_GXM_TEXTURE_FORMAT_U8U8_00GR,SurfaceEffect::side,SurfaceEffect::side,1)<0) continue;
            sceGxmTextureSetMagFilter(&field,SCE_GXM_TEXTURE_FILTER_LINEAR);
            sceGxmTextureSetMinFilter(&field,SCE_GXM_TEXTURE_FILTER_LINEAR);
            sceGxmTextureSetUAddrMode(&field,SCE_GXM_TEXTURE_ADDR_REPEAT);
            sceGxmTextureSetVAddrMode(&field,SCE_GXM_TEXTURE_ADDR_REPEAT);
            sceGxmSetFragmentTexture(context_,d.field,&field);
            void* buffer=nullptr;
            if (sceGxmReserveFragmentDefaultUniformBuffer(context_,&buffer)<0 || !buffer) continue;
            sceGxmSetUniformDataF(buffer,d.scale,0,1,&effect.scale);
            ++surface_counts_.field_binds;
        }
        if (!effect.water) bound = &effect;
        if (!effect.water && entry.mover != previous_mover) {
            float moved[16];
            if (entry.mover>=0) scene_matrix_multiply(wvp,tables_.movers()[size_t(entry.mover)].delta,moved);
            void* buffer=nullptr;
            if (sceGxmReserveVertexDefaultUniformBuffer(context_,&buffer)<0 || !buffer) continue;
            sceGxmSetUniformDataF(buffer,d.matrix,0,16,entry.mover>=0 ? moved : wvp);
            sceGxmSetUniformDataF(buffer,d.uv,0,4,effect.sample(surface_time_).data());
            previous_mover = entry.mover;
            ++surface_counts_.matrices;
        }
        sceGxmSetCullMode(context_,mat->flags & kMaterialTwoSided ? SCE_GXM_CULL_NONE : front);
        sceGxmSetVertexStream(context_,0,static_cast<uint8_t*>(vertex_base_)+size_t(draw.first_vertex)*sizeof(SceneVertex));
        const void* indices=wide ? static_cast<const void*>(static_cast<uint32_t*>(index_mem_.base)+draw.first_index)
                                 : static_cast<const void*>(index_base_+draw.first_index);
        sceGxmDraw(context_,SCE_GXM_PRIMITIVE_TRIANGLES,wide ? SCE_GXM_INDEX_FORMAT_U32 : SCE_GXM_INDEX_FORMAT_U16,indices,draw.index_count);
        ++surface_counts_.field_draws;
        ++draw_calls_;
    }
    sceGxmMidSceneFlush(context_,SCE_GXM_MEMORY_ATTRIB_READ,nullptr,nullptr);
    end_scene(GpuScene::Distortion);
    begin(scene_target_,&scene_color_,&depth);
    sceGxmSetFragmentProgram(context_,d.resolve);
    sceGxmSetFragmentTexture(context_,d.scene,&bank.opaque.texture);
    sceGxmSetFragmentTexture(context_,d.offsets,&bank.sum.texture);
    quad();
    sceGxmSetFrontDepthWriteEnable(context_,SCE_GXM_DEPTH_WRITE_ENABLED);
}

void Renderer::release_surfaces() {
    auto& d=bend_;
    if (d.target) sceGxmDestroyRenderTarget(d.target);
    for (auto* fs : water_.fs) if (fs) sceGxmShaderPatcherReleaseFragmentProgram(patcher_,fs);
    if (water_.vs) sceGxmShaderPatcherReleaseVertexProgram(patcher_,water_.vs);
    for (auto* p : {&water_.vertex, &water_.fragment[0], &water_.fragment[1]}) {
        if (p->id) sceGxmShaderPatcherUnregisterProgram(patcher_,p->id);
        std::free(p->data);
    }
    water_ = {};
    if (d.vs) sceGxmShaderPatcherReleaseVertexProgram(patcher_,d.vs);
    for (auto* fs : {d.accumulate,d.resolve,d.clear}) if (fs) sceGxmShaderPatcherReleaseFragmentProgram(patcher_,fs);
    for (auto& m : motion_) if (m.vs) sceGxmShaderPatcherReleaseVertexProgram(patcher_,m.vs);
    for (auto* p : {&motion_[0].program,&motion_[1].program,&d.vertex,&d.add,&d.apply,&d.zero}) {
        if (p->id) sceGxmShaderPatcherUnregisterProgram(patcher_,p->id);
        std::free(p->data);
    }
    for (auto& bank : d.bank) release_distortion_bank(bank);
    d={};
    for (auto& m : motion_) m={};
}
} // namespace amr::vita
#endif
