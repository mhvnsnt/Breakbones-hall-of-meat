// uber_post.flag only. The fragment program key is haze | bloom << 1 | flash << 2 | layer_index << 3.
// tools/uber_shaders.py generates the straight-line Cg programs and the compiler list.
#ifdef ME_VITA
#include "vita/render.h"
#include <cstdio>
#include <cstdlib>

namespace amr::vita {
bool Renderer::load_uber(UberPass::Step& step, const char* name, const SceGxmProgram* vertex,
                         const char* const* constants, const char* const* samplers, LogFn log, bool veil) {
    auto& p = step.program;
    if (!load_program(name, "app0:shaders", false, &p, log)) return false;
    for (int i = 0; constants && constants[i]; ++i)
        step.constants[i] = sceGxmProgramFindParameterByName(p.gxm, constants[i]);
    for (int i = 0; samplers && samplers[i]; ++i)
        if (const auto* u = sceGxmProgramFindParameterByName(p.gxm, samplers[i]))
            step.units[i] = int(sceGxmProgramParameterGetResourceIndex(u));
    SceGxmBlendInfo mask{};
    mask.colorMask = SCE_GXM_COLOR_MASK_A;
    return sceGxmShaderPatcherCreateFragmentProgram(patcher_, p.id,
        veil ? SCE_GXM_OUTPUT_REGISTER_FORMAT_DECLARED : SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
        SCE_GXM_MULTISAMPLE_NONE, &step == &uber_.mask ? &mask : nullptr, vertex, &step.fs) >= 0;
}

bool Renderer::create_uber(LogFn log) {
    if (!uber_post || !cheap_.ready) return false;
    // The existing direct programs already match the swizzled table. Keep that
    // pair intact on failure and let the existing separate passes draw the frame.
    const auto previous_error = error_;
    const auto previous_bytes = stats_.shader_bytes;
    const auto fail = [&] {
        release_uber();
        error_ = previous_error;
        stats_.shader_bytes = previous_bytes;
        if (log) log("render: optional post shaders unavailable, using separate light and overlay passes");
        return false;
    };
    static const char* const constants[] = {"uCode", "uHaze", "uHigh", "uColor", "uSlope", "uDepth",
                                             "uEnds", "uLight", "uRing", "uDim", nullptr};
    static const char* const samplers[] = {"depth", "glow", "tex", nullptr};
    static const char* const edge[] = {"uEdge", nullptr};
    static const char* const world[] = {"uWorld", nullptr};
    static const char* const flare[] = {"tex", "other", nullptr};
    static const char* const grade[] = {"tex", "table", "light", "glass", nullptr};
    static const char* const much[] = {"uMuch", nullptr};
    if (bloom && (!load_uber(uber_.light[0], "uber_glow_f", cheap_.taps_vertex.gxm, edge, flare, log) ||
                  !load_uber(uber_.mask, "uber_mask_f", prog_tex_v_.gxm, world, nullptr, log))) return fail();
    char name[48];
    for (unsigned i = 1; i < 32; ++i) {
        if (bool(i & 2) != bloom || ((i & 1) && !sun_haze) || ((i & 4) && !charged_.ready) ||
            (i >= 8 && !fog_.ready)) continue;
        std::snprintf(name, sizeof name, "light_uber_240_%u_f", i);
        if (!load_uber(uber_.light[i], name, i & 1 ? cheap_.mesh_vertex.gxm : prog_tex_v_.gxm,
                       constants, samplers, log)) return fail();
    }
    if (flares_.vs)
        for (int i = 0; i < 2; ++i)
            if (!load_uber(uber_.veil[i], i ? "uber_tex_flare_two_f" : "uber_tex_flare_f",
                           flares_.vertex.gxm, constants, flare, log, true)) return fail();
    if (over_.falls && !fall_vertex("uber_over_v", uber_.vertex, &uber_.vs, log)) return fail();
    for (unsigned i : {1u, 2u, 3u, 5u, 6u, 7u}) {
        if (((i & 1) && !over_.falls) || ((i & 2) && !over_.scopes)) continue;
        std::snprintf(name, sizeof name, "uber_over_%u_f", i);
        if (!load_uber(uber_.over[i], name, i & 1 ? uber_.vertex.gxm : prog_tex_v_.gxm, much, grade, log)) return fail();
    }
    uber_.ready = true;
    return true;
}

void Renderer::release_uber() {
    const auto drop = [&](UberPass::Step& s) {
        if (s.fs) sceGxmShaderPatcherReleaseFragmentProgram(patcher_, s.fs);
        if (s.program.id) sceGxmShaderPatcherUnregisterProgram(patcher_, s.program.id);
        std::free(s.program.data);
        s = {};
    };
    for (auto& step : uber_.light) drop(step);
    for (auto& step : uber_.veil) drop(step);
    for (auto& step : uber_.over) drop(step);
    drop(uber_.mask);
    if (uber_.vs) sceGxmShaderPatcherReleaseVertexProgram(patcher_, uber_.vs);
    if (uber_.vertex.id) sceGxmShaderPatcherUnregisterProgram(patcher_, uber_.vertex.id);
    std::free(uber_.vertex.data);
    uber_.vertex = {};
    uber_.vs = nullptr;
    uber_.ready = uber_.folded = uber_.sky_mask = false;
    uber_.key = 0;
}

// Classify the final depth in tile memory. There is no sky material bit in a VSC draw, and the same
// shaders draw sky, masked surfaces and transparent objects. Complementary tests write only alpha.
void Renderer::draw_sky_mask() {
    const auto& p = uber_.mask;
    const float z = 2.f * light_.glare.edge[3] - 1.f;
    const float plane[16] = {1,0,0,0, 0,1,0,0, 0,0,z,0, 0,0,0,1};
    sceGxmSetVertexProgram(context_, vertex_program_);
    set_vertex_matrix(plane);
    sceGxmSetFragmentProgram(context_, p.fs);
    sceGxmSetVertexStream(context_, 0, clear_vertices_);
    sceGxmSetCullMode(context_, SCE_GXM_CULL_NONE);
    sceGxmSetTwoSidedEnable(context_, SCE_GXM_TWO_SIDED_DISABLED);
    sceGxmSetFrontDepthWriteEnable(context_, SCE_GXM_DEPTH_WRITE_DISABLED);
    for (const float world : {0.f, 1.f}) {
        sceGxmSetFrontDepthFunc(context_, world ? SCE_GXM_DEPTH_FUNC_GREATER_EQUAL : SCE_GXM_DEPTH_FUNC_LESS);
        void* data = nullptr;
        sceGxmReserveFragmentDefaultUniformBuffer(context_, &data);
        sceGxmSetUniformDataF(data, p.constants[0], 0, 1, &world);
        sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, clear_indices_, 6);
        ++draw_calls_;
    }
}

void Renderer::draw_uber() {
    const auto& p = uber_.light[uber_.key];
    const bool haze = light_.haze.seen;
    sceGxmBeginScene(context_, 0, light_.target, nullptr, nullptr, nullptr, &light_.surface[0], nullptr);
    sceGxmSetDefaultRegionClipAndViewport(context_, kLightWidth, kLightHeight);
    sceGxmSetCullMode(context_, SCE_GXM_CULL_NONE);
    sceGxmSetTwoSidedEnable(context_, SCE_GXM_TWO_SIDED_DISABLED);
    sceGxmSetFrontDepthFunc(context_, SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetFrontDepthWriteEnable(context_, SCE_GXM_DEPTH_WRITE_DISABLED);
    sceGxmSetVertexProgram(context_, haze ? cheap_.mesh_vs : vertex_program_);
    sceGxmSetFragmentProgram(context_, p.fs);
    void* data = nullptr;
    sceGxmReserveFragmentDefaultUniformBuffer(context_, &data);
    const auto set = [&](int i, unsigned n, const float* values) {
        if (p.constants[i]) sceGxmSetUniformDataF(data, p.constants[i], 0, n, values);
    };
    static constexpr float plain[2] = {1, 0};
    set(0, 2, cheap_.direct ? LightTable::code : plain);
    if (haze) {
        const SunHazeMesh mesh(light_.haze);
        void* v = nullptr;
        sceGxmReserveVertexDefaultUniformBuffer(context_, &v);
        sceGxmSetUniformDataF(v, cheap_.corner[0], 0, 4, light_.haze.ray);
        sceGxmSetUniformDataF(v, cheap_.corner[1], 0, 3, light_.haze.sun);
        sceGxmSetUniformDataF(v, cheap_.corner[2], 0, 4, mesh.angle);
        sceGxmSetUniformDataF(v, cheap_.corner[3], 0, 2, mesh.way);
        set(1, 2, mesh.depth);
        set(2, 3, mesh.high);
        set(3, 3, mesh.color);
    } else set_identity_wvp();
    const auto& fog = fog_.terms;
    if (fog.seen()) {
        set(4, 3, fog.slope);
        set(5, 3, fog.depth);
        set(6, 4 * fog.layers(), fog.ends[0]);
        set(7, 4 * fog.layers(), fog.light[0]);
    }
    if (charged_.terms.seen()) {
        set(8, 4, charged_.terms.ring);
        set(9, 3, charged_.terms.low);
    }
    const SceGxmTexture* textures[] = {&light_.depth, &cheap_.picture, &scene_texture_};
    for (int i = 0; i < 3; ++i)
        if (p.units[i] >= 0) sceGxmSetFragmentTexture(context_, unsigned(p.units[i]), textures[i]);
    sceGxmSetVertexStream(context_, 0, haze ? cheap_.mesh : upscale_vertices_);
    sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16,
               haze ? cheap_.indices : ui_indices_, haze ? SunHazeMesh::corners : 6);
    ++draw_calls_;
    draw_flares(nullptr, true);
    end_scene(GpuScene::LightUber240);
}
}  // namespace amr::vita
#endif
