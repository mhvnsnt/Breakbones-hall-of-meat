// The marks of shots on the GPU: a sheet of factors with one draw, a sheet of light with one draw a mark. me_mark_draw.h.
#include "vita/render.h"

#include <cstdio>
#include <string>

#include "vita/decal.h"
#include "vita/me_mark_draw.h"
#include "vita/pre_pool.h"

namespace amr::vita {

bool Renderer::upload_marks(const std::string& texture_dir, const MeMarkDraw& marks, LogFn log) {
    reset_marks();
    const bool brightens = marks.brightens();
    if (!decal_light_[brightens].fs || !vertex_program_vc_) return false;
    const std::string file = texture_dir + "/marks.vtex";
    VitaTextureChain chain;
    TextureData data;
    std::string why;
    size_t used = 0;
    if (!scan_vita_texture_chain(file, &chain, &why) || !read_vita_texture(file, &data, &why)) {
        if (log) log(("render: marks: " + why).c_str());
        return false;
    }
    auto* base = mark_space_;
    if (!base) {
        if (!alloc_block(&mark_mem_, MarkSpace::bytes, SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
                         SCE_GXM_MEMORY_ATTRIB_READ, "amr_marks", log)) return false;
        stats_.user_bytes += mark_mem_.size;
        base = static_cast<uint8_t*>(mark_mem_.base);
    }
    const std::string light_file = texture_dir + "/shines.vtex";
    VitaTextureChain light;
    const bool wants_light = marks.shine_gain() > 0;
    const bool found = wants_light && (added_[2].fs || create_light_shaders(log)) &&
                       scan_vita_texture_chain(light_file, &light, &why);
    auto plan = MarkSheets::plan(chain.chain_bytes, found ? light.chain_bytes : 0);
    const auto take = [&](MemBlock& block, size_t bytes) {
        return alloc_block(&block, bytes, SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW,
                           SCE_GXM_MEMORY_ATTRIB_READ, "amr_marks_tex", log);
    };
    const auto drop = [&](MemBlock& block) { free_block(&block); };
    const auto copy = [&](uint8_t* dst, size_t room) {
        return upload_texture_chain(data, chain, dst, room, &used, &mark_texture_, "marks", log);
    };
    // A missing optional chain or a refused larger block must not hide plain marks.
    if (!plan.open(mark_tex_mem_, stats_.cdram_bytes, take, drop, copy)) {
        plan = MarkSheets::plan(chain.chain_bytes, 0);
        if (!found || !plan.open(mark_tex_mem_, stats_.cdram_bytes, take, drop, copy)) {
            reset_marks();
            return false;
        }
    }
    if (plan.bytes > plan.shine) {
        shines_.prepare();
        TextureData glow;
        auto* dst = static_cast<uint8_t*>(mark_tex_mem_.base) + plan.shine;
        if (read_vita_texture(light_file, &glow, &why) &&
            upload_texture_chain(glow, light, dst, plan.bytes - plan.shine, &used, &shine_texture_, "shines", log))
            shine_gain_ = marks.shine_gain();
    }
    if (wants_light && !shine_gain_ && log) log("render: the marks on glass are not drawn");
    for (int i = 0; i < 2; ++i) mark_vertices_[i] = reinterpret_cast<SceneVertex*>(base + size_t(i) * MarkSpace::bank);
    mark_indices_ = reinterpret_cast<uint16_t*>(base + MarkSpace::indices);
    for (size_t i = 0; i < MeMarkDraw::kCorners; ++i) mark_indices_[i] = uint16_t(i);
    mark_brightens_ = brightens;
    if (log) {
        char line[160];
        std::snprintf(line, sizeof line, "render: marks: a sheet of %d, RAM %u B, CDRAM %u B, chains %u + %u at %u",
                      data.width, unsigned(MarkSpace::bytes), unsigned(mark_tex_mem_.size),
                      unsigned(chain.chain_bytes), unsigned(shine_gain_ ? light.chain_bytes : 0), unsigned(plan.shine));
        log(line);
    }
    return true;
}

void Renderer::set_marks(unsigned bank, const MeMarkDraw& marks) {
    mark_bank_ = bank & 1, mark_corners_ = marks.plain();
    shines_.clear();
    if (marks.corners() && shine_gain_ > 0)
        for (const auto& one : marks.shines()) shines_.append(one);
}

// After the glass that they lie on.
void Renderer::draw_shines(const float wvp[16], const Camera& camera) {
    const auto& kind = added_[2];
    if (shines_.empty() || !kind.fs || !mark_vertices_[0]) return;
    float pulled[16];
    pull_decal(wvp, camera.znear, pulled);
    sceGxmSetTwoSidedEnable(context_, SCE_GXM_TWO_SIDED_DISABLED);
    sceGxmSetCullMode(context_, SCE_GXM_CULL_NONE);
    sceGxmSetFrontDepthWriteEnable(context_, SCE_GXM_DEPTH_WRITE_DISABLED);
    sceGxmSetVertexProgram(context_, vertex_program_);
    sceGxmSetFragmentProgram(context_, kind.fs);
    sceGxmSetFragmentTexture(context_, kind.sampler, &shine_texture_.gxm);
    sceGxmSetVertexStream(context_, 0, mark_vertices_[mark_bank_]);
    const float eye[3] = {camera.x, camera.y, camera.z};
    for (const auto& one : shines_) {
        const float strength = one.strength(eye) * shine_gain_ * exposure_, light[4] = {strength, strength, strength, 1.f};
        void* buffer[2] = {};
        if (sceGxmReserveVertexDefaultUniformBuffer(context_, &buffer[0]) < 0 || !buffer[0] ||
            sceGxmReserveFragmentDefaultUniformBuffer(context_, &buffer[1]) < 0 || !buffer[1]) return;
        sceGxmSetUniformDataF(buffer[0], wvp_param_, 0, 16, pulled);
        sceGxmSetUniformDataF(buffer[1], kind.in[1][LightShaders::kLight], 0, 4, light);
        sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, mark_indices_ + one.first, one.count);
        ++draw_calls_;
    }
}

// Before the glass and after the solid walls. The factors multiply the frame, so the order of the marks does not show.
void Renderer::draw_marks(const float wvp[16], float znear) {
    if (!mark_corners_ || !mark_vertices_[0]) return;
    float pulled[16];
    pull_decal(wvp, znear, pulled);
    sceGxmSetTwoSidedEnable(context_, SCE_GXM_TWO_SIDED_DISABLED);
    sceGxmSetCullMode(context_, SCE_GXM_CULL_NONE);
    sceGxmSetFrontDepthWriteEnable(context_, SCE_GXM_DEPTH_WRITE_DISABLED);
    sceGxmSetVertexProgram(context_, vertex_program_vc_);
    sceGxmSetFragmentProgram(context_, decal_light_[mark_brightens_].fs);
    set_vertex_matrix(pulled, true, true, 0.f);
    sceGxmSetFragmentTexture(context_, texture_unit_, &mark_texture_.gxm);
    sceGxmSetVertexStream(context_, 0, mark_vertices_[mark_bank_]);
    sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, mark_indices_, unsigned(mark_corners_));
    ++draw_calls_;
}

void Renderer::reset_marks() {
    mark_corners_ = 0;
    mark_vertices_[0] = mark_vertices_[1] = nullptr;
    mark_indices_ = nullptr;
    if (mark_mem_.uid >= 0) stats_.user_bytes -= mark_mem_.size;
    MarkSheets::close(mark_tex_mem_, stats_.cdram_bytes, [&](MemBlock& block) { free_block(&block); });
    shines_.clear();
    shine_gain_ = 0;
    free_block(&mark_mem_);
}

}  // namespace amr::vita
