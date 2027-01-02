#pragma once

#include "vita/me_mark_draw.h"
#include "vita/texture_layout.h"

namespace amr::vita {

// Borrow the end of the renderer's mapped UI block for both submission banks.
struct MarkSpace {
    static constexpr size_t bank = texture_chain_bytes(MeMarkDraw::kCorners * sizeof(SceneVertex));
    static constexpr size_t indices = 2 * bank;
    static constexpr size_t bytes = indices + MeMarkDraw::kCorners * sizeof(uint16_t);
};

// Keep the two original chains in one mapping. The second texture starts on
// a 256-byte boundary. Leave room for the kernel's final 256 KiB round-up.
struct MarkSheets {
    size_t shine = 0, bytes = 0;

    static constexpr MarkSheets plan(size_t marks, size_t light) {
        constexpr size_t limit = UINT32_MAX - (256 * 1024 - 1);
        if (!marks || marks > limit) return {};
        const size_t offset = light ? (marks + 255) & ~size_t(255) : texture_chain_bytes(marks);
        if (light > limit - offset) return {};
        return {offset, offset + texture_chain_bytes(light)};
    }

    template<class Block, class Drop>
    static void close(Block& block, size_t& charged, Drop drop) {
        if (block.uid < 0) return;
        charged -= block.size;
        drop(block);
    }

    template<class Block, class Take, class Drop, class Copy>
    bool open(Block& block, size_t& charged, Take take, Drop drop, Copy copy) const {
        close(block, charged, drop);
        if (!bytes || !take(block, bytes)) return false;
        charged += block.size;
        if (block.size >= bytes && copy(static_cast<uint8_t*>(block.base), shine)) return true;
        close(block, charged, drop);
        return false;
    }
};

// Four full pages share the streamed HUD vertex block. Keep the remaining
// UI in a separate mapping so it can still be reloaded independently.
struct HudPages {
    static constexpr size_t page = 256 * 1024, capacity = 4 * page;
    size_t used = 0;

    // Bound the extra USER charge even if a different UI pack is loaded.
    static constexpr size_t user_bytes(size_t rest, bool streamed) {
        return streamed && rest <= 5 * page ? (rest + 4095) & ~size_t(4095) : 0;
    }

    bool take(size_t bytes) {
        if (bytes != page || used == capacity) return false;
        used += bytes;
        return true;
    }
};

}  // namespace amr::vita
