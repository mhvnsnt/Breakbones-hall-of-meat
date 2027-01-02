// A second view of the scene in a frame, into a picture of its own: see second_view.h and docs/engine.
#ifdef ME_VITA
#include <psp2/gxm.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "vita/decal.h"
#include "vita/render.h"

namespace amr { namespace vita {

// Keep the target and the CPU draw list. begin() rebases its index pointer before the next write.
void Renderer::swap_second_buffers(SecondPicture& a, SecondPicture& b) {
    std::swap(a.colour, b.colour);
    std::swap(a.depth, b.depth);
    std::swap(a.indices, b.indices);
    std::swap(a.surface, b.surface);
    std::swap(a.depth_surface, b.depth_surface);
    std::swap(a.texture, b.texture);
}

bool Renderer::create_second(SecondPicture& p, unsigned width, unsigned height, size_t indices, LogFn log, bool buffers_only) {
    const bool ready = [&] {
        const auto whole = [](unsigned v) { return (v + SCE_GXM_TILE_SIZEX - 1) & ~unsigned(SCE_GXM_TILE_SIZEX - 1); };
        constexpr unsigned both = SCE_GXM_MEMORY_ATTRIB_READ | SCE_GXM_MEMORY_ATTRIB_WRITE;
        // The processor reads a small picture: that is slow from video memory.
        const bool small = width * height <= 64 * 64;
        if (!alloc_block(&p.colour, size_t(width) * height * 4,
                         small ? SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE : SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, both,
                         "me_second_colour", log) ||
            !alloc_block(&p.depth, size_t(whole(width)) * whole(height) * 4, SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE, both,
                         "me_second_depth", log) ||
            !alloc_block(&p.indices, indices * sizeof(uint16_t), SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
                         SCE_GXM_MEMORY_ATTRIB_READ, "me_second_indices", log)) return false;
        std::memset(p.colour.base, 0, p.colour.size);
        SceGxmRenderTargetParams size{};
        size.width = width;
        size.height = height;
        size.scenesPerFrame = 1;
        size.multisampleMode = SCE_GXM_MULTISAMPLE_NONE;
        size.driverMemBlock = -1;
        if ((!buffers_only && sceGxmCreateRenderTarget(&size, &p.target) < 0) ||
            sceGxmColorSurfaceInit(&p.surface, SCE_GXM_COLOR_FORMAT_A8B8G8R8, SCE_GXM_COLOR_SURFACE_LINEAR,
                SCE_GXM_COLOR_SURFACE_SCALE_NONE, SCE_GXM_OUTPUT_REGISTER_SIZE_32BIT, width, height, width, p.colour.base) < 0 ||
            sceGxmDepthStencilSurfaceInit(&p.depth_surface, SCE_GXM_DEPTH_STENCIL_FORMAT_S8D24,
                SCE_GXM_DEPTH_STENCIL_SURFACE_TILED, whole(width), p.depth.base, nullptr) < 0 ||
            sceGxmTextureInitLinear(&p.texture, p.colour.base, SCE_GXM_TEXTURE_FORMAT_A8B8G8R8, width, height, 1) < 0) return false;
        sceGxmDepthStencilSurfaceSetBackgroundDepth(&p.depth_surface, 1.f);
        sceGxmTextureSetMinFilter(&p.texture, SCE_GXM_TEXTURE_FILTER_LINEAR);
        sceGxmTextureSetMagFilter(&p.texture, SCE_GXM_TEXTURE_FILTER_LINEAR);
        sceGxmTextureSetUAddrMode(&p.texture, SCE_GXM_TEXTURE_ADDR_CLAMP);
        sceGxmTextureSetVAddrMode(&p.texture, SCE_GXM_TEXTURE_ADDR_CLAMP);
        p.width = width;
        p.height = height;
        p.room = indices;
        return true;
    }();
    if (!ready) release_second(p);
    if (log) {
        char line[128];
        std::snprintf(line, sizeof line, "render: second view %ux%u %s, %u indices", width, height, ready ? "ready" : "refused",
                      unsigned(indices));
        log(line);
    }
    return ready;
}

void Renderer::release_second(SecondPicture& p) {
    if (p.target) sceGxmDestroyRenderTarget(p.target);
    free_block(&p.colour);
    free_block(&p.depth);
    free_block(&p.indices);
    p = {};
}

// Before the scene of the frame, and after the levels have given their triangles to it: the moving things come from there.
// The caller either retired the prior frame or selected the other picture and its index bank.
void Renderer::draw_second(SecondPicture& p, const SecondView& view, GpuScene::Id id, double seconds) {
    auto& list = p.list;
    list.begin(static_cast<uint16_t*>(p.indices.base), p.room);
    if (levels_) levels_->look(view, lod_options_.bias + p.bias, list);
    else if (lod_options_.enabled) lod_stream_.look(view, lod_options_.bias + p.bias, list);
    // Too much for the memory of the list: the next picture has coarser levels, and comes back slowly.
    if (list.wanted > list.room) p.bias += .5f;
    else if (p.bias > 0 && list.wanted < list.room / 2) p.bias = std::max(0.f, p.bias - .05f);
    const size_t still = list.draws.size();
    const auto& scene_draws = levels_ ? scene_draws_ : lod_stream_.draws();
    const auto& centers = levels_ ? draw_centroid_ : lod_stream_.centers();
    if (view.movers && lod_options_.index16) for (size_t i = 0; i < scene_draws.size(); ++i) if (scene_draw_moves(scene_draws[i])) {
        list.draws.push_back(scene_draws[i]);
        list.centers.insert(list.centers.end(), &centers[i*3], &centers[i*3] + 3);
    }

    const auto& movers = tables_.movers();
    const FourLines lines(view);
    opaque_order_.clear();
    masked_order_.clear();
    blended_order_.clear();
    for (size_t i = 0; i < list.draws.size(); ++i) {
        const auto& draw = list.draws[i];
        const int32_t bound = qualification_ ? -1 : draw.binding_index;
        if (((draw.flags & kSceneDecal) && !decals) || tables_.off(draw)) continue;
        if (bound >= 0 && (size_t(bound) >= movers.size() || (!movers[size_t(bound)].visible && !movers[size_t(bound)].count))) continue;
        const auto [material, slot, lm_slot] = tables_.picture(draw);
        const uint32_t flags = material ? material->flags : 0;
        const bool blended = flags & (kMaterialTranslucent | kMaterialAdditive | kMaterialModulate);
        if (blended && (!view.blended || ((flags & kMaterialConstantOpacity) && material->opacity() == 0.f))) continue;
        int32_t mover = bound, last = bound;
        const SceneBinding* body = bound >= 0 ? &tables_.bindings()[size_t(bound)] : nullptr;
        if (bound >= 0 && movers[size_t(bound)].count) {
            mover = int32_t(movers[size_t(bound)].first);
            last = mover + int32_t(movers[size_t(bound)].count) - 1;
        }
        const uint64_t key = uint64_t(bool(flags & kMaterialVertexLight)) << 55 | uint64_t(bool(flags & kMaterialTwoSided)) << 54 |
                             uint64_t(uint32_t(lm_slot + 1) & 0xffffu) << 20 | uint64_t(uint32_t(slot + 1) & 0xffffu) << 4;
        for (; mover <= last; ++mover) {
            const float* delta = mover >= 0 ? movers[size_t(mover)].delta : nullptr;
            if (delta && !movers[size_t(mover)].visible) continue;
            if (delta && body->boxed()) {
                float m[16];
                scene_matrix_multiply(view.matrix, delta, m);
                SceneBounds box;
                std::copy_n(body->lo, 3, box.lo);
                std::copy_n(body->hi, 3, box.hi);
                if (!scene_bounds_visible(box, m) || (view.lines > 0 && lines.miss(moved_box(box, delta)))) continue;
            }
            if (blended) {
                float away = 0;
                for (int k = 0; k < 3; ++k) {
                    const float* c = &list.centers[i*3];
                    const float at = delta ? delta[k]*c[0] + delta[4+k]*c[1] + delta[8+k]*c[2] + delta[12+k] : c[k];
                    away += (at - view.eye[k]) * (at - view.eye[k]);
                }
                blended_order_.push_back({(draw.flags & kSceneDecal) ? INFINITY : away, uint32_t(i), mover});
            } else {
                (flags & kMaterialMasked ? masked_order_ : opaque_order_).push_back({key, uint32_t(i), mover});
            }
        }
    }
    sort_world_draws(opaque_order_);
    sort_world_draws(masked_order_);
    sort_world_draws(blended_order_);

    sceGxmBeginScene(context_, 0, p.target, nullptr, nullptr, nullptr, &p.surface, &p.depth_surface);
    sceGxmSetDefaultRegionClipAndViewport(context_, p.width, p.height);
    sceGxmSetTwoSidedEnable(context_, SCE_GXM_TWO_SIDED_DISABLED);
    sceGxmSetCullMode(context_, SCE_GXM_CULL_NONE);
    sceGxmSetFrontDepthFunc(context_, SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetFrontDepthWriteEnable(context_, SCE_GXM_DEPTH_WRITE_ENABLED);
    sceGxmSetVertexProgram(context_, vertex_program_);
    bind_material_fragment(0, false);
    set_identity_wvp();
    const float black[4] = {0, 0, 0, 1};
    set_fragment_tint(black);
    sceGxmSetFragmentTexture(context_, texture_unit_, &white_texture_);
    sceGxmSetVertexStream(context_, 0, clear_vertices_);
    sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, clear_indices_, 6);
    ++draw_calls_;
    sceGxmSetFrontDepthFunc(context_, SCE_GXM_DEPTH_FUNC_LESS_EQUAL);

    p.draws = p.triangles = 0;
    const SceGxmCullMode front = !scene_cull_ ? SCE_GXM_CULL_NONE :
                                 scene_cull_flip_ != view.turned ? SCE_GXM_CULL_CCW : SCE_GXM_CULL_CW;
    Camera eye;
    eye.x = view.eye[0], eye.y = view.eye[1], eye.z = view.eye[2];
    // Owned by this target only. A custom shader or a people pass can
    // replace any binding, including the default vertex uniform buffer.
    struct Bindings {
        SecondPrograms programs;
        const SceGxmTexture *base = nullptr, *light = nullptr;
        int cull = -1;
        bool static_matrix = false;
        float emission = 0;
    } bound;
    const auto submit = [&](uint32_t index, int32_t mover, int blend) {
        const auto& draw = list.draws[index];
        const auto [material, slot, lm_slot] = tables_.picture(draw);
        const uint32_t flags = material ? material->flags : 0;
        const float* delta = mover >= 0 ? movers[size_t(mover)].delta : nullptr;
        const auto cull = flags & kMaterialTwoSided ? SCE_GXM_CULL_NONE : front;
        if (bound.cull != int(cull)) {
            sceGxmSetCullMode(context_, cull);
            bound.cull = int(cull);
        }
        sceGxmSetVertexStream(context_, 0, static_cast<uint8_t*>(vertex_base_) + size_t(draw.first_vertex) * sizeof(SceneVertex));
        const uint16_t* indices = (index < still ? list.indices : index_base_) + draw.first_index;
        float moved[16];
        if (delta) scene_matrix_multiply(view.matrix, delta, moved);
        const float* m = delta ? moved : view.matrix;
        if (blend && material->has_depth_gain()) {
            bound = {};
            void* buffer = nullptr;
            sceGxmSetVertexProgram(context_, haze_.vs);
            sceGxmSetFragmentProgram(context_, haze_.fs);
            if (sceGxmReserveVertexDefaultUniformBuffer(context_, &buffer) < 0 || !buffer) return;
            sceGxmSetUniformDataF(buffer, haze_.wvp, 0, 16, m);
            sceGxmSetUniformDataF(buffer, haze_.gain, 0, 2, material->loi_color);
        } else if (blend && material->has_added_light()) {
            bound = {};
            if (!bind_added_light(*material, slot, view.matrix, delta, eye, seconds)) return;
        } else {
            const bool vertex_light = flags & kMaterialVertexLight, masked = flags & kMaterialMasked;
            const bool srgb = slot >= 0 && textures_[size_t(slot)].srgb;
            const bool brightens = draw.flags & kSceneDecalBrightens, multiplies = blend && multiplies_frame(*material, draw);
            const float emission = material ? material->emitted_light(runner_vision_) : 0.f;
            const auto* on_light = multiplies ? decal_light_[brightens].fs : nullptr;
            choose_lit(srgb, false);
            const auto* vp = vertex_light ? vertex_program_vc_ : vertex_program_lit_;
            const bool mirror = id == GpuScene::Mirror;
            if (mirror) ++surface_counts_.second;
            if (bound.programs.vertex(vp)) {
                if (mirror) ++surface_counts_.second_vp;
                sceGxmSetVertexProgram(context_, vp);
                bound.static_matrix = false;
            }
            active_hsr_ = hsr_opaque_ && !masked;
            const auto* fp = on_light ? on_light : blend && brightens ? fragment_decal_ :
                             material_fragment_program(vertex_light ? 0 : 1, masked, blend);
            if (bound.programs.fragment(fp)) {
                if (mirror) ++surface_counts_.second_fp;
                sceGxmSetFragmentProgram(context_, fp);
            }
            float pulled[16];
            if (draw.flags & kSceneDecal) pull_decal(m, eye.znear, pulled);
            const bool fixed = !delta && !(draw.flags & kSceneDecal);
            const float light = vertex_light ? emission : 0.f;
            if (!fixed || !bound.static_matrix || std::memcmp(&light, &bound.emission, sizeof light)) {
                const bool sent = set_vertex_matrix(draw.flags & kSceneDecal ? pulled : m, true, vertex_light, light);
                bound.static_matrix = fixed && sent;
                bound.emission = light;
            }
            float tint[4];
            second_tint(material, slot, tint);
            if (multiplies) std::copy_n(material->loi_color, 3, tint);
            if (flags & kMaterialAdditive) tint[0] = tint[1] = tint[2] = .12f, tint[3] = 1;  // as in the scene
            if (on_light) {}  // no constants
            else if (vertex_light) set_fragment_tint(tint, masked);
            else {
                const float lm[4] = {1, 1, 1, srgb ? 1.f : 0.f}, direction[4] = {emission, 0, 0, 1};
                set_fragment_tints(tint, lm, direction, masked);
            }
            const auto* base = slot >= 0 ? &textures_[size_t(slot)].gxm : &white_texture_;
            if (base != bound.base)
                bound.base = sceGxmSetFragmentTexture(context_, texture_unit_, base) < 0 ? nullptr : base;
            if (!vertex_light) {
                const auto* lm = lm_slot >= 0 ? &textures_[size_t(lm_slot)].gxm : &white_texture_;
                if (lm != bound.light || texture_unit_ == lm_texture_unit_)
                    bound.light = sceGxmSetFragmentTexture(context_, lm_texture_unit_, lm) < 0 ? nullptr : lm;
                if (texture_unit_ == lm_texture_unit_) bound.base = bound.light;
            }
        }
        sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, indices, draw.index_count);
        ++draw_calls_;
        ++p.draws;
        p.triangles += draw.index_count / 3;
    };
    // As in the scene: who is drawn has the same vertices, light and materials there.
    const auto people = [&](int kind) {
        bound = {};
        if (!view.people || (!hsr_opaque_ && kind != 1)) return;
        const unsigned before = draw_calls_;
        draw_npcs(view.matrix, eye, kind, view.turned);
        if (!crowd_groups_.empty()) {
            if (!hsr_opaque_ || kind == 0) draw_crowd(view.matrix, 0, view.turned);
            if (!hsr_opaque_ || kind == 2) draw_crowd(view.matrix, 1, view.turned);
        }
        p.draws += draw_calls_ - before;
        sceGxmSetFrontDepthWriteEnable(context_, SCE_GXM_DEPTH_WRITE_ENABLED);
    };
    for (const auto& d : opaque_order_) submit(d.index, d.mover, 0);
    people(0);
    for (const auto& d : masked_order_) submit(d.index, d.mover, 0);
    people(1);
    sceGxmSetFrontDepthWriteEnable(context_, SCE_GXM_DEPTH_WRITE_DISABLED);
    for (const auto& d : blended_order_) {
        const auto* material = tables_.picture(list.draws[d.index]).material;
        submit(d.index, d.mover, (material->flags & kMaterialAdditive) ? 2 : (material->flags & kMaterialModulate) ? 3 : 1);
    }
    people(2);
    sceGxmMidSceneFlush(context_, SCE_GXM_MEMORY_ATTRIB_READ, nullptr, nullptr);
    end_scene(id);
    p.frame = frame_index_;
    p.exposure = exposure_;
    p.made = true;
}

void Renderer::second_tint(const SceneMaterial* m, int slot, float tint[4]) const {
    const float strength = m ? m->vision_amount(runner_vision_) : 0;
    const float gain = (m && (m->flags & kMaterialVertexLight) ? vertex_exposure_ : exposure_) * (m ? m->diffuse_gain() : 1.f);
    for (int k = 0; k < 3; ++k) {
        const float base = m ? m->base_color(k, slot >= 0) : .1f;
        tint[k] = gain * (strength > 0 ? base + strength * (m->loi_color[k] - base) : base);
    }
    tint[3] = m ? m->opacity() : 1.f;
}

bool Renderer::ask_small_picture(const SecondView& view, uint64_t id) {
    if (!small_.picture.target || small_.asked) return false;
    small_.view = view;
    small_.id = id;
    small_.asked = true;
    return true;
}

SmallPicture Renderer::small_picture() const {
    const auto& p = small_.picture;
    // finished_frames_ counts the frames that have left the GPU, and is one behind while the last one is on its way.
    if (!p.made || p.frame >= finished_frames_) return {};
    return {small_.drawn, static_cast<const uint8_t*>(p.colour.base), p.width, p.height, p.exposure, small_.us};
}

}}  // namespace amr::vita
#endif
