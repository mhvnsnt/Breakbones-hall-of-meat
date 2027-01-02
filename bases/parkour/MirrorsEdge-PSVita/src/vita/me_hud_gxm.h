#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "core/me_hud.h"
#include "core/me_ui_pack.h"
#include "core/texture.h"
#include "vita/scene_file.h"

#ifdef __vita__
#include <psp2/gxm.h>
#endif

namespace amr::vita {

class Renderer;

// The render owner updates the display list on HUD changes, after retiring the
// previous frame. The display pass only binds the resulting immutable stream.
class MeHudGxm {
public:
    struct Batch {
        size_t first_quad, quads;
        uint32_t rgba;
        std::array<float, 4> tint;
        uint16_t texture_id = 0xffff;  // 0xffff: legacy solid white texture
    };

    // Two 5x68 panels, a 76-character progress line, three runs per 5-bit
    // glyph row, ten rows, plus panels and reticle. Menus are smaller.
    static constexpr size_t max_quads = (2 * 5 * 68 + 76) * 30 + 6;
    static constexpr size_t batch_quads = 512;  // Renderer::build_ui index table
    static constexpr size_t max_batches = 512;  // Textured French UI switches pages/icons often

    MeHudGxm() = default;
    ~MeHudGxm() { shutdown(); }
    MeHudGxm(const MeHudGxm&) = delete;
    MeHudGxm& operator=(const MeHudGxm&) = delete;

#ifdef __vita__
    bool init(const Renderer& renderer, bool streamed = false);
    int draw_frame(const Renderer& renderer) const;
#else
    bool init();
#endif
    bool update(const MeHud& hud);
    bool sync(const MeHud& hud);
    // Stage on the game thread. Only flush touches the mapped GPU stream.
    void stage(const MeHud& hud);
    bool flush();
    bool update(const MeHudRect* rects, size_t count);
    bool update_textured(const MeHudSprite* sprites, size_t count);

    // Loads MEUI1 metadata everywhere. On Vita the companion VTX1 base levels
    // share the HUD and video blocks. A missing or malformed pack leaves the
    // legacy vector-only path fully intact.
    bool load_ui_pack(const std::string& directory);
    static bool read_ui_base(const std::string& directory, const MeUiTextureDesc& desc,
                             TextureMip& mip, std::string& error);
    void unload_ui_pack();
    bool textured_ui() const { return ui_pack_loaded_; }
    const MeUiPack* ui_pack() const { return ui_pack_loaded_ ? &ui_pack_ : nullptr; }
    const std::string& ui_error() const { return ui_error_; }

    void shutdown();

    size_t batch_count() const { return count_; }
    const Batch& batch(size_t i) const { return batches_[i]; }
    const SceneVertex* vertices() const { return vertices_; }

private:
    // Each color/texture/font-page run starts a new draw batch.
    std::array<Batch, max_batches> batches_{};
    size_t count_ = 0;
    MeHudState displayed_;
    bool displayed_valid_ = false;
    bool pending_ = false;
    bool pending_textured_ = false;
    std::vector<MeHudRect> spans_;
    std::vector<MeHudSprite> sprites_;
    SceneVertex* vertices_ = nullptr;
    MeUiPack ui_pack_;
    bool ui_pack_loaded_ = false;
    std::string ui_error_;
#ifdef __vita__
    SceneVertex* first_bank_ = nullptr;
    uint8_t* pages_ = nullptr;  // tail of block_, after every vertex bank
    const Renderer* renderer_ = nullptr;
    int block_ = -1;
    int ui_block_ = -1;
    void* ui_base_ = nullptr;
    size_t ui_block_bytes_ = 0;
    std::vector<SceGxmTexture> ui_textures_;
    std::vector<uint8_t> ui_texture_valid_;
#endif
};

}  // namespace amr::vita
