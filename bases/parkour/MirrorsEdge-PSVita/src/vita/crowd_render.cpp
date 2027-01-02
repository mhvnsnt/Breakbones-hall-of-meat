// The people in the street on the GPU: everybody of one mesh and one level in one draw. me_crowd_draw.h.
#include "vita/render.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace amr::vita {
namespace {
size_t padded(size_t n) { return (n + 15) & ~size_t{15}; }
}  // namespace

bool Renderer::upload_crowd(const MeCrowdDraw& street, const std::string& texture_dir, LogFn log) {
    reset_crowd();
    if (fill_crowd(street, texture_dir, log)) return true;
    reset_crowd();
    return false;
}

bool Renderer::fill_crowd(const MeCrowdDraw& street, const std::string& texture_dir, LogFn log) {
    const auto& meshes = street.meshes();
    const size_t bank = padded(street.vertex_capacity() * sizeof(AliceDrawVertex));
    size_t bytes = 2 * bank;
    for (const auto& mesh : meshes) bytes += padded(mesh.indices.size() * MeCrowdDraw::kCopies * sizeof(uint16_t));
    if (!alloc_block(&crowd_mem_, bytes, SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE, SCE_GXM_MEMORY_ATTRIB_READ, "amr_crowd", log)) return false;
    stats_.user_bytes += crowd_mem_.size;
    auto* cursor = static_cast<uint8_t*>(crowd_mem_.base);
    for (auto& vertices : crowd_vertices_) vertices = reinterpret_cast<AliceDrawVertex*>(cursor), cursor += bank;

    std::vector<std::string> names;
    for (const auto& mesh : meshes)
        for (const auto& name : mesh.textures)
            if (std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
    std::vector<VitaTextureChain> chains(names.size());
    size_t texture_bytes = 0;
    std::string why;
    for (size_t i = 0; i < names.size(); ++i) {
        if (!scan_vita_texture_chain(texture_dir + "/" + names[i] + ".vtex", &chains[i], &why)) {
            if (log) log(("render: the people in the street: " + why).c_str());
            return false;
        }
        texture_bytes += padded(chains[i].chain_bytes);
    }
    if (!alloc_block(&crowd_tex_mem_, texture_bytes, SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, SCE_GXM_MEMORY_ATTRIB_READ, "amr_crowd_tex", log))
        return false;
    stats_.cdram_bytes += crowd_tex_mem_.size;
    auto* texel = static_cast<uint8_t*>(crowd_tex_mem_.base);
    auto* const end = texel + crowd_tex_mem_.size;
    crowd_textures_.resize(names.size());
    for (size_t i = 0; i < names.size(); ++i) {
        TextureData data;
        size_t used = 0;
        if (!read_vita_texture(texture_dir + "/" + names[i] + ".vtex", &data, &why) ||
            !upload_texture_chain(data, chains[i], texel, size_t(end - texel), &used, &crowd_textures_[i], names[i].c_str(), log)) {
            if (log) log(("render: the people in the street: " + names[i] + " " + why).c_str());
            return false;
        }
        crowd_textures_[i].srgb = data.srgb;
        texel += padded(used);
    }

    for (const auto& mesh : meshes) {
        CrowdMesh out;
        out.vertex_count = mesh.vertices.size();
        auto* index = reinterpret_cast<uint16_t*>(cursor);
        cursor += padded(mesh.indices.size() * MeCrowdDraw::kCopies * sizeof(uint16_t));
        // One section of everybody, then the next one: a draw of n people takes the first n copies.
        for (const auto& section : mesh.sections) {
            const auto& material = mesh.materials.at(size_t(section.material));
            const auto name = std::find(names.begin(), names.end(), mesh.textures.at(size_t(material.texture)));
            out.sections.push_back({index, section.index_count, size_t(name - names.begin()), (material.flags & kAliceTranslucent) != 0});
            for (size_t copy = 0; copy < MeCrowdDraw::kCopies; ++copy)
                for (uint32_t k = 0; k < section.index_count; ++k)
                    *index++ = uint16_t(mesh.indices.at(section.first_index + k) + copy * out.vertex_count);
        }
        crowd_meshes_.push_back(std::move(out));
    }
    if (log) {
        char line[160];
        std::snprintf(line, sizeof line, "render: people in the street: %u meshes, RAM %u B, CDRAM %u B", unsigned(meshes.size()),
                      unsigned(crowd_mem_.size), unsigned(crowd_tex_mem_.size));
        log(line);
    }
    return true;
}

void Renderer::set_crowd(unsigned bank, const std::vector<MeCrowdDraw::Group>& groups) {
    crowd_bank_ = bank & 1;
    crowd_groups_ = groups;
}

// `pass` 0 is the bodies, 1 the shadows on the ground.
void Renderer::draw_crowd(const float wvp[16], int pass, bool turned) {
    if (crowd_groups_.empty() || crowd_meshes_.empty() || !vertex_program_char_) return;
    sceGxmSetVertexProgram(context_, char_light_ ? vertex_program_char_ : vertex_program_);
    sceGxmSetTwoSidedEnable(context_, SCE_GXM_TWO_SIDED_DISABLED);
    sceGxmSetCullMode(context_, turned ? SCE_GXM_CULL_CCW : SCE_GXM_CULL_CW);
    sceGxmSetFrontDepthFunc(context_, SCE_GXM_DEPTH_FUNC_LESS_EQUAL);
    sceGxmSetFrontDepthWriteEnable(context_, pass ? SCE_GXM_DEPTH_WRITE_DISABLED : SCE_GXM_DEPTH_WRITE_ENABLED);
    bind_material_fragment(char_light_ ? 2 : 0, false, pass ? 1 : 0);
    for (const auto& group : crowd_groups_) {
        const auto& mesh = crowd_meshes_[group.mesh];
        for (size_t first = 0; first < group.people; first += MeCrowdDraw::kCopies) {
            const size_t people = std::min(group.people - first, MeCrowdDraw::kCopies);
            sceGxmSetVertexStream(context_, 0, crowd_vertices_[crowd_bank_] + group.first_vertex + first * mesh.vertex_count);
            for (const auto& section : mesh.sections) {
                if (section.shadow != (pass != 0)) continue;
                const auto& texture = crowd_textures_[section.texture];
                set_character_uniforms(wvp, character_light_);
                set_character_fragment(section.shadow ? 1.f : MeCrowdDraw::kTint, texture.srgb, false);
                sceGxmSetFragmentTexture(context_, char_light_ ? char_texture_unit_ : texture_unit_, &texture.gxm);
                sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, section.indices, unsigned(section.index_count * people));
                ++draw_calls_;
            }
        }
    }
}

void Renderer::reset_crowd() {
    crowd_groups_.clear();
    crowd_meshes_.clear();
    crowd_textures_.clear();
    crowd_vertices_[0] = crowd_vertices_[1] = nullptr;
    if (crowd_mem_.uid >= 0) stats_.user_bytes -= crowd_mem_.size;
    if (crowd_tex_mem_.uid >= 0) stats_.cdram_bytes -= crowd_tex_mem_.size;
    free_block(&crowd_mem_);
    free_block(&crowd_tex_mem_);
}

}  // namespace amr::vita
