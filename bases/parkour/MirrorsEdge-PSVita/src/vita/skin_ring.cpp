#include "vita/render.h"
#include "vita/skin_ring_layout.h"

#include <algorithm>
#include <cassert>
#include <cstdio>

namespace amr::vita {

void Renderer::reset_character() {
    if (finished_frames_ != frame_index_) wait_previous_frame();

    // Active NPC pointers can point into slot 1. Recover the primary
    // streams in npc_mem_ from slot 0 before the shared ring disappears.
    if (!skin_slots_[0].empty()) {
        const auto first_npc = 1 + character_parts_.size();
        assert(skin_slots_[0].size() == first_npc + npc_instance_vertices_.size());
        std::copy(skin_slots_[0].begin() + first_npc, skin_slots_[0].end(),
                  npc_instance_vertices_.begin());
    }
    skin_slots_[0].clear();
    skin_slots_[1].clear();
    skin_slot_serial_[0] = skin_slot_serial_[1] = 0;

    character_visible_ = false;
    character_vertex_base_ = nullptr;
    character_index_base_ = nullptr;
    character_vertex_count_ = 0;
    character_sections_.clear();
    character_materials_.clear();
    character_textures_.clear();
    character_material_texture_.clear();
    character_parts_.clear();
    for (auto* block : {&character_mem_, &character_parts_mem_, &skin_ring_mem_}) {
        if (block->uid >= 0) stats_.user_bytes -= block->size;
        free_block(block);
    }
    for (auto* block : {&character_tex_mem_, &character_parts_tex_mem_}) {
        if (block->uid >= 0) stats_.cdram_bytes -= block->size;
        free_block(block);
    }
}

AliceDrawVertex* Renderer::npc_skin_buffer(size_t row, unsigned bank) const {
    assert(bank < 2 && row < npc_instance_vertices_.size());
    return skin_slots_[bank][1 + character_parts_.size() + row];
}

void Renderer::select_npc_buffer(size_t row, AliceDrawVertex* vertices) {
    assert(vertices == npc_skin_buffer(row, 0) || vertices == npc_skin_buffer(row, 1));
    npc_instance_vertices_[row] = vertices;
}

bool Renderer::prepare_skin_slot(unsigned slot) {
    // Acquire the bank before any skin, crowd or mark worker can write it.
    // Explicit serial tracking also protects an accidental repeated slot.
#ifdef ME_VITA
    if (pipe_) acquire_frame();
#endif
    if (skin_slot_serial_[slot & 1] > finished_frames_) wait_previous_frame();
    if (skin_slots_[0].empty()) {
        std::vector<AliceDrawVertex*> primary{character_vertices()};
        std::vector<size_t> counts{primary[0] ? character_vertex_count_ : 0};
        for (const auto& part : character_parts_) {
            primary.push_back(part.vertices);
            counts.push_back(part.vertices ? part.vertex_count : 0);
        }
        for (size_t i = 0; i < npc_instance_vertices_.size(); ++i) {
            auto* vertices = npc_vertices(i);
            primary.push_back(vertices);
            counts.push_back(vertices ? npc_vertex_capacity(i) : 0);
        }
        const auto layout = layout_skin_ring(counts);
        std::vector<AliceDrawVertex*> secondary(counts.size(), nullptr);
        if (!alloc_block(&skin_ring_mem_, std::max(size_t(16), layout.bytes),
            SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE, SCE_GXM_MEMORY_ATTRIB_READ,
            "amr_skin_ring", log_)) return false;
        stats_.user_bytes += skin_ring_mem_.size;
        auto* base = static_cast<uint8_t*>(skin_ring_mem_.base);
        for (size_t i = 0; i < counts.size(); ++i)
            if (counts[i]) secondary[i] = reinterpret_cast<AliceDrawVertex*>(base + layout.offsets[i]);
        skin_slots_[0].swap(primary);
        skin_slots_[1].swap(secondary);
        if (log_) {
            char line[192];
            std::snprintf(line, sizeof line, "pipeline skin ring second slot payload %llu RAM %llu CDRAM 0",
                static_cast<unsigned long long>(layout.bytes), static_cast<unsigned long long>(skin_ring_mem_.size));
            log_(line);
        }
    }
    const auto& pointers = skin_slots_[slot & 1];
    skin_slot_serial_[slot & 1] = frame_index_ + 1;
    character_vertex_base_ = pointers[0];
    size_t k = 1;
    for (auto& part : character_parts_) part.vertices = pointers[k++];
    for (auto& row : npc_instance_vertices_) row = pointers[k++];
    return true;
}

} // namespace amr::vita
