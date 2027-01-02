// The pass that adds the light of the air to the finished scene: see added_light.h. Only a map with such light, seen
// from this camera and with its key on, runs it.
#ifdef ME_VITA
#include <psp2/gxm.h>

#include <cstdlib>
#include <cstring>
#include <string>

#include "core/me_beam.h"
#include "vita/gpu_small.h"
#include "vita/render.h"
#include "vita/speed_mesh.h"

namespace amr { namespace vita {
namespace {
struct ScreenVertex { float x, y, z; uint16_t u, v; uint8_t unused[8]; };  // what tex_v reads
static_assert(sizeof(ScreenVertex) == 24);
}  // namespace

bool Renderer::create_light_pass(LogFn log) {
    const bool ready = [&] {
        if (!scene_target_ || scene_width_ % SCE_GXM_TILE_SIZEX || scene_height_ % SCE_GXM_TILE_SIZEY) {
            if (log) log("render: no added light, the depth of this scene size cannot be read");
            return false;
        }
        const bool cheap = effects_cheap && scene_width_ == width_ && scene_height_ == height_;
        auto& layout = light_.layout;
        layout = LightStorage::plan(sun_haze, bloom, height_fog || screen_effects, cheap, uber_post);
        if (!layout.bytes || !alloc_surface(light_.memory, layout.bytes, true, "me_added_light", log)) return false;
        std::memset(light_.memory.base, 0, light_.memory.size);
        auto* at = static_cast<uint8_t*>(light_.memory.base);
        light_.table_pixels = reinterpret_cast<uint32_t*>(at + layout.table);
        light_.table = std::make_unique<LightTable>();
        SceGxmRenderTargetParams size{};
        size.width = kLightWidth;
        size.height = kLightHeight;
        size.scenesPerFrame = 5;
        size.multisampleMode = SCE_GXM_MULTISAMPLE_NONE;
        size.driverMemBlock = -1;
        bool good = sceGxmCreateRenderTarget(&size, &light_.target) >= 0;
        const auto texture = [&](SceGxmTexture& out, void* pixels, unsigned width, unsigned height) {
            good = good && sceGxmTextureInitLinear(&out, pixels, SCE_GXM_TEXTURE_FORMAT_A8B8G8R8, width, height, 1) >= 0;
            if (!good) return;
            sceGxmTextureSetMinFilter(&out, SCE_GXM_TEXTURE_FILTER_LINEAR);
            sceGxmTextureSetMagFilter(&out, SCE_GXM_TEXTURE_FILTER_LINEAR);
            sceGxmTextureSetUAddrMode(&out, SCE_GXM_TEXTURE_ADDR_CLAMP);
            sceGxmTextureSetVAddrMode(&out, SCE_GXM_TEXTURE_ADDR_CLAMP);
        };
        for (unsigned i = 0; i < layout.pictures; ++i) {
            texture(light_.picture[i], at + LightStorage::picture * i, kLightWidth, kLightHeight);
            good = good && sceGxmColorSurfaceInit(&light_.surface[i], SCE_GXM_COLOR_FORMAT_A8B8G8R8,
                SCE_GXM_COLOR_SURFACE_LINEAR, SCE_GXM_COLOR_SURFACE_SCALE_NONE, SCE_GXM_OUTPUT_REGISTER_SIZE_32BIT,
                kLightWidth, kLightHeight, kLightWidth, at + LightStorage::picture * i) >= 0;
        }
        texture(light_.table_texture, light_.table_pixels, LightTable::columns, LightTable::rows);
        texture(light_.black, at + layout.black, 8, 8);
        good = good && sceGxmTextureInitTiled(&light_.depth, scene_depth_mem_.base, SCE_GXM_TEXTURE_FORMAT_X8U24_SD,
                                              unsigned(scene_width_), unsigned(scene_height_), 1) >= 0;
        if (!good) {
            if (log) log("render: no added light, its picture was refused");
            return false;
        }
        sceGxmTextureSetMinFilter(&light_.depth, SCE_GXM_TEXTURE_FILTER_POINT);
        sceGxmTextureSetMagFilter(&light_.depth, SCE_GXM_TEXTURE_FILTER_POINT);

        using Pass = LightPass;
        const struct { const char* name; unsigned constants, textures; } programs[Pass::kPrograms] = {
            {"sun_haze_f", 0x7f, 1u << Pass::kDepth},
            {"grade_light_f", 0, 7},
            {"grade_light_fade_f", 3u << Pass::kFade, 7},
            {"grade_light_death_f", 1u << Pass::kDeath | 1u << Pass::kDepthTerms, 7 | 1u << Pass::kDepth},
            {"glare_gather_f", 1u << Pass::kEdge, 1u << Pass::kScene | 1u << Pass::kLight | 1u << Pass::kDepth},
            {"glare_across_f", 1u << Pass::kStep, 1u << Pass::kScene},
            {"glare_down_f", 1u << Pass::kStep, 1u << Pass::kScene | 1u << Pass::kLight},
            {"grade_light_speed_f", 0, 7}};
        static const char* const constants[Pass::kConstants] = {"uRay", "uSun", "uDepth", "uDistance", "uAngle",
                                                                "uLimits", "uColor", "uFade", "uFadeGain", "uDeath",
                                                                "uDepth", "uEdge", "uStep"};
        static const char* const textures[Pass::kTextures] = {"tex", "table", "light", "depth"};
        for (int i = 0; i < Pass::kPrograms; ++i) {
            auto& p = light_.programs[i];
            if (i == Pass::kHaze && !sun_haze) continue;
            if (i >= Pass::kGather && i <= Pass::kDown && !bloom) continue;
            if (i == Pass::kGradeSpeed && !speed_.fs) continue;
            if (!load_program(programs[i].name, "app0:shaders", false, &p.fragment, log)) return false;
            const auto find = [&](const char* name) { return sceGxmProgramFindParameterByName(p.fragment.gxm, name); };
            bool whole = true;
            for (int k = 0; k < Pass::kConstants; ++k)
                if (programs[i].constants >> k & 1) whole = (p.constant[k] = find(constants[k])) && whole;
            for (int k = 0; k < Pass::kTextures; ++k) {
                if (!(programs[i].textures >> k & 1)) continue;
                const auto* sampler = find(textures[k]);
                if (sampler) p.unit[k] = sceGxmProgramParameterGetResourceIndex(sampler);
                whole = sampler && whole;
            }
            if (!whole || sceGxmShaderPatcherCreateFragmentProgram(
                    patcher_, p.fragment.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4, SCE_GXM_MULTISAMPLE_NONE, nullptr,
                    i == Pass::kGradeSpeed ? speed_.vertex.gxm : prog_tex_v_.gxm, &p.fs) < 0) {
                if (log) log((std::string("render: no added light, bad program ") + programs[i].name).c_str());
                return false;
            }
        }
        return true;
    }();
    if (!ready) release_light_pass();
    else {
        (light_.memory.cdram ? stats_.cdram_bytes : stats_.user_bytes) += light_.memory.size;
        if (log) log((std::string("render: added light on:") + (sun_haze ? " haze" : "") + (bloom ? " glare" : "")).c_str());
    }
    return ready;
}

void Renderer::release_light_pass() {
    for (auto& p : light_.programs) {
        if (p.fs) sceGxmShaderPatcherReleaseFragmentProgram(patcher_, p.fs);
        if (p.fragment.id) sceGxmShaderPatcherUnregisterProgram(patcher_, p.fragment.id);
        std::free(p.fragment.data);
    }
    if (light_.target) sceGxmDestroyRenderTarget(light_.target);
    free_block(&light_.memory);
    light_ = {};
}

void Renderer::prepare_light(const Camera& camera, bool new_colours) {
    if (!light_.target) return;
    light_.stale = light_.stale || new_colours;
    cheap_.stale = cheap_.stale || new_colours;
    const auto& haze = post_lut_.camera.settings().haze;
    light_.haze = sun_haze ? SunHazeTerms(haze, camera, float(width_) / height_, exposure_) : SunHazeTerms();
    light_.glare = GlareTerms(exposure_, camera.znear, camera.zfar, scene_width_, scene_height_);
    if (fog_.ready) fog_.terms = HeightFogTerms(post_lut_.camera.fog(), camera, float(width_) / height_, exposure_);
    if (charged_.ready) charged_.terms = ChargedTerms(post_lut_.fade.charged, exposure_);
    const bool late = fog_.terms.seen() || charged_.terms.seen();
    light_.seen = bloom || light_.haze.seen || late;
    uber_.key = 0;
    if (!light_.seen) return;
    if (uber_.ready && (!light_.haze.seen || SunHazeMesh(light_.haze).fits)) {
        const unsigned layers = fog_.terms.seen() ? fog_.terms.layers() : 0;
        uber_.key = unsigned(light_.haze.seen) | (unsigned(bloom) << 1) | (unsigned(charged_.terms.seen()) << 2)
                  | ((layers == 4 ? 3 : layers) << 3);
    }
    // The cheap last pass has a table of its own. A fade, a death and a hit keep their programs.
    const bool other = (fade_.fs && screen_fade_.amount > 0.f) || death_.shows(screen_fade_) || (speed_.shows() && !cheap_grade_.ready) ||
                       (hit_.target && hit_.now.shown());
    const bool direct = cheap_.direct = cheap_.ready && !other && (bloom || late || SunHazeMesh(light_.haze).fits);
    bool& stale = direct ? cheap_.stale : light_.stale;
    const unsigned slot = (direct ? cheap_.slots : light_.slots).bind(frame_index_, stale);
    if (!stale) return;
    const auto bytes = direct && !uber_post ? LightTable::direct_bytes : LightTable::bytes;
    auto* pixels = (direct ? cheap_.table_pixels : light_.table_pixels) + slot * (bytes / sizeof(uint32_t));
    if (direct && uber_post) light_.table->build_swizzled(post_lut_, pixels);
    else if (direct) light_.table->build_direct(post_lut_, pixels);
    else light_.table->build(post_lut_, pixels);
    sceGxmTextureSetData(direct ? &cheap_.table_texture : &light_.table_texture, pixels);
    new_light_table_ = true;
    stale = false;
}

// The flash of the slow time has no use for the depth; a death over the light has.
bool Renderer::light_reads_depth() const {
    if (!light_.seen || !depth_when_read) return light_.seen;
    return (bloom && !uber_.key) || light_.haze.seen || fog_.terms.seen() || death_.shows(screen_fade_);
}

// The haze first, as on the PC: what it lifts above white glows too. The scenes of one context run in order.
void Renderer::draw_light_picture() {
    if (uber_.key) {
        if (bloom) {
            draw_cheap_step(CheapLight::kGlow);
            draw_cheap_step(CheapLight::kBlur);
        }
        draw_uber();
        return;
    }
    if (cheap_.ready) {
        draw_cheap_light();
        if (fog_.terms.seen()) draw_fog();
        if (charged_.terms.seen()) draw_charged();
        return;
    }
    if (light_.haze.seen) draw_light_step(LightPass::kHaze);
    if (!bloom) return;
    for (auto step : {LightPass::kGather, LightPass::kAcross, LightPass::kDown}) draw_light_step(step);
}

void Renderer::draw_light_step(LightPass::Which which) {
    const bool across = which == LightPass::kAcross;
    const int to = which == LightPass::kHaze && bloom ? 2 : across ? 1 : 0;
    sceGxmBeginScene(context_, 0, light_.target, nullptr, nullptr, nullptr, &light_.surface[to], nullptr);
    sceGxmSetDefaultRegionClipAndViewport(context_, kLightWidth, kLightHeight);
    sceGxmSetVertexProgram(context_, vertex_program_);
    set_identity_wvp();
    const auto& p = light_.programs[which];
    sceGxmSetFragmentProgram(context_, p.fs);
    sceGxmSetCullMode(context_, SCE_GXM_CULL_NONE);
    sceGxmSetTwoSidedEnable(context_, SCE_GXM_TWO_SIDED_DISABLED);
    sceGxmSetFrontDepthFunc(context_, SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetFrontDepthWriteEnable(context_, SCE_GXM_DEPTH_WRITE_DISABLED);
    void* uniforms = nullptr;
    sceGxmReserveFragmentDefaultUniformBuffer(context_, &uniforms);
    const auto& t = light_.haze;
    const auto& g = light_.glare;
    const struct { LightPass::Constant constant; const float* values; unsigned count; } terms[] = {
        {LightPass::kRay, t.ray, 4}, {LightPass::kSun, t.sun, 3}, {LightPass::kDepthRange, t.depth, 2},
        {LightPass::kDistance, t.distance, 2}, {LightPass::kAngle, t.angle, 4}, {LightPass::kLimits, t.limits, 4},
        {LightPass::kColor, t.color, 4}, {LightPass::kEdge, g.edge, 4},
        {LightPass::kStep, across ? g.across : g.down, across ? 2u : 3u}};
    for (const auto& term : terms)
        if (p.constant[term.constant]) sceGxmSetUniformDataF(uniforms, p.constant[term.constant], 0, term.count, term.values);
    if (which != LightPass::kHaze)
        sceGxmSetFragmentTexture(context_, p.unit[LightPass::kScene], which == LightPass::kGather ? &scene_texture_ :
                                 &light_.picture[across ? 0 : 1]);
    if (which == LightPass::kGather || which == LightPass::kDown)
        sceGxmSetFragmentTexture(context_, p.unit[LightPass::kLight], light_.haze.seen ? &light_.picture[2] : &light_.black);
    if (which == LightPass::kHaze || which == LightPass::kGather)
        sceGxmSetFragmentTexture(context_, p.unit[LightPass::kDepth], &light_.depth);
    sceGxmSetVertexStream(context_, 0, upscale_vertices_);
    sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, ui_indices_, 6);
    ++draw_calls_;
    static constexpr GpuScene::Id ids[] = {GpuScene::Haze, GpuScene::Glare, GpuScene::GlareAcross, GpuScene::GlareDown};
    end_scene(ids[which == LightPass::kHaze ? 0 : which == LightPass::kGather ? 1 : across ? 2 : 3]);
}

void Renderer::bind_light_grade(bool fades) {
    const bool dies = !fades && death_.shows(screen_fade_);
    if (cheap_.direct) {
        const bool fogged = fog_.terms.seen();
        const auto& cheap = cheap_.programs[CheapLight::kGrade];
        const unsigned* unit = fogged ? fog_.last.unit : cheap.unit;
        sceGxmSetFragmentProgram(context_, fogged ? fog_.last.fs : cheap.fs);
        sceGxmSetFragmentTexture(context_, unit[0], &scene_texture_);
        sceGxmSetFragmentTexture(context_, unit[1], &cheap_.table_texture);
        sceGxmSetFragmentTexture(context_, unit[2], light_texture());
        return;
    }
    const auto& p = light_.programs[fades ? LightPass::kGradeFade : dies ? LightPass::kGradeDeath : LightPass::kGrade];
    sceGxmSetFragmentProgram(context_, p.fs);
    void* uniforms = nullptr;
    if (fades || dies) sceGxmReserveFragmentDefaultUniformBuffer(context_, &uniforms);
    if (fades) {
        const auto& c = screen_fade_.color;
        const float color[4] = {c[0], c[1], c[2], screen_fade_.power()}, gain = screen_fade_.gain();
        sceGxmSetUniformDataF(uniforms, p.constant[LightPass::kFade], 0, 4, color);
        sceGxmSetUniformDataF(uniforms, p.constant[LightPass::kFadeGain], 0, 1, &gain);
    } else if (dies) {
        float terms[3];
        screen_fade_.death_terms(terms);
        sceGxmSetUniformDataF(uniforms, p.constant[LightPass::kDeath], 0, 3, terms);
        sceGxmSetUniformDataF(uniforms, p.constant[LightPass::kDepthTerms], 0, 2, death_.depth_values);
        sceGxmSetFragmentTexture(context_, p.unit[LightPass::kDepth], &light_.depth);
    }
    sceGxmSetFragmentTexture(context_, p.unit[LightPass::kScene], &scene_texture_);
    sceGxmSetFragmentTexture(context_, p.unit[LightPass::kTable], &light_.table_texture);
    sceGxmSetFragmentTexture(context_, p.unit[LightPass::kLight], light_texture());
}

bool Renderer::create_speed_blur(LogFn log) {
    const bool ready = [&] {
        if (!load_program("speed_v", "app0:shaders", true, &speed_.vertex, log) ||
            !load_program("grade_speed_f", "app0:shaders", false, &speed_.fragment, log)) return false;
        const auto find = [](const Program& p, const char* name) { return sceGxmProgramFindParameterByName(p.gxm, name); };
        const auto *scene = find(speed_.fragment, "tex"), *table = find(speed_.fragment, "postLut");
        const auto *place = find(speed_.vertex, "aPosition"), *texture = find(speed_.vertex, "aTexcoord");
        speed_.constant = find(speed_.vertex, "uSpeed");
        if (!scene || !table || !place || !texture || !speed_.constant) return false;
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
        if (sceGxmShaderPatcherCreateVertexProgram(patcher_, speed_.vertex.id, inputs, 2, &stream, 1, &speed_.vs) < 0)
            return false;
        speed_.scene = sceGxmProgramParameterGetResourceIndex(scene);
        speed_.table = sceGxmProgramParameterGetResourceIndex(table);
        const SpeedMesh mesh;
        std::copy_n(mesh.longest, SpeedMesh::rings, speed_.longest);
        const size_t vertices = mesh.points.size() * sizeof(ScreenVertex);
        if (!alloc_block(&speed_.mesh, vertices + sizeof mesh.indices, SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
                         SCE_GXM_MEMORY_ATTRIB_READ, "me_speed_blur", log)) return false;
        auto* out = static_cast<ScreenVertex*>(speed_.mesh.base);
        for (const auto& p : mesh.points) *out++ = {p.x, p.y, p.line, PostLut::half(p.u), PostLut::half(p.v), {}};
        speed_.indices = reinterpret_cast<uint16_t*>(out);
        std::memcpy(speed_.indices, mesh.indices.data(), sizeof mesh.indices);
        if (sceGxmShaderPatcherCreateFragmentProgram(patcher_, speed_.fragment.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
                SCE_GXM_MULTISAMPLE_NONE, nullptr, speed_.vertex.gxm, &speed_.fs) < 0) return false;
        // The line of a pixel can leave the screen.
        sceGxmTextureSetUAddrMode(&scene_texture_, SCE_GXM_TEXTURE_ADDR_CLAMP);
        sceGxmTextureSetVAddrMode(&scene_texture_, SCE_GXM_TEXTURE_ADDR_CLAMP);
        return true;
    }();
    if (!ready) release_speed_blur();
    if (log) log(ready ? "render: speed blur on" : "render: no speed blur, its program or mesh was refused");
    return ready;
}

void Renderer::release_speed_blur() {
    if (speed_.fs) sceGxmShaderPatcherReleaseFragmentProgram(patcher_, speed_.fs);
    if (speed_.vs) sceGxmShaderPatcherReleaseVertexProgram(patcher_, speed_.vs);
    for (auto* program : {&speed_.vertex, &speed_.fragment}) {
        if (program->id) sceGxmShaderPatcherUnregisterProgram(patcher_, program->id);
        std::free(program->data);
    }
    free_block(&speed_.mesh);
    speed_ = {};
}

// After draw_upscale_quad has set the states and the program without blur.
void Renderer::draw_speed_grade() {
    sceGxmSetVertexStream(context_, 0, speed_.mesh.base);
    if (light_.seen) {
        bind_light_grade(false);
    } else {
        sceGxmSetFragmentTexture(context_, post_lut_unit_, post_direct_ ? &post_small_texture_ : &post_lut_texture_);
        sceGxmSetFragmentTexture(context_, post_texture_unit_, &scene_texture_);
    }
    constexpr unsigned middle = 3 * SpeedMesh::steps, ring = 6 * SpeedMesh::steps * SpeedMesh::rings;
    sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, speed_.indices, middle);
    if (cheap_grade_.ready && (!light_.seen || cheap_.direct)) {
        ++draw_calls_;
        return draw_cheap_rings();
    }
    const auto& lit = light_.programs[LightPass::kGradeSpeed];
    sceGxmSetFragmentProgram(context_, light_.seen ? lit.fs : speed_.fs);
    sceGxmSetVertexProgram(context_, speed_.vs);
    void* uniforms = nullptr;
    sceGxmReserveVertexDefaultUniformBuffer(context_, &uniforms);
    sceGxmSetUniformDataF(uniforms, speed_.constant, 0, 1, &speed_.amount);
    if (light_.seen) {
        sceGxmSetFragmentTexture(context_, lit.unit[LightPass::kScene], &scene_texture_);
        sceGxmSetFragmentTexture(context_, lit.unit[LightPass::kTable], &light_.table_texture);
        sceGxmSetFragmentTexture(context_, lit.unit[LightPass::kLight], light_texture());
    } else {
        sceGxmSetFragmentTexture(context_, speed_.table, &post_lut_texture_);
        sceGxmSetFragmentTexture(context_, speed_.scene, &scene_texture_);
    }
    sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, speed_.indices + middle, ring);
    draw_calls_ += 2;
}
}}  // namespace amr::vita
#endif
