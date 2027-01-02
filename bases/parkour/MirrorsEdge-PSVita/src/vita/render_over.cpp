// What a long fall and the scope of a rifle do to the finished picture: one more draw, blended with
// the pixel that is there. So they go over every last pass alike, and cost nothing while they do not show.
#ifdef ME_VITA
#include <psp2/gxm.h>
#include <psp2/kernel/processmgr.h>

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "core/vfs.h"
#include "core/vita_paths.h"
#include "vita/render.h"

namespace amr { namespace vita {
namespace {
std::vector<uint8_t> small_file(const char* path, size_t most) {
    std::vector<uint8_t> data;
    if (std::FILE* file = amr::vfs::open_stdio(path)) {
        data.resize(most + 1);
        data.resize(std::fread(data.data(), 1, data.size(), file));
        std::fclose(file);
    }
    return data;
}
}  // namespace

bool Renderer::load_over(const char* name, SceGxmProgram const* vertex, bool darkens, OverPass::Step& step, LogFn log) {
    SceGxmBlendInfo blend{};
    blend.colorFunc = blend.alphaFunc = SCE_GXM_BLEND_FUNC_ADD;
    blend.colorSrc = darkens ? SCE_GXM_BLEND_FACTOR_ZERO : SCE_GXM_BLEND_FACTOR_SRC_ALPHA;
    blend.colorDst = darkens ? SCE_GXM_BLEND_FACTOR_SRC_COLOR : SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.alphaSrc = SCE_GXM_BLEND_FACTOR_ZERO, blend.alphaDst = SCE_GXM_BLEND_FACTOR_ONE;
    blend.colorMask = SCE_GXM_COLOR_MASK_ALL;
    if (!load_program(name, "app0:shaders", false, &step.fragment, log) ||
        sceGxmShaderPatcherCreateFragmentProgram(patcher_, step.fragment.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
            SCE_GXM_MULTISAMPLE_NONE, &blend, vertex, &step.fs) < 0) return false;
    static const char* const names[] = {"tex", "table", "light"};
    for (int i = 0; i < 3; ++i)
        if (const auto* p = sceGxmProgramFindParameterByName(step.fragment.gxm, names[i])) step.unit[i] = int(sceGxmProgramParameterGetResourceIndex(p));
    step.much = sceGxmProgramFindParameterByName(step.fragment.gxm, "uMuch");
    return step.unit[0] >= 0;
}

bool Renderer::fall_vertex(const char* name, Program& vertex, SceGxmVertexProgram** vs, LogFn log) {
    if (!load_program(name, "app0:shaders", true, &vertex, log)) return false;
    const auto *place = sceGxmProgramFindParameterByName(vertex.gxm, "aPosition"), *at = sceGxmProgramFindParameterByName(vertex.gxm, "aAt");
    if (!place || !at) return false;
    SceGxmVertexAttribute inputs[2]{};
    for (int i = 0; i < 2; ++i) {
        inputs[i].offset = uint16_t(i * 2 * sizeof(float));
        inputs[i].format = SCE_GXM_ATTRIBUTE_FORMAT_F32;
        inputs[i].componentCount = 2;
        inputs[i].regIndex = uint16_t(sceGxmProgramParameterGetResourceIndex(i ? at : place));
    }
    SceGxmVertexStream stream{};
    stream.stride = sizeof(FallGrid::Vertex);
    stream.indexSource = SCE_GXM_INDEX_SOURCE_INDEX_16BIT;
    return sceGxmShaderPatcherCreateVertexProgram(patcher_, vertex.id, inputs, 2, &stream, 1, vs) >= 0;
}

void Renderer::create_over(LogFn log) {
    auto& o = over_;
    // With effects off, leave the memory free until a weapon actually asks for its scope.
    if (!screen_effects) {
        o.scope_pending = true;
        return;
    }
    if (!o.clouds.read(small_file(AMR_VITA_DATA_ROOT "/ui/taser.fx", TaserPicture::bytes))) {
        if (log) log("render: no taser.fx, a long fall does not change the picture");
    } else {
        constexpr size_t grid = FallGrid::points * sizeof(FallGrid::Vertex);
        o.falls = [&] {
            if (!fall_vertex("over_fall_v", o.vertex, &o.vs, log) ||
                !alloc_block(&o.mesh, grid * 2 + FallGrid::corners * sizeof(uint16_t), SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
                             SCE_GXM_MEMORY_ATTRIB_READ, "me_fall_grid", log)) return false;
            if (!load_over("over_fall_f", o.vertex.gxm, false, o.fall, log) || !load_over("over_fall_light_f", o.vertex.gxm, false, o.lit_fall, log)) return false;
            if (o.fall.unit[1] < 0 || !o.fall.much || o.lit_fall.unit[1] < 0 || o.lit_fall.unit[2] < 0 || !o.lit_fall.much) return false;
            auto* mesh = static_cast<uint8_t*>(o.mesh.base);
            for (int i = 0; i < 2; ++i) o.vertices[i] = reinterpret_cast<FallGrid::Vertex*>(mesh + grid * i);
            o.indices = reinterpret_cast<uint16_t*>(mesh + grid * 2);
            FallGrid::indices(o.indices);
            return true;
        }();
        if (log) log(o.falls ? "render: picture of a long fall on" : "render: no picture of a long fall, a program was refused");
    }
    create_scope(log);
}

bool Renderer::set_over_picture(const MeOverPicture& over) {
    over_.now = over;
    if (over.scope && over_.scope_pending) create_scope(log_);
    return over.scope && over_.scopes;
}

void Renderer::create_scope(LogFn log) {
    auto& o = over_;
    o.scope_pending = false;
    ScopePicture scope;
    if (!scope.read(small_file(AMR_VITA_DATA_ROOT "/ui/scope.fx", size_t(ScopePicture::most) * ScopePicture::most + 12))) {
        if (log) log("render: no scope.fx, the scope does not change the picture");
        return;
    }
    o.scopes = [&] {
        if (!load_over("over_scope_f", prog_tex_v_.gxm, true, o.scope, log) ||
            !alloc_block(&o.memory, scope.part.size(), SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, SCE_GXM_MEMORY_ATTRIB_READ, "me_scope", log)) return false;
        std::memcpy(o.memory.base, scope.part.data(), scope.part.size());
        if (sceGxmTextureInitLinear(&o.glass, o.memory.base, SCE_GXM_TEXTURE_FORMAT_U8_R111, unsigned(scope.width), unsigned(scope.height), 1) < 0) return false;
        sceGxmTextureSetMinFilter(&o.glass, SCE_GXM_TEXTURE_FILTER_LINEAR);
        sceGxmTextureSetMagFilter(&o.glass, SCE_GXM_TEXTURE_FILTER_LINEAR);
        sceGxmTextureSetUAddrMode(&o.glass, SCE_GXM_TEXTURE_ADDR_CLAMP);
        sceGxmTextureSetVAddrMode(&o.glass, SCE_GXM_TEXTURE_ADDR_CLAMP);
        return true;
    }();
    if (log) log(o.scopes ? "render: picture of the scope on" : "render: no picture of the scope, it was refused");
}

void Renderer::release_over() {
    auto& o = over_;
    for (auto* step : {&o.fall, &o.lit_fall, &o.scope}) {
        if (step->fs) sceGxmShaderPatcherReleaseFragmentProgram(patcher_, step->fs);
        if (step->fragment.id) sceGxmShaderPatcherUnregisterProgram(patcher_, step->fragment.id);
        std::free(step->fragment.data);
    }
    if (o.vs) sceGxmShaderPatcherReleaseVertexProgram(patcher_, o.vs);
    if (o.vertex.id) sceGxmShaderPatcherUnregisterProgram(patcher_, o.vertex.id);
    std::free(o.vertex.data);
    free_block(&o.mesh);
    free_block(&o.memory);
    o = {};
}

FallGrid::Vertex* Renderer::fill_fall() {
    auto& o = over_;
    // Two copies: the frame before may still read its own.
    auto* vertices = o.vertices[o.frame ^= 1];
    const auto from = sceKernelGetProcessTimeWide();
    FallGrid::fill(FallTerms(o.now.fall, o.now.time, o.clouds), o.clouds, vertices);
    const auto spent = unsigned(sceKernelGetProcessTimeWide() - from);
    ++o.grids, o.grid_us += spent, o.grid_most = std::max(o.grid_most, spent);
    return vertices;
}

// Speed, hit, death and fade retain their own last programs and the separate overlay.
bool Renderer::draw_uber_over() {
    const auto& o = over_;
    const bool fall = o.falls && o.now.fall > 0;
    const bool scope = o.scopes && o.now.scope;
    if ((!fall && !scope) || !(light_.seen ? cheap_.direct : post_direct_)) return false;
    const auto& step = uber_.over[unsigned(fall) | (unsigned(scope) << 1) | (unsigned(light_.seen) << 2)];
    if (!step.fs) return false;
    sceGxmSetFragmentProgram(context_, step.fs);
    if (fall) {
        sceGxmSetVertexProgram(context_, uber_.vs);
        void* uniforms = nullptr;
        sceGxmReserveFragmentDefaultUniformBuffer(context_, &uniforms);
        sceGxmSetUniformDataF(uniforms, step.constants[0], 0, 1, &o.now.fall);
    }
    const SceGxmTexture* textures[] = {&scene_texture_, light_.seen ? &cheap_.table_texture : &post_direct_texture_,
                                       light_texture(), &o.glass};
    for (int i = 0; i < 4; ++i)
        if (step.units[i] >= 0) sceGxmSetFragmentTexture(context_, unsigned(step.units[i]), textures[i]);
    sceGxmSetVertexStream(context_, 0, fall ? fill_fall() : upscale_vertices_);
    sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16,
               fall ? o.indices : ui_indices_, fall ? FallGrid::corners : 6);
    ++draw_calls_;
    return true;
}

// After draw_upscale_quad, which has set the states. The fade and the picture of a death cover a fall.
void Renderer::draw_over() {
    auto& o = over_;
    if (o.falls && o.now.fall > 0 && !(fade_.fs && screen_fade_.amount > 0.f) && !death_.shows(screen_fade_)) {
        auto* vertices = fill_fall();
        const bool lit = light_.seen && cheap_.direct;
        const auto& p = lit ? o.lit_fall : o.fall;
        sceGxmSetVertexProgram(context_, o.vs);
        sceGxmSetFragmentProgram(context_, p.fs);
        void* uniforms = nullptr;
        sceGxmReserveFragmentDefaultUniformBuffer(context_, &uniforms);
        sceGxmSetUniformDataF(uniforms, p.much, 0, 1, &o.now.fall);
        sceGxmSetFragmentTexture(context_, unsigned(p.unit[0]), &scene_texture_);
        sceGxmSetFragmentTexture(context_, unsigned(p.unit[1]), lit ? &cheap_.table_texture : &post_direct_texture_);
        if (lit) sceGxmSetFragmentTexture(context_, unsigned(p.unit[2]), light_texture());
        sceGxmSetVertexStream(context_, 0, vertices);
        sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, o.indices, FallGrid::corners);
        ++draw_calls_;
    }
    if (o.grids && !(o.now.fall > 0)) {  // the fall is over: what its grid took the processor
        char line[96];
        std::snprintf(line, sizeof line, "render: long fall, %u frames, grid %u us each, %u at most", o.grids, o.grid_us / o.grids, o.grid_most);
        if (log_) log_(line);
        o.grids = o.grid_us = o.grid_most = 0;
    }
    if (o.scopes && o.now.scope) {
        sceGxmSetVertexProgram(context_, vertex_program_);
        set_identity_wvp();
        sceGxmSetFragmentProgram(context_, o.scope.fs);
        sceGxmSetFragmentTexture(context_, unsigned(o.scope.unit[0]), &o.glass);
        sceGxmSetVertexStream(context_, 0, upscale_vertices_);
        sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, ui_indices_, 6);
        ++draw_calls_;
    }
}
}}  // namespace amr::vita
#endif
