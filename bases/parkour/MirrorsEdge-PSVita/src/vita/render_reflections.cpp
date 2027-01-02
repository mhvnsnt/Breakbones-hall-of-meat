// The real reflections: mirror_file.h says what each surface shows.
#ifdef ME_VITA
#include <psp2/gxm.h>
#include <psp2/kernel/sysmem.h>

#include <cstdio>
#include <cstdlib>

#include "vita/level_resident.h"
#include "vita/render.h"

namespace amr { namespace vita {

// `path`: levels.mirror. `sources`: the scenes of the level pack, which must be the same.
bool Renderer::create_mirrors(const std::string& path, const std::vector<Sha256Digest>& sources, LogFn log) {
    release_mirrors();
    const char* why = "";
    const bool ready = [&] {
        auto& m = mirrors_;
        why = "levels.mirror is missing or not whole";
        if (!m.file.open(path)) return false;
        why = "levels.mirror is of other scenes";
        if (m.file.sources != sources) return false;
        if (sources.empty() || !m.file.sky_bytes) return false;
        why = "no memory";
        const auto count = levels_->directory().header.capacity[levels::Vertex] / sizeof(SceneVertex);
        if (!count || !alloc_block(&m.frames, count * sizeof(MirrorFrame), SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
                                   SCE_GXM_MEMORY_ATTRIB_READ, "me_ref_frames", log)) return false;
        if (!alloc_block(&m.pictures, m.file.sky_bytes, SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, SCE_GXM_MEMORY_ATTRIB_READ, "me_mirror_sky", log)) return false;
        why = "levels.mirror is not whole";
        if (!m.file.load(m.pictures.base)) return false;
        why = "a picture is refused";
        for (const auto& s : m.file.skies) {
            Texture texture;
            if (!describe_texture(&texture, static_cast<uint8_t*>(m.pictures.base) + s.at, SCE_GXM_TEXTURE_FORMAT_UBC1, s.side, s.side,
                                  s.levels, s.bytes, true, "mirror", log)) return false;
            sceGxmTextureSetUAddrMode(&texture.gxm, SCE_GXM_TEXTURE_ADDR_CLAMP);
            sceGxmTextureSetVAddrMode(&texture.gxm, SCE_GXM_TEXTURE_ADDR_CLAMP);
            m.skies.push_back(texture.gxm);
        }

        why = "a program is refused";
        if (!load_program("tex_reflection_v", "app0:shaders", true, &m.vertex, log)) return false;
        const auto vertex = [&](const char* name) { return sceGxmProgramFindParameterByName(m.vertex.gxm, name); };
        const struct { const char* name; uint8_t offset, format, count; } inputs[4] = {
            {"aPosition", 0, SCE_GXM_ATTRIBUTE_FORMAT_F32, 3}, {"aTexcoord", 12, SCE_GXM_ATTRIBUTE_FORMAT_F16, 2},
            {"aLightmap", 16, SCE_GXM_ATTRIBUTE_FORMAT_F32, 2}, {"aTurn", 0, SCE_GXM_ATTRIBUTE_FORMAT_S8N, 4}};
        SceGxmVertexAttribute a[4]{};
        for (int i = 0; i < 4; ++i) {
            const auto* p = vertex(inputs[i].name);
            if (!p) return false;
            a[i].offset = inputs[i].offset;
            a[i].format = inputs[i].format;
            a[i].componentCount = inputs[i].count;
            a[i].regIndex = sceGxmProgramParameterGetResourceIndex(p);
        }
        a[3].streamIndex = 1;
        SceGxmVertexStream stream[2]{};
        stream[0].stride = sizeof(SceneVertex);
        stream[1].stride = sizeof(MirrorFrame);
        stream[0].indexSource = stream[1].indexSource = SCE_GXM_INDEX_SOURCE_INDEX_16BIT;
        m.wvp = vertex("wvp");
        m.eye = vertex("uEye");
        SceGxmBlendInfo glass{};  // as the other glass
        glass.colorFunc = glass.alphaFunc = SCE_GXM_BLEND_FUNC_ADD;
        glass.colorSrc = glass.alphaSrc = SCE_GXM_BLEND_FACTOR_SRC_ALPHA;
        glass.colorDst = glass.alphaDst = SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        glass.colorMask = SCE_GXM_COLOR_MASK_ALL;
        const SceGxmBlendInfo* const blends[2] = {nullptr, &glass};
        if (!m.wvp || !m.eye || sceGxmShaderPatcherCreateVertexProgram(patcher_, m.vertex.id, a, 4, stream, 2, &m.vs[0]) < 0) return false;
        a[2].format = SCE_GXM_ATTRIBUTE_FORMAT_F16;
        a[2].componentCount = 4;
        if (sceGxmShaderPatcherCreateVertexProgram(patcher_, m.vertex.id, a, 4, stream, 2, &m.vs[1]) < 0) return false;
        const char* const names[3][2] = {
            {"tex_reflection_f", "tex_reflection_fresnel_f"},
            {"tex_reflection_srgb_f", "tex_reflection_srgb_fresnel_f"},
            {"tex_reflection_vc_f", "tex_reflection_vc_fresnel_f"}};
        for (int mode = 0; mode < 3; ++mode) for (int angle = 0; angle < 2; ++angle) {
            auto& f = m.fragment[mode][angle];
            if (!load_program(names[mode][angle], "app0:shaders", false, &f.program, log)) return false;
            // Opaque draws share this program with glass. Keep hidden surface removal available.
            if (sceGxmProgramIsDiscardUsed(f.program.gxm)) return false;
            const auto param = [&](const char* name) { return sceGxmProgramFindParameterByName(f.program.gxm, name); };
            const auto sampler = [&](const char* name, unsigned& unit) {
                const auto* p = param(name);
                if (!p) return false;
                unit = sceGxmProgramParameterGetResourceIndex(p);
                return true;
            };
            f.tint = param("uTint");
            f.at = param("uMirrorAt");
            f.by = param("uMirrorBy");
            f.mean = param("uSkyMean");
            if (!f.tint || !f.at || !f.by || !f.mean || !sampler("tex", f.picture) || !sampler("texSky", f.sky)) return false;
            if (mode != 2 && !sampler("texLm", f.light)) return false;
            if (angle && !(f.opacity = param("uOpacity"))) return false;
            for (int i = 0; i < 2; ++i)
                if (sceGxmShaderPatcherCreateFragmentProgram(patcher_, f.program.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
                                                             SCE_GXM_MULTISAMPLE_NONE, blends[i], m.vertex.gxm, &f.fs[i]) < 0) return false;
        }
        levels_->reflections_file = &m.file;
        levels_->reflection_frames = static_cast<MirrorFrame*>(m.frames.base);
        return true;
    }();
    char line[160];
    if (ready) std::snprintf(line, sizeof line, "render: reflections on, %u materials, %u pictures of %u KB",
                             unsigned(mirrors_.file.looks.size()), unsigned(mirrors_.skies.size()), unsigned(mirrors_.file.sky_bytes / 1024));
    else std::snprintf(line, sizeof line, "render: no reflections, %s", why);
    if (!ready) release_mirrors();
    if (log) log(line);
    return ready;
}

void Renderer::release_mirrors() {
    auto& m = mirrors_;
    for (auto* vs : m.vs) if (vs) sceGxmShaderPatcherReleaseVertexProgram(patcher_, vs);
    const auto release = [&](Program& program) {
        if (program.id) sceGxmShaderPatcherUnregisterProgram(patcher_, program.id);
        std::free(program.data);
    };
    for (auto& mode : m.fragment) for (auto& f : mode) {
        for (auto* fs : f.fs) if (fs) sceGxmShaderPatcherReleaseFragmentProgram(patcher_, fs);
        release(f.program);
    }
    release(m.vertex);
    free_block(&m.frames);
    free_block(&m.pictures);
    m = {};
}

// The levels on the screen have changed, and with them the places of their materials.
void Renderer::place_mirrors() {
    auto& m = mirrors_;
    m.materials.clear();
    if (!m.vs[0]) return;
    for (const auto* chunk : levels_->visible()) {
        if (!chunk->has_frames) continue;
        const auto& entry = levels_->directory().levels[chunk->level];
        const auto found = m.file.levels.find(entry.name);
        if (found == m.file.levels.end()) continue;
        const auto& level = found->second;
        if (level.materials != chunk->scene.materials.size() || level.vertices != entry.vertices.bytes / sizeof(SceneVertex)) continue;
        m.materials.resize(size_t(chunk->material) + level.materials);
        for (const auto& row : level.rows) {
            const auto& look = m.file.looks[row.look];
            const auto flags = chunk->scene.materials[row.material].flags;
            // As in me_mirror_rows.h, exclude the only source of variable emission.
            if ((flags & kMaterialRunnerVision) || (reflections_strong && !strong_reflection(look, flags))) continue;
            m.materials[size_t(chunk->material) + row.material] = &look;
        }
    }
}

// A material change can leave both programs and the sky in place. The eye and
// transform are constant for every static surface in the pass.
bool Renderer::bind_mirror(MirrorState& state, const MirrorLook& look, bool glass, bool vertex_light, const float wvp[16],
                           const Camera& camera, const float tint[4], bool srgb, const SceGxmTexture* picture) {
    auto& m = mirrors_;
    const auto& f = m.fragment[vertex_light ? 2 : int(srgb)][look.opacity[2] > 0];
    if (state.vp != m.vs[vertex_light]) {
        state.vp = m.vs[vertex_light];
        ++surface_counts_.vp;
        sceGxmSetVertexProgram(context_, state.vp);
        void* vertex = nullptr;
        if (sceGxmReserveVertexDefaultUniformBuffer(context_, &vertex) < 0 || !vertex) return false;
        const float eye[4] = {camera.x, camera.y, camera.z, vertex_light ? vertex_exposure_ : 1.f};
        sceGxmSetUniformDataF(vertex, m.wvp, 0, 16, wvp);
        sceGxmSetUniformDataF(vertex, m.eye, 0, 4, eye);
    }
    if (state.fp != f.fs[glass]) {
        state.fp = f.fs[glass];
        ++surface_counts_.fp;
        sceGxmSetFragmentProgram(context_, state.fp);
        // Texture unit numbers belong to the selected program.
        state.picture = state.sky = state.light = nullptr;
        state.light_unit = f.light;
    }
    void* fragment = nullptr;
    if (sceGxmReserveFragmentDefaultUniformBuffer(context_, &fragment) < 0 || !fragment) return false;
    const float exposure = vertex_light ? 1.f : exposure_;
    const float at[3] = {look.at[0] * exposure, look.at[1] * exposure, look.at[2] * exposure};
    // Vertex lighting restores exposure after gamma, exactly once.
    float base[4] = {tint[0],tint[1],tint[2],tint[3]};
    if (vertex_light && vertex_exposure_ > 0) for (int k = 0; k < 3; ++k) base[k] /= vertex_exposure_;
    sceGxmSetUniformDataF(fragment, f.tint, 0, 4, base);
    sceGxmSetUniformDataF(fragment, f.at, 0, 3, at);
    sceGxmSetUniformDataF(fragment, f.by, 0, 3, look.by);
    sceGxmSetUniformDataF(fragment, f.mean, 0, 3, look.mean);
    if (f.opacity) sceGxmSetUniformDataF(fragment, f.opacity, 0, 3, look.opacity);
    if (state.picture != picture) {
        sceGxmSetFragmentTexture(context_, f.picture, picture);
        state.picture = picture;
    }
    if (state.sky != &m.skies[look.sky]) {
        state.sky = &m.skies[look.sky];
        sceGxmSetFragmentTexture(context_, f.sky, state.sky);
    }
    return true;
}
}}  // namespace amr::vita
#endif
