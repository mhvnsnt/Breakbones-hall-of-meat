// The cheap way of the last passes that change the picture itself: a hit, a taser, a fast run (effects_cheap.flag). They
// read PostLut::direct, so nothing is scaled in the pixel; the lens is blurred in one small picture; a taser puts its
// clouds in one; a ring of the speed blur takes as many reads as its line is long.
#ifdef ME_VITA
#include <psp2/gxm.h>

#include <cstdlib>
#include <cstring>
#include <string>

#include "vita/render.h"
#include "vita/speed_mesh.h"

namespace amr { namespace vita {
namespace {
struct ScreenVertex { float x, y, z; uint16_t u, v; uint8_t unused[8]; };  // what tex_v reads
static_assert(sizeof(ScreenVertex) == 24);
}  // namespace

// After the full passes: it takes their pictures and meshes.
bool Renderer::create_cheap_grade(LogFn log) {
    using Pass = CheapGrade;
    const bool ready = [&] {
        if (!post_direct_ || (!hit_.target && !speed_.fs)) return false;
        const auto find = [](const Program& p, const char* name) { return sceGxmProgramFindParameterByName(p.gxm, name); };
        const auto vertex = [&](const char* name, const char* constant, Pass::Vertex& out) {
            if (!load_program(name, "app0:shaders", true, &out.program, log)) return false;
            const auto *place = find(out.program, "aPosition"), *texture = find(out.program, "aTexcoord");
            if (!place || !texture || !(out.constant = find(out.program, constant))) return false;
            SceGxmVertexAttribute inputs[2]{};
            inputs[0].format = SCE_GXM_ATTRIBUTE_FORMAT_F32;
            inputs[0].componentCount = 3;
            inputs[0].regIndex = uint16_t(sceGxmProgramParameterGetResourceIndex(place));
            inputs[1].offset = offsetof(ScreenVertex, u);
            inputs[1].format = SCE_GXM_ATTRIBUTE_FORMAT_F16;
            inputs[1].componentCount = 2;
            inputs[1].regIndex = uint16_t(sceGxmProgramParameterGetResourceIndex(texture));
            SceGxmVertexStream stream{};
            stream.stride = sizeof(ScreenVertex);
            stream.indexSource = SCE_GXM_INDEX_SOURCE_INDEX_16BIT;
            return sceGxmShaderPatcherCreateVertexProgram(patcher_, out.program.id, inputs, 2, &stream, 1, &out.vs) >= 0;
        };
        const bool hits = hit_.target, runs = speed_.fs, tasers = hits && hit_.taser.ready();
        if (hits && !vertex("taps_v", "uTap", cheap_grade_.taps)) return false;
        if (runs && !vertex("speed3_v", "uSpeed", cheap_grade_.three)) return false;
        const struct { const char* name; bool wanted; const Program* before; const char* constants[2]; const char* textures[4]; }
            programs[Pass::kPrograms] = {
            {"lens_taps_f", hits, &cheap_grade_.taps.program, {"uDepth", "uMost"}, {"tex", "depth"}},
            {"lens_blur_f", hits, &cheap_grade_.taps.program, {}, {"tex"}},
            {"lens_join_f", hits, &prog_tex_v_, {}, {"tex", "scene", "light"}},
            {"grade_hit_direct_f", hits, &hit_.vertex, {"uMix", "uGrey"}, {"tex", "postLut", "lens"}},
            {"grade_hit_bare_f", hits, &hit_.vertex, {"uMix", "uGrey"}, {"tex", "postLut"}},
            {"taser_field_f", tasers, &hit_.taser_vertex, {}, {"clouds"}},
            {"grade_taser_direct_f", tasers, &hit_.taser_vertex, {"uMix", "uGrey"}, {"tex", "postLut", "lens", "field"}},
            {"grade_speed_direct_f", runs, &speed_.vertex, {}, {"tex", "postLut"}},
            {"grade_speed3_direct_f", runs, &cheap_grade_.three.program, {}, {"tex", "postLut"}},
            {"light_speed_direct_f", runs && cheap_.ready, &speed_.vertex, {}, {"tex", "table", "light"}},
            {"light_speed3_direct_f", runs && cheap_.ready, &cheap_grade_.three.program, {}, {"tex", "table", "light"}},
            {"grade_direct_f", runs, &cheap_grade_.three.program, {}, {"tex", "postLut"}},
            {"grade_light_direct_f", runs && cheap_.ready, &cheap_grade_.three.program, {}, {"tex", "table", "light"}},
            {"light_speed_fog_f", runs && fog_.ready, &speed_.vertex, {}, {"tex", "table", "light"}},
            {"light_speed3_fog_f", runs && fog_.ready, &cheap_grade_.three.program, {}, {"tex", "table", "light"}},
            {"grade_light_fog_f", runs && fog_.ready, &cheap_grade_.three.program, {}, {"tex", "table", "light"}}};
        for (int i = 0; i < Pass::kPrograms; ++i) {
            const auto& from = programs[i];
            auto& p = cheap_grade_.programs[i];
            if (!from.wanted) continue;
            if (!load_program(from.name, "app0:shaders", false, &p.fragment, log)) return false;
            for (int k = 0; k < 2; ++k) if (from.constants[k] && !(p.constant[k] = find(p.fragment, from.constants[k]))) return false;
            for (int k = 0; k < 4; ++k) {
                if (!from.textures[k]) continue;
                const auto* sampler = find(p.fragment, from.textures[k]);
                if (!sampler) return false;
                p.unit[k] = sceGxmProgramParameterGetResourceIndex(sampler);
            }
            if (sceGxmShaderPatcherCreateFragmentProgram(patcher_, p.fragment.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
                    SCE_GXM_MULTISAMPLE_NONE, nullptr, from.before->gxm, &p.fs) < 0) return false;
        }
        if (hits) {
            constexpr int width = Pass::kWidth, height = Pass::kHeight;
            if (!alloc_block(&cheap_grade_.memory, size_t(width) * height * 4, SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW,
                             SCE_GXM_MEMORY_ATTRIB_READ | SCE_GXM_MEMORY_ATTRIB_WRITE, "me_cheap_lens", log)) return false;
            std::memset(cheap_grade_.memory.base, 0, cheap_grade_.memory.size);
            SceGxmRenderTargetParams size{};
            size.width = width;
            size.height = height;
            size.scenesPerFrame = 1;
            size.multisampleMode = SCE_GXM_MULTISAMPLE_NONE;
            size.driverMemBlock = -1;
            if (sceGxmTextureInitLinear(&cheap_grade_.lens, cheap_grade_.memory.base, SCE_GXM_TEXTURE_FORMAT_A8B8G8R8, width, height, 1) < 0 ||
                sceGxmCreateRenderTarget(&size, &cheap_grade_.target) < 0 ||
                sceGxmColorSurfaceInit(&cheap_grade_.surface, SCE_GXM_COLOR_FORMAT_A8B8G8R8, SCE_GXM_COLOR_SURFACE_LINEAR,
                    SCE_GXM_COLOR_SURFACE_SCALE_NONE, SCE_GXM_OUTPUT_REGISTER_SIZE_32BIT, width, height, width,
                    cheap_grade_.memory.base) < 0) return false;
            sceGxmTextureSetMinFilter(&cheap_grade_.lens, SCE_GXM_TEXTURE_FILTER_LINEAR);
            sceGxmTextureSetMagFilter(&cheap_grade_.lens, SCE_GXM_TEXTURE_FILTER_LINEAR);
            sceGxmTextureSetUAddrMode(&cheap_grade_.lens, SCE_GXM_TEXTURE_ADDR_CLAMP);
            sceGxmTextureSetVAddrMode(&cheap_grade_.lens, SCE_GXM_TEXTURE_ADDR_CLAMP);
        }
        return true;
    }();
    if (!ready) release_cheap_grade();
    cheap_grade_.ready = ready;
    if (log) log(ready ? "render: hits and fast runs the cheap way" : "render: hits and fast runs the full way, the cheap one was refused");
    return ready;
}

void Renderer::release_cheap_grade() {
    for (auto& p : cheap_grade_.programs) {
        if (p.fs) sceGxmShaderPatcherReleaseFragmentProgram(patcher_, p.fs);
        if (p.fragment.id) sceGxmShaderPatcherUnregisterProgram(patcher_, p.fragment.id);
        std::free(p.fragment.data);
    }
    for (auto* v : {&cheap_grade_.taps, &cheap_grade_.three}) {
        if (v->vs) sceGxmShaderPatcherReleaseVertexProgram(patcher_, v->vs);
        if (v->program.id) sceGxmShaderPatcherUnregisterProgram(patcher_, v->program.id);
        std::free(v->program.data);
    }
    if (cheap_grade_.target) sceGxmDestroyRenderTarget(cheap_grade_.target);
    free_block(&cheap_grade_.memory);
    cheap_grade_ = {};
}

// A fade and the picture of a death keep the full way, as they do for the added light.
bool Renderer::hit_is_cheap() const {
    return cheap_grade_.ready && hit_.seen && !(fade_.fs && screen_fade_.amount > 0.f) && !death_.shows(screen_fade_);
}

// The small pictures of a hit, and its grid for this pass and for the last one.
void Renderer::draw_cheap_lens() {
    auto* vertices = hit_.vertices[hit_.frame ^= 1];
    const bool tased = cheap_grade_.tased = hit_.now.taser > 0;
    HitGrid::fill(hit_.now, vertices, tased ? &hit_.taser : nullptr);
    const bool lens = hit_.now.lens();
    if (lens) {
        draw_cheap_grade_step(CheapGrade::kGather);
        draw_cheap_grade_step(CheapGrade::kBlur);
    }
    if (light_.seen) draw_cheap_grade_step(CheapGrade::kJoin);
    cheap_grade_.seen = light_.seen ? &hit_.picture[0] : lens ? &cheap_grade_.lens : nullptr;
    if (tased) draw_cheap_grade_step(CheapGrade::kField);
}

void Renderer::draw_cheap_grade_step(CheapGrade::Which which) {
    const bool gather = which == CheapGrade::kGather, blur = which == CheapGrade::kBlur, field = which == CheapGrade::kField;
    // kGather writes picture 1 and kBlur reads it; then kField can have it.
    sceGxmBeginScene(context_, 0, blur ? cheap_grade_.target : hit_.target, nullptr, nullptr, nullptr,
                     blur ? &cheap_grade_.surface : &hit_.surface[gather || field ? 1 : 0], nullptr);
    sceGxmSetDefaultRegionClipAndViewport(context_, blur ? CheapGrade::kWidth : kLightWidth, blur ? CheapGrade::kHeight : kLightHeight);
    sceGxmSetCullMode(context_, SCE_GXM_CULL_NONE);
    sceGxmSetTwoSidedEnable(context_, SCE_GXM_TWO_SIDED_DISABLED);
    sceGxmSetFrontDepthFunc(context_, SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetFrontDepthWriteEnable(context_, SCE_GXM_DEPTH_WRITE_DISABLED);
    const auto& p = cheap_grade_.programs[which];
    if (field) {
        set_taser_vertices();
        sceGxmSetFragmentTexture(context_, p.unit[0], &hit_.clouds);
    } else if (which == CheapGrade::kJoin) {
        sceGxmSetVertexProgram(context_, vertex_program_);
        set_identity_wvp();
        sceGxmSetFragmentTexture(context_, p.unit[0], hit_.now.lens() ? &cheap_grade_.lens : &hit_.black);
        sceGxmSetFragmentTexture(context_, p.unit[1], &scene_texture_);
        sceGxmSetFragmentTexture(context_, p.unit[2], light_texture());
    } else {
        sceGxmSetVertexProgram(context_, cheap_grade_.taps.vs);
        void* corners = nullptr;
        sceGxmReserveVertexDefaultUniformBuffer(context_, &corners);
        const float around[2] = {GlowTerms::tap / kLightWidth, GlowTerms::tap / kLightHeight};
        sceGxmSetUniformDataF(corners, cheap_grade_.taps.constant, 0, 2, gather ? hit_.lens.amount : around);
        sceGxmSetFragmentTexture(context_, p.unit[0], gather ? &scene_texture_ : &hit_.picture[1]);
    }
    sceGxmSetFragmentProgram(context_, p.fs);
    if (gather) {
        void* uniforms = nullptr;
        sceGxmReserveFragmentDefaultUniformBuffer(context_, &uniforms);
        sceGxmSetUniformDataF(uniforms, p.constant[0], 0, 4, hit_.lens.depth);
        sceGxmSetUniformDataF(uniforms, p.constant[1], 0, 2, hit_.lens.amount + 2);
        sceGxmSetFragmentTexture(context_, p.unit[1], &hit_.depth);
    }
    sceGxmSetVertexStream(context_, 0, field ? static_cast<const void*>(hit_.vertices[hit_.frame]) : upscale_vertices_);
    sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, field ? hit_.indices : ui_indices_, field ? HitGrid::corners : 6);
    ++draw_calls_;
    end_scene(gather ? GpuScene::CheapLens : blur ? GpuScene::CheapLensBlur : field ? GpuScene::TaserField : GpuScene::CheapLensJoin);
}

void Renderer::draw_cheap_hit() {
    const auto& p = cheap_grade_.programs[cheap_grade_.tased ? CheapGrade::kTaser : cheap_grade_.seen ? CheapGrade::kHit : CheapGrade::kHitBare];
    if (cheap_grade_.tased) set_taser_vertices();
    else sceGxmSetVertexProgram(context_, hit_.vs);
    sceGxmSetFragmentProgram(context_, p.fs);
    void* uniforms = nullptr;
    sceGxmReserveFragmentDefaultUniformBuffer(context_, &uniforms);
    const HitMix mix(hit_.now);
    sceGxmSetUniformDataF(uniforms, p.constant[0], 0, 2, mix.mix);
    sceGxmSetUniformDataF(uniforms, p.constant[1], 0, 3, mix.grey);
    sceGxmSetFragmentTexture(context_, p.unit[0], &scene_texture_);
    sceGxmSetFragmentTexture(context_, p.unit[1], &post_direct_texture_);
    if (cheap_grade_.tased || cheap_grade_.seen) sceGxmSetFragmentTexture(context_, p.unit[2], cheap_grade_.seen ? cheap_grade_.seen : &hit_.black);
    if (cheap_grade_.tased) sceGxmSetFragmentTexture(context_, p.unit[3], &hit_.picture[1]);
    sceGxmSetVertexStream(context_, 0, hit_.vertices[hit_.frame]);
    sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, hit_.indices, HitGrid::corners);
    ++draw_calls_;
}

// The rings around the middle, after the middle itself.
void Renderer::draw_cheap_rings() {
    constexpr unsigned ring = 6 * SpeedMesh::steps;
    const bool lit = light_.seen, fogged = lit && fog_.terms.seen();
    for (int i = 0; i < SpeedMesh::rings; ++i) {
        const int reads = SpeedMesh::reads(speed_.longest[i] * speed_.amount);
        const bool four = reads == 4;
        const auto& p = cheap_grade_.programs[four ? fogged ? CheapGrade::kFogSpeed : lit ? CheapGrade::kLightSpeed : CheapGrade::kSpeed
                                : reads == 3 ? fogged ? CheapGrade::kFogSpeed3 : lit ? CheapGrade::kLightSpeed3 : CheapGrade::kSpeed3
                                             : fogged ? CheapGrade::kFogSpeed1 : lit ? CheapGrade::kLightSpeed1 : CheapGrade::kSpeed1];
        // Not the vertex program of the middle for one read: the length of the line stands where the depth would be.
        const float amount = reads == 1 ? 0 : speed_.amount;
        sceGxmSetVertexProgram(context_, four ? speed_.vs : cheap_grade_.three.vs);
        sceGxmSetFragmentProgram(context_, p.fs);
        void* uniforms = nullptr;
        sceGxmReserveVertexDefaultUniformBuffer(context_, &uniforms);
        sceGxmSetUniformDataF(uniforms, four ? speed_.constant : cheap_grade_.three.constant, 0, 1, &amount);
        sceGxmSetFragmentTexture(context_, p.unit[0], &scene_texture_);
        sceGxmSetFragmentTexture(context_, p.unit[1], lit ? &cheap_.table_texture : &post_direct_texture_);
        if (lit) sceGxmSetFragmentTexture(context_, p.unit[2], light_texture());
        sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, speed_.indices + 3 * SpeedMesh::steps + ring * i, ring);
        ++draw_calls_;
    }
}
}}  // namespace amr::vita
#endif
