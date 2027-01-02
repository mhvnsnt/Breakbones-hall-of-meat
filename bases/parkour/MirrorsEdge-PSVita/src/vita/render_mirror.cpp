// The mirrors of a level: docs/engine/rule-mirrors-of-a-level.md. The picture is a second view (render_second.cpp); the surface
// that shows it is drawn once more over the frame, with what the mirror adds to it.
#ifdef ME_VITA
#include <psp2/gxm.h>
#include <psp2/kernel/processmgr.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>
#include <vector>

#include "vita/me_scene_material.h"
#include "vita/mirror_upload.h"
#include "vita/render.h"

namespace amr { namespace vita {

bool Renderer::create_mirror(LogFn log) {
    static const char* const names[] = {"tex", "texLm", "mirror"};
    auto& m = mirror_;
    if (!load_program("tex_mirror_f", "app0:shaders", false, &m.fragment, log)) return false;
    for (int i = 0; i < 3; ++i) {
        const auto* p = sceGxmProgramFindParameterByName(m.fragment.gxm, names[i]);
        if (!p) return false;
        m.units[i] = sceGxmProgramParameterGetResourceIndex(p);
    }
    m.light = sceGxmProgramFindParameterByName(m.fragment.gxm, "uLight");
    m.pixel = sceGxmProgramFindParameterByName(m.fragment.gxm, "uPixel");
    if (!m.light || !m.pixel) return false;
    // It reads the frame and writes the sum in its own format, so there is no blend unit in it.
    const int rc = sceGxmShaderPatcherCreateFragmentProgram(patcher_, m.fragment.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_DECLARED,
                                                            SCE_GXM_MULTISAMPLE_NONE, nullptr, prog_tex_lit_v_.gxm, &m.fs);
    log_gxm(rc, "CreateFragmentProgram(tex_mirror)", log);
    if (rc < 0) return false;
    return create_second(m.picture, mirror_lines > 272 ? 640 : 480, mirror_lines, mirror_index_capacity(scene_draws_), log);
}

void Renderer::release_mirror() {
    release_second(mirror_.picture);
    if (mirror_.fs) sceGxmShaderPatcherReleaseFragmentProgram(patcher_, mirror_.fs);
    if (mirror_.fragment.id) sceGxmShaderPatcherUnregisterProgram(patcher_, mirror_.fragment.id);
    mirror_ = {};
}

// The material before ":MIRROR=" shows the mirror. The one with that name has the image that the picture is multiplied by.
void Renderer::bind_mirrors() {
    auto& m = mirror_;
    m.known.clear();
    m.of_material.clear();
    m.shown = -1;
    mirror_in_sight.set({});
    m.pace = {};
    if (!m.picture.target) return;
    const auto& materials = tables_.materials();
    std::vector<std::pair<size_t, size_t>> under;
    for (size_t i = 0; i < materials.size(); ++i) {
        if (materials[i].name.find("MIRROR=") == std::string::npos) continue;
        MeMaterialLook look;
        std::string path;
        size_t base = 0;
        if (!look.parse(materials[i].name, &path, &base) || base >= i || materials[base].name != path) continue;
        if (look.mirror == "UNDER") {
            under.emplace_back(base, i);
            continue;
        }
        // draw_mirror adds the picture to what covers. For a blended surface it would be drawn for nothing.
        if (materials[base].flags & (kMaterialTranslucent | kMaterialAdditive | kMaterialModulate)) continue;
        const auto mirror = me::Mirror::read(look.mirror);
        if (!mirror) continue;
        m.of_material.resize(materials.size(), -1);
        m.of_material[base] = int16_t(m.known.size());
        m.known.push_back({*mirror, i, int(base)});
    }
    // Without its mirror a surface keeps the look that stands for one.
    for (const auto& [base, look] : under)
        if (base < m.of_material.size() && m.of_material[base] >= 0) tables_.show(base, look);
}

// The picture of this frame, before its scene. The PC draws none for a mirror that no surface in sight shows.
void Renderer::prepare_mirror(const std::vector<SceneDraw>& draws, const Camera& camera, double seconds) {
    auto& m = mirror_;
    m.shown = -1;
    if (m.known.empty()) return;
    const float eye[3] = {camera.x, camera.y, camera.z}, aspect = float(width_) / float(height_);
    float wvp[16], least = INFINITY;
    camera_view_projection(camera, aspect, wvp);
    for (const auto& d : draws) {
        const int at = d.material_index >= 0 && size_t(d.material_index) < m.of_material.size() ? m.of_material[size_t(d.material_index)] : -1;
        if (at < 0 || at == m.shown || tables_.off(d)) continue;
        if (d.binding_index >= 0 && (size_t(d.binding_index) >= tables_.movers().size() ||
                                     !tables_.movers()[size_t(d.binding_index)].visible)) continue;
        const auto& mirror = m.known[size_t(at)].mirror;
        if (!mirror.shows(eye)) continue;
        if (mirror.room) {
            SceneBounds box;
            std::copy_n(mirror.lo, 3, box.lo);
            std::copy_n(mirror.hi, 3, box.hi);
            if (!scene_bounds_visible(box, wvp)) continue;
        }
        // A visible volume need not contain a visible monitor. Keep the
        // PC plane tolerance and authored update distance above.
        if (!surface_visible(size_t(&d - draws.data()), qualification_ ? -1 : d.binding_index, wvp)) continue;
        float away = 0;
        for (int k = 0; k < 3; ++k) away += (eye[k] - mirror.place[k]) * (eye[k] - mirror.place[k]);
        if (away < least) {
            least = away;
            m.shown = at;
            // All further surfaces refer to this same picture.
            if (m.known.size() == 1) break;
        }
    }
    if (m.shown < 0) {
        if (mirror_half_rate) m.pace = {};
        mirror_in_sight.set({});
        return;
    }
    const auto& mirror = m.known[size_t(m.shown)].mirror;
    Plane plane;
    std::copy_n(mirror.normal, 3, plane.n);
    plane.d = mirror.normal[0] * mirror.place[0] + mirror.normal[1] * mirror.place[1] + mirror.normal[2] * mirror.place[2];
    mirror_in_sight.set(plane);
    // Two mirrors that show in turn share the picture.
    if (m.drawn != m.shown) m.pace = {};
    m.pace.seconds = mirror.rate > 0 ? 1. / mirror.rate : INFINITY;
    if (!m.pace.mirror_due(seconds, eye, mirror_half_rate)) return;
    auto view = mirrored_view(camera, aspect, m.picture.height, plane);
    view.reach = mirror.reach;
    view.people = true;
    // Rotate only on actual writes. Half-rate frames continue sampling the latest picture.
    if (pipe_) swap_second_buffers(m.picture, pipe_->mirror);
    const auto start = sceKernelGetProcessTimeWide();
    draw_second(m.picture, view, GpuScene::Mirror, seconds);
    surface_counts_.mirror.add(sceKernelGetProcessTimeWide() - start);
    m.pace.done(seconds, eye);
    m.drawn = m.shown;
}

// After what covers and before the marks and the glass, as the PC has it in the surface itself.
void Renderer::draw_mirror(const std::vector<SceneDraw>& draws, const float* wvp, unsigned width, unsigned height) {
    auto& m = mirror_;
    if (m.shown < 0 || !m.picture.made) return;
    const auto& known = m.known[size_t(m.shown)];
    const auto& material = tables_.materials()[known.material];
    const int slot = tables_.base(known.material);
    float light[4] = {0, 0, 0, 1};
    for (int k = 0; k < 3; ++k) light[k] = material.loi_color[k] * (m.picture.exposure > 0 ? exposure_ / m.picture.exposure : 1.f);
    const float pixel[4] = {1.f / float(width), 1.f / float(height), m.picture.exposure, 0};
    bool first = true;
    const auto draw = [&](const MirrorSurfaces::Row& entry) {
        const auto& d = draws[entry.index];
        const auto picture = tables_.picture(d);
        if (first) {
            sceGxmSetTwoSidedEnable(context_, SCE_GXM_TWO_SIDED_DISABLED);
            sceGxmSetFrontDepthFunc(context_, SCE_GXM_DEPTH_FUNC_LESS_EQUAL);
            sceGxmSetFrontDepthWriteEnable(context_, SCE_GXM_DEPTH_WRITE_DISABLED);
            sceGxmSetVertexProgram(context_, vertex_program_lit_);
            sceGxmSetFragmentProgram(context_, m.fs);
            void* buffer = nullptr;
            if (sceGxmReserveFragmentDefaultUniformBuffer(context_, &buffer) < 0 || !buffer) return;
            sceGxmSetUniformDataF(buffer, m.light, 0, 4, light);
            sceGxmSetUniformDataF(buffer, m.pixel, 0, 4, pixel);
            sceGxmSetFragmentTexture(context_, m.units[0], slot >= 0 ? &textures_[size_t(slot)].gxm : &white_texture_);
            sceGxmSetFragmentTexture(context_, m.units[2], &m.picture.texture);
            first = false;
        }
        const bool two_sided = picture.material && (picture.material->flags & kMaterialTwoSided);
        sceGxmSetCullMode(context_, two_sided || !scene_cull_ ? SCE_GXM_CULL_NONE : scene_cull_flip_ ? SCE_GXM_CULL_CCW : SCE_GXM_CULL_CW);
        float moved[16];
        if (entry.mover >= 0) scene_matrix_multiply(wvp, tables_.movers()[size_t(entry.mover)].delta, moved);
        set_vertex_matrix(entry.mover >= 0 ? moved : wvp, true, false, 0.f);
        const bool lit = known.mirror.lit && picture.light >= 0;
        sceGxmSetFragmentTexture(context_, m.units[1], lit ? &textures_[size_t(picture.light)].gxm : &white_texture_);
        sceGxmSetVertexStream(context_, 0, static_cast<uint8_t*>(vertex_base_) + size_t(d.first_vertex) * sizeof(SceneVertex));
        const bool wide = lod_options_.enabled && !lod_options_.index16;
        sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, wide ? SCE_GXM_INDEX_FORMAT_U32 : SCE_GXM_INDEX_FORMAT_U16,
                   wide ? static_cast<const void*>(static_cast<uint32_t*>(index_mem_.base) + d.first_index)
                        : static_cast<const void*>(index_base_ + d.first_index), d.index_count);
        ++draw_calls_;
    };
    for (const auto& entry : m.surfaces.rows) draw(entry);
    if (!first) sceGxmSetFrontDepthWriteEnable(context_, SCE_GXM_DEPTH_WRITE_ENABLED);
}

}}  // namespace amr::vita
#endif
