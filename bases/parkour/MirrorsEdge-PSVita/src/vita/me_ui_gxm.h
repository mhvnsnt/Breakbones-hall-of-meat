// Draws the interface of the player's own packages on the console: the rectangles of ui::DrawList, put together by picture
// (ui::UiBatches), with the pictures of the pack of the converter (ui::PicturePack) loaded when they are first needed.
// It works as MeHudGxm does: `stage` on the game thread, `flush` once the previous frame is retired, `draw_frame` in the pass
// of the display. Nothing is allocated before `init`, and `close` gives everything back when the last menu leaves.
// On the host the same code fills ordinary memory, so its tests draw the picture again from what the GPU would get.
#pragma once

#include <array>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/screen_ink.h"
#include "core/ui/draw_batches.h"
#include "core/ui/picture_pack.h"
#include "core/ui/ui.h"
#include "core/ui/widget_column.h"

#ifdef __vita__
#include <psp2/gxm.h>
#endif

namespace amr { struct MeVitaSettings; }

namespace amr::vita {

void stage_settings(ui::UiBatches& out, const MeVitaSettings& panel);

class Renderer;

class MeUiGxm {
public:
    static constexpr size_t kQuads = 1536;     // the fullest page, the controls, has 780
    static constexpr size_t kDrawQuads = 512;  // Renderer::build_ui makes the table of corners for so many
    static constexpr uint32_t kSlab = 256 * 1024;  // the smallest piece of video memory that the system gives

    struct Draw {
        uint32_t first = 0, quads = 0;
        int picture = -1;  // in loaded(), -1: plain colour
        int column = -1;   // in columns(): picture is its left mask, the right one and its shadow follow
    };
    struct Column {
        ui::ColumnUniforms uniforms;
        int masks[3] = {-1, -1, -1};
    };
    struct Loaded {
        const Object* texture = nullptr;
        int source = -1;  // in the pack, -1: not there
        int slab = -1;
        uint32_t offset = 0;
        bool opacity = false;  // its one channel is an opacity
#ifdef __vita__
        SceGxmTexture gxm{};
#endif
    };
    struct Counts {
        size_t draws = 0, quads = 0, left_out = 0;  // left_out: rectangles without a place in the stream or without their picture
        size_t video_bytes = 0, main_bytes = 0, vertex_bytes = 0;
        size_t reads = 0, read_bytes = 0;  // of the pack, since `init`
    };

    MeUiGxm() = default;
    ~MeUiGxm() { close(); }
    MeUiGxm(const MeUiGxm&) = delete;
    MeUiGxm& operator=(const MeUiGxm&) = delete;

#ifdef __vita__
    bool init(Renderer& renderer, const std::string& pack);
    int draw_frame(const Renderer& renderer) const;
#else
    bool init(const std::string& pack);
#endif
    void set_language(const std::string& code) { pack_.set_language(code); }  // before init
    void close();
    bool ready() const { return vertices_ != nullptr; }
    const std::string& error() const { return error_; }

    struct View {
        float width = 960, height = 544;
        float seconds = 0;  // the clock of the renderer, for the columns
        bool veil = false;  // the game behind the menu turns pale: ui::background_pale
        float fade = 1;     // the opacity of all of it
    };
    void stage(const ui::DrawList& list, const View& view);
    void stage(const LoadingWords& words, const View& view);  // the texts over a film, which stay the same: once is enough
    bool flush();
    // At most so much video memory for pictures; the rest goes to main memory. 0: as much as there is.
    void set_video_limit(size_t bytes) { video_limit_ = bytes; }

    const std::vector<Draw>& draws() const { return draws_; }
    const std::vector<Column>& columns() const { return columns_; }
    const std::vector<Loaded>& loaded() const { return loaded_; }
    const ui::UiVertex* vertices() const { return vertices_; }
    const uint8_t* texels(const Loaded& p) const { return slabs_[size_t(p.slab)].base + p.offset; }
    const ui::PicturePack& pack() const { return pack_; }
    bool veil() const { return veil_; }
    float fade() const { return fade_; }
    const Counts& counts() const { return counts_; }

private:
    struct Slab {
        uint8_t* base = nullptr;
        uint32_t size = 0, used = 0;
        int block = -1;
        bool video = false;
    };
    int picture(const ui::UiBatch& batch);
    int picture(const Object* texture);
    int picture(const void* key, const std::string& path);
    enum class Room { Video, Any };  // Any: in main memory when the video memory is full
    bool place(uint32_t bytes, Room room, int* slab, uint32_t* offset);
    bool load(Loaded& picture, Room room);
    bool add_slab(uint32_t bytes, bool video);
    void free_slab(Slab& slab);
    bool drop_unused();
    float timeline(const Object* texture, float at);

    ui::UiBatches staged_;
    std::shared_ptr<const LoadingWords> words_;  // whose names the batches hold
    std::vector<ui::Column> staged_columns_;
    View view_;
    bool pending_ = false, veil_ = false;
    float fade_ = 1;

    ui::PicturePack pack_;
    std::vector<Draw> draws_, pending_draws_;
    std::vector<Column> columns_;
    std::vector<Loaded> loaded_;
    std::unordered_map<const void*, int> by_texture_;  // or by the name in words_
    std::vector<Slab> slabs_;
    std::vector<uint8_t> read_;          // one picture, on its way
    std::vector<uint8_t> used_;          // of loaded_, by the list that is being put in place
    std::vector<uint8_t> timeline_;      // the movement of the columns, in rows
    const Object* timeline_of_ = nullptr;
    int timeline_width_ = 0, timeline_height_ = 0;
    size_t video_limit_ = 0;
    ui::UiVertex* vertices_ = nullptr;
    Counts counts_;
    std::string error_;
#ifdef __vita__
    ui::UiVertex* first_bank_ = nullptr;
    Renderer* renderer_ = nullptr;
    int block_ = -1;
#endif
};

}  // namespace amr::vita
