// The cheap way of the haze and the glare (effects_cheap.flag): see SunHazeMesh and GlowTerms in added_light.h. The
// pictures and the depth of render_light.cpp are used again; this file adds one small picture and one table.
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

bool Renderer::create_cheap_light(LogFn log) {
    const bool ready = [&] {
        if (!light_.target || scene_width_ != width_ || scene_height_ != height_) return false;
        const auto find = [](const Program& p, const char* name) { return sceGxmProgramFindParameterByName(p.gxm, name); };
        const auto vertex = [&](const char* name, Program& program, SceGxmVertexProgram** out) {
            if (!load_program(name, "app0:shaders", true, &program, log)) return false;
            const auto *place = find(program, "aPosition"), *texture = find(program, "aTexcoord");
            if (!place || !texture) return false;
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
            return sceGxmShaderPatcherCreateVertexProgram(patcher_, program.id, inputs, 2, &stream, 1, out) >= 0;
        };
        if (!vertex("haze_mesh_v", cheap_.mesh_vertex, &cheap_.mesh_vs) || !vertex("taps_v", cheap_.taps_vertex, &cheap_.taps_vs)) return false;
        static const char* const corner[] = {"uRay", "uSun", "uAngle", "uWay"};
        for (int i = 0; i < 4; ++i) if (!(cheap_.corner[i] = find(cheap_.mesh_vertex, corner[i]))) return false;
        if (!(cheap_.tap = find(cheap_.taps_vertex, "uTap"))) return false;

        using Pass = CheapLight;
        const struct { const char* name; const Program* before; const char* constants[4]; const char* textures[3]; } programs[Pass::kPrograms] = {
            {"haze_mesh_f", &cheap_.mesh_vertex, {"uDepth", "uHigh", "uColor", "uCode"}, {"depth"}},
            {"glow_f", &cheap_.taps_vertex, {"uEdge", "uFar"}, {"tex", "depth"}},
            {"glow_blur_f", &cheap_.taps_vertex, {}, {"tex"}},
            {"glow_root_f", &cheap_.taps_vertex, {"uCode"}, {"tex"}},
            {"glow_join_f", &prog_tex_v_, {"uCode"}, {"tex", "light"}},
            {"grade_light_direct_f", &prog_tex_v_, {}, {"tex", "table", "light"}}};
        for (int i = 0; i < Pass::kPrograms; ++i) {
            auto& p = cheap_.programs[i];
            if (i == Pass::kHaze ? !sun_haze : i >= Pass::kGlow && i <= Pass::kJoin && !bloom) continue;
            if (!load_program(programs[i].name, "app0:shaders", false, &p.fragment, log)) return false;
            for (int k = 0; k < 4; ++k)
                if (programs[i].constants[k] && !(p.constant[k] = find(p.fragment, programs[i].constants[k]))) return false;
            for (int k = 0; k < 3; ++k) {
                if (!programs[i].textures[k]) continue;
                const auto* sampler = find(p.fragment, programs[i].textures[k]);
                if (!sampler) return false;
                p.unit[k] = sceGxmProgramParameterGetResourceIndex(sampler);
            }
            if (sceGxmShaderPatcherCreateFragmentProgram(patcher_, p.fragment.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
                    SCE_GXM_MULTISAMPLE_NONE, nullptr, programs[i].before->gxm, &p.fs) < 0) return false;
        }

        const auto& layout = light_.layout;
        auto* base = static_cast<uint8_t*>(light_.memory.base);
        cheap_.table_pixels = reinterpret_cast<uint32_t*>(base + layout.direct);
        auto* pixels = base + layout.glow;
        const auto texture = [&](SceGxmTexture& out, void* data, unsigned width, unsigned height) {
            const auto init = uber_post && data == cheap_.table_pixels ? sceGxmTextureInitSwizzled : sceGxmTextureInitLinear;
            if (init(&out, data, SCE_GXM_TEXTURE_FORMAT_A8B8G8R8, width, height, 1) < 0) return false;
            sceGxmTextureSetMinFilter(&out, SCE_GXM_TEXTURE_FILTER_LINEAR);
            sceGxmTextureSetMagFilter(&out, SCE_GXM_TEXTURE_FILTER_LINEAR);
            sceGxmTextureSetUAddrMode(&out, SCE_GXM_TEXTURE_ADDR_CLAMP);
            sceGxmTextureSetVAddrMode(&out, SCE_GXM_TEXTURE_ADDR_CLAMP);
            return true;
        };
        const auto columns = uber_post ? LightTable::columns : LightTable::direct_columns;
        if (!texture(cheap_.table_texture, cheap_.table_pixels, columns, LightTable::rows)) return false;
        if (layout.glow) {
            SceGxmRenderTargetParams size{};
            size.width = GlowTerms::width;
            size.height = GlowTerms::height;
            size.scenesPerFrame = 1;
            size.multisampleMode = SCE_GXM_MULTISAMPLE_NONE;
            size.driverMemBlock = -1;
            if (!texture(cheap_.picture, pixels, GlowTerms::width, GlowTerms::height) ||
                sceGxmCreateRenderTarget(&size, &cheap_.target) < 0 ||
                sceGxmColorSurfaceInit(&cheap_.surface, SCE_GXM_COLOR_FORMAT_A8B8G8R8, SCE_GXM_COLOR_SURFACE_LINEAR,
                    SCE_GXM_COLOR_SURFACE_SCALE_NONE, SCE_GXM_OUTPUT_REGISTER_SIZE_32BIT, GlowTerms::width, GlowTerms::height,
                    GlowTerms::width, pixels) < 0) return false;
        }
        if (layout.mesh) {
            cheap_.mesh = base + layout.mesh;
            auto* point = static_cast<ScreenVertex*>(cheap_.mesh);
            cheap_.indices = reinterpret_cast<uint16_t*>(point + SunHazeMesh::points);
            for (int y = 0; y <= SunHazeMesh::down; ++y) for (int x = 0; x <= SunHazeMesh::across; ++x) {
                const float u = float(x) / SunHazeMesh::across, v = float(y) / SunHazeMesh::down;
                *point++ = {2 * u - 1, 1 - 2 * v, 0, PostLut::half(u), PostLut::half(v), {}};
            }
            auto* index = cheap_.indices;
            for (int y = 0; y < SunHazeMesh::down; ++y) for (int x = 0; x < SunHazeMesh::across; ++x) {
                const uint16_t a = uint16_t(y * (SunHazeMesh::across + 1) + x), b = uint16_t(a + 1), c = uint16_t(a + SunHazeMesh::across + 1);
                for (const uint16_t i : {a, b, c, b, uint16_t(c + 1), c}) *index++ = i;
            }
        }
        // The glare reads beside a pixel at the edge of the screen.
        sceGxmTextureSetUAddrMode(&scene_texture_, SCE_GXM_TEXTURE_ADDR_CLAMP);
        sceGxmTextureSetVAddrMode(&scene_texture_, SCE_GXM_TEXTURE_ADDR_CLAMP);
        return true;
    }();
    if (!ready) release_cheap_light();
    cheap_.ready = ready;
    if (log) log(ready ? "render: added light the cheap way" : "render: added light the full way, the cheap one was refused");
    return ready;
}

void Renderer::release_cheap_light() {
    for (auto& p : cheap_.programs) {
        if (p.fs) sceGxmShaderPatcherReleaseFragmentProgram(patcher_, p.fs);
        if (p.fragment.id) sceGxmShaderPatcherUnregisterProgram(patcher_, p.fragment.id);
        std::free(p.fragment.data);
    }
    for (auto* vs : {cheap_.mesh_vs, cheap_.taps_vs}) if (vs) sceGxmShaderPatcherReleaseVertexProgram(patcher_, vs);
    for (auto* p : {&cheap_.mesh_vertex, &cheap_.taps_vertex}) {
        if (p->id) sceGxmShaderPatcherUnregisterProgram(patcher_, p->id);
        std::free(p->data);
    }
    if (cheap_.target) sceGxmDestroyRenderTarget(cheap_.target);
    cheap_ = {};
}

void Renderer::draw_cheap_light() {
    if (light_.haze.seen) {
        const SunHazeMesh mesh(light_.haze);
        if (mesh.fits) draw_cheap_step(CheapLight::kHaze, &mesh);
        else draw_light_step(LightPass::kHaze);  // prepare_light chose the full last pass, unless glow_join_f comes after
    }
    if (!bloom) return;
    draw_cheap_step(CheapLight::kGlow);
    draw_cheap_step(light_.haze.seen ? CheapLight::kBlur : CheapLight::kRoot);
    if (light_.haze.seen) draw_cheap_step(CheapLight::kJoin);
}

void Renderer::draw_cheap_step(CheapLight::Which which, const SunHazeMesh* mesh) {
    const bool haze = which == CheapLight::kHaze, glow = which == CheapLight::kGlow, join = which == CheapLight::kJoin;
    const bool small = which == CheapLight::kBlur || which == CheapLight::kRoot;
    auto* to = small ? &cheap_.surface : &light_.surface[haze && bloom ? 2 : glow ? 1 : 0];
    sceGxmBeginScene(context_, 0, small ? cheap_.target : light_.target, nullptr, nullptr, nullptr, to, nullptr);
    sceGxmSetDefaultRegionClipAndViewport(context_, small ? GlowTerms::width : kLightWidth, small ? GlowTerms::height : kLightHeight);
    sceGxmSetCullMode(context_, SCE_GXM_CULL_NONE);
    sceGxmSetTwoSidedEnable(context_, SCE_GXM_TWO_SIDED_DISABLED);
    sceGxmSetFrontDepthFunc(context_, SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetFrontDepthWriteEnable(context_, SCE_GXM_DEPTH_WRITE_DISABLED);
    const auto& p = cheap_.programs[which];
    void *corners = nullptr, *pixels = nullptr;
    if (join) {
        sceGxmSetVertexProgram(context_, vertex_program_);
        set_identity_wvp();
    } else {
        sceGxmSetVertexProgram(context_, haze ? cheap_.mesh_vs : cheap_.taps_vs);
        sceGxmReserveVertexDefaultUniformBuffer(context_, &corners);
    }
    const bool alpha = glow && uber_.sky_mask;
    sceGxmSetFragmentProgram(context_, alpha ? uber_.light[0].fs : p.fs);
    if (which != CheapLight::kBlur) sceGxmReserveFragmentDefaultUniformBuffer(context_, &pixels);
    // The haze under a glare is read again by glow_join_f, as the root that it is; under a fog all is, by fog_f, and under
    // a flash all is too.
    static constexpr float plain[2] = {1, 0};
    const float* code = cheap_.direct && !(haze && bloom) && !fog_.terms.seen() && !charged_.terms.seen() ? LightTable::code : plain;
    if (haze) {
        sceGxmSetUniformDataF(corners, cheap_.corner[0], 0, 4, light_.haze.ray);
        sceGxmSetUniformDataF(corners, cheap_.corner[1], 0, 3, light_.haze.sun);
        sceGxmSetUniformDataF(corners, cheap_.corner[2], 0, 4, mesh->angle);
        sceGxmSetUniformDataF(corners, cheap_.corner[3], 0, 2, mesh->way);
        sceGxmSetUniformDataF(pixels, p.constant[0], 0, 2, mesh->depth);
        sceGxmSetUniformDataF(pixels, p.constant[1], 0, 3, mesh->high);
        sceGxmSetUniformDataF(pixels, p.constant[2], 0, 3, mesh->color);
        sceGxmSetUniformDataF(pixels, p.constant[3], 0, 2, code);
        sceGxmSetFragmentTexture(context_, p.unit[0], &light_.depth);
    } else if (glow) {
        const GlowTerms terms(light_.glare);
        const float tap[2] = {light_.glare.edge[0], light_.glare.edge[1]};
        sceGxmSetUniformDataF(corners, cheap_.tap, 0, 2, tap);
        if (alpha) {
            const auto& step = uber_.light[0];
            sceGxmSetUniformDataF(pixels, step.constants[0], 0, 2, terms.edge);
            sceGxmSetFragmentTexture(context_, unsigned(step.units[0]), &scene_texture_);
        } else {
            sceGxmSetUniformDataF(pixels, p.constant[0], 0, 2, terms.edge);
            sceGxmSetUniformDataF(pixels, p.constant[1], 0, 1, &terms.far);
            sceGxmSetFragmentTexture(context_, p.unit[0], &scene_texture_);
            sceGxmSetFragmentTexture(context_, p.unit[1], &light_.depth);
        }
    } else if (small) {
        const float tap[2] = {GlowTerms::tap / kLightWidth, GlowTerms::tap / kLightHeight};
        sceGxmSetUniformDataF(corners, cheap_.tap, 0, 2, tap);
        if (which == CheapLight::kRoot) sceGxmSetUniformDataF(pixels, p.constant[0], 0, 2, code);
        sceGxmSetFragmentTexture(context_, p.unit[0], &light_.picture[1]);
    } else {
        sceGxmSetUniformDataF(pixels, p.constant[0], 0, 2, code);
        sceGxmSetFragmentTexture(context_, p.unit[0], &cheap_.picture);
        sceGxmSetFragmentTexture(context_, p.unit[1], &light_.picture[2]);
    }
    sceGxmSetVertexStream(context_, 0, haze ? cheap_.mesh : upscale_vertices_);
    sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, haze ? cheap_.indices : ui_indices_, haze ? SunHazeMesh::corners : 6);
    ++draw_calls_;
    end_scene(haze ? GpuScene::CheapHaze : glow ? GpuScene::CheapGlow : small ? GpuScene::CheapBlur : GpuScene::CheapJoin);
}

bool Renderer::make_late_light(MemBlock& memory, SceGxmTexture& picture, SceGxmColorSurface& surface, const char* name, LogFn log) {
    if (!alloc_block(&memory, size_t(kLightWidth) * kLightHeight * 4, SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW,
                     SCE_GXM_MEMORY_ATTRIB_READ | SCE_GXM_MEMORY_ATTRIB_WRITE, name, log)) return false;
    std::memset(memory.base, 0, memory.size);
    if (sceGxmTextureInitLinear(&picture, memory.base, SCE_GXM_TEXTURE_FORMAT_A8B8G8R8, kLightWidth, kLightHeight, 1) < 0 ||
        sceGxmColorSurfaceInit(&surface, SCE_GXM_COLOR_FORMAT_A8B8G8R8, SCE_GXM_COLOR_SURFACE_LINEAR,
            SCE_GXM_COLOR_SURFACE_SCALE_NONE, SCE_GXM_OUTPUT_REGISTER_SIZE_32BIT, kLightWidth, kLightHeight, kLightWidth,
            memory.base) < 0) return false;
    sceGxmTextureSetMinFilter(&picture, SCE_GXM_TEXTURE_FILTER_LINEAR);
    sceGxmTextureSetMagFilter(&picture, SCE_GXM_TEXTURE_FILTER_LINEAR);
    sceGxmTextureSetUAddrMode(&picture, SCE_GXM_TEXTURE_ADDR_CLAMP);
    sceGxmTextureSetVAddrMode(&picture, SCE_GXM_TEXTURE_ADDR_CLAMP);
    return true;
}

// Returns the constants of the pixel program. Haze, glare, join, fog and flash: five scenes in this target at most.
void* Renderer::begin_late_light(const SceGxmColorSurface& surface, SceGxmFragmentProgram* fs) {
    sceGxmBeginScene(context_, 0, light_.target, nullptr, nullptr, nullptr, &surface, nullptr);
    sceGxmSetDefaultRegionClipAndViewport(context_, kLightWidth, kLightHeight);
    sceGxmSetCullMode(context_, SCE_GXM_CULL_NONE);
    sceGxmSetTwoSidedEnable(context_, SCE_GXM_TWO_SIDED_DISABLED);
    sceGxmSetFrontDepthFunc(context_, SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetFrontDepthWriteEnable(context_, SCE_GXM_DEPTH_WRITE_DISABLED);
    sceGxmSetVertexProgram(context_, vertex_program_);
    set_identity_wvp();
    sceGxmSetFragmentProgram(context_, fs);
    void* uniforms = nullptr;
    sceGxmReserveFragmentDefaultUniformBuffer(context_, &uniforms);
    return uniforms;
}

void Renderer::end_late_light(GpuScene::Id id) {
    sceGxmSetVertexStream(context_, 0, upscale_vertices_);
    sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, ui_indices_, 6);
    ++draw_calls_;
    end_scene(id);
}

// After the cheap light, whose target and last table it uses.
bool Renderer::create_fog(LogFn log) {
    const bool ready = [&] {
        const auto load = [&](const char* name, Program& fragment, SceGxmFragmentProgram** fs) {
            return load_program(name, "app0:shaders", false, &fragment, log) &&
                   sceGxmShaderPatcherCreateFragmentProgram(patcher_, fragment.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
                       SCE_GXM_MULTISAMPLE_NONE, nullptr, prog_tex_v_.gxm, fs) >= 0;
        };
        const auto unit = [](const Program& p, const char* name, unsigned& out) {
            const auto* sampler = sceGxmProgramFindParameterByName(p.gxm, name);
            if (sampler) out = sceGxmProgramParameterGetResourceIndex(sampler);
            return sampler != nullptr;
        };
        static const char* const names[FogPass::kPrograms] = {"fog_f", "fog2_f", "fog4_f"};
        static const char* const constants[FogPass::kConstants] = {"uSlope", "uDepth", "uEnds", "uLight", "uCode"};
        for (int i = 0; i < FogPass::kPrograms; ++i) {
            auto& p = fog_.programs[i];
            if (!load(names[i], p.fragment, &p.fs) || !unit(p.fragment, "depth", p.depth) || !unit(p.fragment, "light", p.light)) return false;
            for (int k = 0; k < FogPass::kConstants; ++k)
                if (!(p.constant[k] = sceGxmProgramFindParameterByName(p.fragment.gxm, constants[k]))) return false;
        }
        auto& last = fog_.last;
        if (!load("grade_light_fog_f", last.fragment, &last.fs) || !unit(last.fragment, "tex", last.unit[0]) ||
            !unit(last.fragment, "table", last.unit[1]) || !unit(last.fragment, "light", last.unit[2])) return false;
        // For a haze the mesh cannot represent, the fallback runs after the join.
        // At that point neither the gathered glow nor the haze scratch surface is live.
        if (uber_post && bloom) {
            fog_.picture = light_.picture[1];
            fog_.surface = light_.surface[1];
            return true;
        }
        return make_late_light(fog_.memory, fog_.picture, fog_.surface, "me_fog", log);
    }();
    if (!ready) release_fog();
    fog_.ready = ready;
    if (log) log(ready ? "render: fog of the level on" : "render: no fog, its picture or a program was refused");
    return ready;
}

void Renderer::release_fog() {
    const auto drop = [&](Program& fragment, SceGxmFragmentProgram* fs) {
        if (fs) sceGxmShaderPatcherReleaseFragmentProgram(patcher_, fs);
        if (fragment.id) sceGxmShaderPatcherUnregisterProgram(patcher_, fragment.id);
        std::free(fragment.data);
    };
    for (auto& p : fog_.programs) drop(p.fragment, p.fs);
    drop(fog_.last.fragment, fog_.last.fs);
    free_block(&fog_.memory);
    fog_ = {};
}

void Renderer::draw_fog() {
    const auto& t = fog_.terms;
    const unsigned layers = t.layers();
    const auto& p = fog_.programs[layers == 1 ? FogPass::kOne : layers == 2 ? FogPass::kTwo : FogPass::kFour];
    void* uniforms = begin_late_light(fog_.surface, p.fs);
    static constexpr float plain[2] = {1, 0};
    sceGxmSetUniformDataF(uniforms, p.constant[FogPass::kSlope], 0, 3, t.slope);
    sceGxmSetUniformDataF(uniforms, p.constant[FogPass::kDepthTerms], 0, 3, t.depth);
    sceGxmSetUniformDataF(uniforms, p.constant[FogPass::kEnds], 0, 4 * layers, t.ends[0]);
    sceGxmSetUniformDataF(uniforms, p.constant[FogPass::kLight], 0, 4 * layers, t.light[0]);
    sceGxmSetUniformDataF(uniforms, p.constant[FogPass::kCode], 0, 2, cheap_.direct && !charged_.terms.seen() ? LightTable::code : plain);
    sceGxmSetFragmentTexture(context_, p.depth, &light_.depth);
    sceGxmSetFragmentTexture(context_, p.light, bloom || light_.haze.seen ? light_below() : &light_.black);
    end_late_light(GpuScene::Fog);
}

// After the cheap light as well.
bool Renderer::create_charged(LogFn log) {
    auto& p = charged_;
    const bool ready = [&] {
        if (!load_program("charged_f", "app0:shaders", false, &p.fragment, log) ||
            sceGxmShaderPatcherCreateFragmentProgram(patcher_, p.fragment.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
                SCE_GXM_MULTISAMPLE_NONE, nullptr, prog_tex_v_.gxm, &p.fs) < 0) return false;
        const auto find = [&](const char* name) { return sceGxmProgramFindParameterByName(p.fragment.gxm, name); };
        const auto *scene = find("tex"), *light = find("light");
        p.constant[0] = find("uRing"), p.constant[1] = find("uDim"), p.constant[2] = find("uCode");
        if (!scene || !light || !p.constant[0] || !p.constant[1] || !p.constant[2]) return false;
        p.scene = sceGxmProgramParameterGetResourceIndex(scene), p.light = sceGxmProgramParameterGetResourceIndex(light);
        if (uber_post && bloom) {
            p.picture = light_.picture[2];
            p.surface = light_.surface[2];
            return true;
        }
        return make_late_light(p.memory, p.picture, p.surface, "me_charged", log);
    }();
    if (!ready) release_charged();
    p.ready = ready;
    if (log) log(ready ? "render: flash of a full slow time on" : "render: no flash of a full slow time, its picture or its program was refused");
    return ready;
}

void Renderer::release_charged() {
    if (charged_.fs) sceGxmShaderPatcherReleaseFragmentProgram(patcher_, charged_.fs);
    if (charged_.fragment.id) sceGxmShaderPatcherUnregisterProgram(patcher_, charged_.fragment.id);
    std::free(charged_.fragment.data);
    free_block(&charged_.memory);
    charged_ = {};
}

void Renderer::draw_charged() {
    const auto& p = charged_;
    void* uniforms = begin_late_light(p.surface, p.fs);
    const bool fogged = fog_.terms.seen();
    const float code[3] = {cheap_.direct ? LightTable::code[0] : 1, cheap_.direct ? LightTable::code[1] : 0, fogged ? 0.f : 1.f};
    sceGxmSetUniformDataF(uniforms, p.constant[0], 0, 4, p.terms.ring);
    sceGxmSetUniformDataF(uniforms, p.constant[1], 0, 3, p.terms.low);
    sceGxmSetUniformDataF(uniforms, p.constant[2], 0, 3, code);
    sceGxmSetFragmentTexture(context_, p.scene, &scene_texture_);
    sceGxmSetFragmentTexture(context_, p.light, bloom || light_.haze.seen || fogged ? light_unflashed() : &light_.black);
    end_late_light(GpuScene::Flash);
}
}}  // namespace amr::vita
#endif
