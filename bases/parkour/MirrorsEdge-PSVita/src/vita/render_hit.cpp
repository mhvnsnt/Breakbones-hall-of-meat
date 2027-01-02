#include "core/vfs.h"
// The hit and near-focus effects share a last pass. See hit_picture.h.
#ifdef ME_VITA
#include <psp2/gxm.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "core/vita_paths.h"
#include "vita/render.h"

namespace amr { namespace vita {
namespace {
bool read_taser(TaserPicture& out) {
    std::FILE* file = amr::vfs::open_stdio(AMR_VITA_DATA_ROOT "/ui/taser.fx");
    if (!file) return false;
    std::vector<uint8_t> data(TaserPicture::bytes + 1);
    data.resize(std::fread(data.data(), 1, data.size(), file));
    std::fclose(file);
    return out.read(data);
}
}  // namespace

bool Renderer::create_hit_pass(LogFn log) {
    const bool ready = [&] {
        if (!scene_target_ || scene_width_ % SCE_GXM_TILE_SIZEX || scene_height_ % SCE_GXM_TILE_SIZEY) {
            if (log) log("render: no pictures of a hit, the depth of this scene size cannot be read");
            return false;
        }
        constexpr size_t picture = size_t(kLightWidth) * kLightHeight * 4, black = 8 * 8 * 4;
        if (!read_taser(hit_.taser) && log) log("render: no taser.fx, a taser does not change the picture");
        const size_t clouds = hit_.taser.noise.size();
        constexpr size_t grid = HitGrid::points * sizeof(HitGrid::Vertex);
        if (!alloc_block(&hit_.memory, picture * 2 + black + clouds, SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW,
                         SCE_GXM_MEMORY_ATTRIB_READ | SCE_GXM_MEMORY_ATTRIB_WRITE, "me_hit_picture", log) ||
            !alloc_block(&hit_.mesh, grid * 2 + HitGrid::corners * sizeof(uint16_t), SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
                         SCE_GXM_MEMORY_ATTRIB_READ, "me_hit_grid", log)) return false;
        std::memset(hit_.memory.base, 0, hit_.memory.size);
        auto* at = static_cast<uint8_t*>(hit_.memory.base);
        auto* mesh = static_cast<uint8_t*>(hit_.mesh.base);
        for (int i = 0; i < 2; ++i) hit_.vertices[i] = reinterpret_cast<HitGrid::Vertex*>(mesh + grid * i);
        hit_.indices = reinterpret_cast<uint16_t*>(mesh + grid * 2);
        HitGrid::indices(hit_.indices);
        SceGxmRenderTargetParams size{};
        size.width = kLightWidth;
        size.height = kLightHeight;
        size.scenesPerFrame = 3;
        size.multisampleMode = SCE_GXM_MULTISAMPLE_NONE;
        size.driverMemBlock = -1;
        bool good = sceGxmCreateRenderTarget(&size, &hit_.target) >= 0;
        const auto texture = [&](SceGxmTexture& out, void* pixels, unsigned width, unsigned height) {
            good = good && sceGxmTextureInitLinear(&out, pixels, SCE_GXM_TEXTURE_FORMAT_A8B8G8R8, width, height, 1) >= 0;
            if (!good) return;
            sceGxmTextureSetMinFilter(&out, SCE_GXM_TEXTURE_FILTER_LINEAR);
            sceGxmTextureSetMagFilter(&out, SCE_GXM_TEXTURE_FILTER_LINEAR);
            sceGxmTextureSetUAddrMode(&out, SCE_GXM_TEXTURE_ADDR_CLAMP);
            sceGxmTextureSetVAddrMode(&out, SCE_GXM_TEXTURE_ADDR_CLAMP);
        };
        for (int i = 0; i < 2; ++i) {
            texture(hit_.picture[i], at + picture * i, kLightWidth, kLightHeight);
            good = good && sceGxmColorSurfaceInit(&hit_.surface[i], SCE_GXM_COLOR_FORMAT_A8B8G8R8,
                SCE_GXM_COLOR_SURFACE_LINEAR, SCE_GXM_COLOR_SURFACE_SCALE_NONE, SCE_GXM_OUTPUT_REGISTER_SIZE_32BIT,
                kLightWidth, kLightHeight, kLightWidth, at + picture * i) >= 0;
        }
        texture(hit_.black, at + picture * 2, 8, 8);
        if (clouds) {
            std::memcpy(at + picture * 2 + black, hit_.taser.noise.data(), clouds);
            good = good && sceGxmTextureInitLinear(&hit_.clouds, at + picture * 2 + black, SCE_GXM_TEXTURE_FORMAT_U8_R111,
                                                   TaserPicture::side, TaserPicture::side, 1) >= 0;
            sceGxmTextureSetMinFilter(&hit_.clouds, SCE_GXM_TEXTURE_FILTER_LINEAR);
            sceGxmTextureSetMagFilter(&hit_.clouds, SCE_GXM_TEXTURE_FILTER_LINEAR);
            sceGxmTextureSetUAddrMode(&hit_.clouds, SCE_GXM_TEXTURE_ADDR_REPEAT);
            sceGxmTextureSetVAddrMode(&hit_.clouds, SCE_GXM_TEXTURE_ADDR_REPEAT);
        }
        good = good && sceGxmTextureInitTiled(&hit_.depth, scene_depth_mem_.base, SCE_GXM_TEXTURE_FORMAT_X8U24_SD,
                                              unsigned(scene_width_), unsigned(scene_height_), 1) >= 0;
        if (!good) {
            if (log) log("render: no pictures of a hit, a picture was refused");
            return false;
        }
        sceGxmTextureSetMinFilter(&hit_.depth, SCE_GXM_TEXTURE_FILTER_POINT);
        sceGxmTextureSetMagFilter(&hit_.depth, SCE_GXM_TEXTURE_FILTER_POINT);

        const auto find = [](const Program& p, const char* name) { return sceGxmProgramFindParameterByName(p.gxm, name); };
        const auto grid_program = [&](const char* name, Program& vertex, SceGxmVertexProgram** out) {
            if (!load_program(name, "app0:shaders", true, &vertex, log)) return false;
            const auto *place = find(vertex, "aPosition"), *part = find(vertex, "aPart");
            if (!place || !part) return false;
            SceGxmVertexAttribute inputs[2]{};
            inputs[0].format = SCE_GXM_ATTRIBUTE_FORMAT_F32;
            inputs[0].componentCount = 2;
            inputs[0].regIndex = uint16_t(sceGxmProgramParameterGetResourceIndex(place));
            inputs[1].offset = offsetof(HitGrid::Vertex, part);
            inputs[1].format = SCE_GXM_ATTRIBUTE_FORMAT_U8N;
            inputs[1].componentCount = 4;
            inputs[1].regIndex = uint16_t(sceGxmProgramParameterGetResourceIndex(part));
            SceGxmVertexStream stream{};
            stream.stride = sizeof(HitGrid::Vertex);
            stream.indexSource = SCE_GXM_INDEX_SOURCE_INDEX_16BIT;
            return sceGxmShaderPatcherCreateVertexProgram(patcher_, vertex.id, inputs, 2, &stream, 1, out) >= 0;
        };
        if (!grid_program("hit_v", hit_.vertex, &hit_.vs)) return false;
        if (clouds) {
            if (!grid_program("hit_taser_v", hit_.taser_vertex, &hit_.taser_vs)) return false;
            hit_.tile = find(hit_.taser_vertex, "uTile"), hit_.pan = find(hit_.taser_vertex, "uPan");
            hit_.taser_mix = find(hit_.taser_vertex, "uTaser");
            if (!hit_.tile || !hit_.pan || !hit_.taser_mix) return false;
        }

        using Pass = HitPass;
        constexpr unsigned graded = 1u << Pass::kMix | 1u << Pass::kGrey, seen = 1u << Pass::kScene | 1u << Pass::kTable | 1u << Pass::kLens;
        const struct { const char* name; unsigned constants, textures; } programs[Pass::kPrograms] = {
            {"lens_gather_f", 1u << Pass::kDepthTerms | 1u << Pass::kAmount, 1u << Pass::kScene | 1u << Pass::kDepth},
            {"lens_across_f", 1u << Pass::kStep, 1u << Pass::kScene},
            {"lens_down_f", 1u << Pass::kStep, 1u << Pass::kScene | 1u << Pass::kSharp | 1u << Pass::kLight},
            {"grade_hit_f", graded, seen},
            {"grade_hit_fade_f", graded | 1u << Pass::kFade | 1u << Pass::kFadeGain, seen},
            {"grade_hit_death_f", graded | 1u << Pass::kDeath | 1u << Pass::kDepthTerms, seen | 1u << Pass::kDepth},
            {"grade_hit_taser_f", graded, seen | 1u << Pass::kClouds}};
        static const char* const constants[Pass::kConstants] = {"uDepth", "uAmount", "uStep", "uMix", "uGrey", "uFade",
                                                                "uFadeGain", "uDeath"};
        static const char* const textures[Pass::kTextures] = {"tex", "postLut", "lens", "depth", "scene", "light", "clouds"};
        for (int i = 0; i < Pass::kPrograms; ++i) {
            auto& p = hit_.programs[i];
            if (i == Pass::kGradeTaser && !clouds) continue;
            if (!load_program(programs[i].name, "app0:shaders", false, &p.fragment, log)) return false;
            bool whole = true;
            for (int k = 0; k < Pass::kConstants; ++k)
                if (programs[i].constants >> k & 1) whole = (p.constant[k] = find(p.fragment, constants[k])) && whole;
            for (int k = 0; k < Pass::kTextures; ++k) {
                if (!(programs[i].textures >> k & 1)) continue;
                const auto* sampler = find(p.fragment, textures[k]);
                if (sampler) p.unit[k] = sceGxmProgramParameterGetResourceIndex(sampler);
                whole = sampler && whole;
            }
            if (!whole || sceGxmShaderPatcherCreateFragmentProgram(
                    patcher_, p.fragment.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4, SCE_GXM_MULTISAMPLE_NONE, nullptr,
                    i == Pass::kGradeTaser ? hit_.taser_vertex.gxm : i >= Pass::kGrade ? hit_.vertex.gxm : prog_tex_v_.gxm, &p.fs) < 0) {
                if (log) log((std::string("render: no pictures of a hit, bad program ") + programs[i].name).c_str());
                return false;
            }
        }
        // The edge of the screen must not take light from the other side.
        sceGxmTextureSetUAddrMode(&scene_texture_, SCE_GXM_TEXTURE_ADDR_CLAMP);
        sceGxmTextureSetVAddrMode(&scene_texture_, SCE_GXM_TEXTURE_ADDR_CLAMP);
        return true;
    }();
    if (!ready) release_hit_pass();
    else if (log) log("render: pictures of a hit on");
    return ready;
}

void Renderer::release_hit_pass() {
    for (auto& p : hit_.programs) {
        if (p.fs) sceGxmShaderPatcherReleaseFragmentProgram(patcher_, p.fs);
        if (p.fragment.id) sceGxmShaderPatcherUnregisterProgram(patcher_, p.fragment.id);
        std::free(p.fragment.data);
    }
    if (hit_.vs) sceGxmShaderPatcherReleaseVertexProgram(patcher_, hit_.vs);
    if (hit_.vertex.id) sceGxmShaderPatcherUnregisterProgram(patcher_, hit_.vertex.id);
    std::free(hit_.vertex.data);
    if (hit_.taser_vs) sceGxmShaderPatcherReleaseVertexProgram(patcher_, hit_.taser_vs);
    if (hit_.taser_vertex.id) sceGxmShaderPatcherUnregisterProgram(patcher_, hit_.taser_vertex.id);
    std::free(hit_.taser_vertex.data);
    if (hit_.target) sceGxmDestroyRenderTarget(hit_.target);
    free_block(&hit_.memory);
    free_block(&hit_.mesh);
    hit_ = {};
}

bool Renderer::set_hit_picture(const MeHitPicture& hit) {
    hit_.now = hit;
    if (!hit_.taser.ready()) hit_.now.taser = 0;
    // A lens-only pass must not suppress the HUD damage bands.
    return hit_pictures && hit_.target != nullptr;
}

// After prepare_light, which decides if the frame has added light.
void Renderer::prepare_hit(const Camera& camera) {
    hit_.seen = hit_.target && hit_.now.shown();
    if (!hit_.seen) return;
    hit_.lens = LensTerms(hit_.now, camera.znear, camera.zfar, scene_width_, scene_height_);
}

void Renderer::draw_hit_lens() {
    if (hit_is_cheap()) return draw_cheap_lens();
    if (hit_.now.lens()) {
        draw_hit_step(HitPass::kGather);
        draw_hit_step(HitPass::kAcross);
    }
    if (hit_.now.lens() || light_.seen) draw_hit_step(HitPass::kDown);
}

void Renderer::draw_hit_step(HitPass::Which which) {
    const bool gather = which == HitPass::kGather, across = which == HitPass::kAcross;
    sceGxmBeginScene(context_, 0, hit_.target, nullptr, nullptr, nullptr, &hit_.surface[across ? 1 : 0], nullptr);
    sceGxmSetDefaultRegionClipAndViewport(context_, kLightWidth, kLightHeight);
    sceGxmSetVertexProgram(context_, vertex_program_);
    set_identity_wvp();
    const auto& p = hit_.programs[which];
    sceGxmSetFragmentProgram(context_, p.fs);
    sceGxmSetCullMode(context_, SCE_GXM_CULL_NONE);
    sceGxmSetTwoSidedEnable(context_, SCE_GXM_TWO_SIDED_DISABLED);
    sceGxmSetFrontDepthFunc(context_, SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetFrontDepthWriteEnable(context_, SCE_GXM_DEPTH_WRITE_DISABLED);
    void* uniforms = nullptr;
    sceGxmReserveFragmentDefaultUniformBuffer(context_, &uniforms);
    if (gather) {
        sceGxmSetUniformDataF(uniforms, p.constant[HitPass::kDepthTerms], 0, 4, hit_.lens.depth);
        sceGxmSetUniformDataF(uniforms, p.constant[HitPass::kAmount], 0, 4, hit_.lens.amount);
        sceGxmSetFragmentTexture(context_, p.unit[HitPass::kScene], &scene_texture_);
        sceGxmSetFragmentTexture(context_, p.unit[HitPass::kDepth], &hit_.depth);
    } else {
        const float step[2] = {across ? 1.f / kLightWidth : 0, across ? 0 : 1.f / kLightHeight};
        sceGxmSetUniformDataF(uniforms, p.constant[HitPass::kStep], 0, 2, step);
        sceGxmSetFragmentTexture(context_, p.unit[HitPass::kScene], across ? &hit_.picture[0] :
                                 hit_.now.lens() ? &hit_.picture[1] : &hit_.black);
        if (!across) {
            sceGxmSetFragmentTexture(context_, p.unit[HitPass::kSharp], &scene_texture_);
            sceGxmSetFragmentTexture(context_, p.unit[HitPass::kLight], light_.seen ? light_texture() : &hit_.black);
        }
    }
    sceGxmSetVertexStream(context_, 0, upscale_vertices_);
    sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, ui_indices_, 6);
    ++draw_calls_;
    end_scene(gather ? GpuScene::Lens : across ? GpuScene::LensAcross : GpuScene::LensDown);
}

void Renderer::set_taser_vertices() {
    const TaserTerms terms(hit_.now, hit_.taser);
    void* moves = nullptr;
    sceGxmSetVertexProgram(context_, hit_.taser_vs);
    sceGxmReserveVertexDefaultUniformBuffer(context_, &moves);
    sceGxmSetUniformDataF(moves, hit_.tile, 0, 4, TaserTerms::tile);
    sceGxmSetUniformDataF(moves, hit_.pan, 0, 4, terms.pan);
    sceGxmSetUniformDataF(moves, hit_.taser_mix, 0, 4, terms.mix);
}

// After draw_upscale_quad has set the states.
void Renderer::draw_hit_grade(bool fades) {
    const bool dies = !fades && death_.shows(screen_fade_);
    // Two copies: the frame before may still read its own.
    auto* vertices = hit_.vertices[hit_.frame ^= 1];
    // The fade covers the picture and the death darkens it: a taser is left out there.
    const bool tased = !fades && !dies && hit_.now.taser > 0;
    HitGrid::fill(hit_.now, vertices, tased ? &hit_.taser : nullptr);
    const auto& p = hit_.programs[fades ? HitPass::kGradeFade : dies ? HitPass::kGradeDeath : tased ? HitPass::kGradeTaser : HitPass::kGrade];
    if (!tased) sceGxmSetVertexProgram(context_, hit_.vs);
    sceGxmSetFragmentProgram(context_, p.fs);
    void* uniforms = nullptr;
    sceGxmReserveFragmentDefaultUniformBuffer(context_, &uniforms);
    const HitMix mix(hit_.now);
    sceGxmSetUniformDataF(uniforms, p.constant[HitPass::kMix], 0, 2, mix.mix);
    sceGxmSetUniformDataF(uniforms, p.constant[HitPass::kGrey], 0, 3, mix.grey);
    if (tased) {
        set_taser_vertices();
        sceGxmSetFragmentTexture(context_, p.unit[HitPass::kClouds], &hit_.clouds);
    } else if (fades) {
        const auto& c = screen_fade_.color;
        const float color[4] = {c[0], c[1], c[2], screen_fade_.power()}, gain = screen_fade_.gain();
        sceGxmSetUniformDataF(uniforms, p.constant[HitPass::kFade], 0, 4, color);
        sceGxmSetUniformDataF(uniforms, p.constant[HitPass::kFadeGain], 0, 1, &gain);
    } else if (dies) {
        float terms[3];
        screen_fade_.death_terms(terms);
        // death_flat.flag stores no depth: near is as light as far, whatever the texture holds.
        const float flat[2] = {2, 0};
        if (!death_.depth_terms) terms[0] = 1;
        sceGxmSetUniformDataF(uniforms, p.constant[HitPass::kDeath], 0, 3, terms);
        sceGxmSetUniformDataF(uniforms, p.constant[HitPass::kDepthTerms], 0, 2, death_.depth_terms ? death_.depth_values : flat);
        sceGxmSetFragmentTexture(context_, p.unit[HitPass::kDepth], &hit_.depth);
    }
    sceGxmSetFragmentTexture(context_, p.unit[HitPass::kScene], &scene_texture_);
    sceGxmSetFragmentTexture(context_, p.unit[HitPass::kTable], &post_lut_texture_);
    sceGxmSetFragmentTexture(context_, p.unit[HitPass::kLens], hit_.now.lens() || light_.seen ? &hit_.picture[0] : &hit_.black);
    sceGxmSetVertexStream(context_, 0, vertices);
    sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, hit_.indices, HitGrid::corners);
    ++draw_calls_;
}
}}  // namespace amr::vita
#endif
