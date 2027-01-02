#pragma once

#include <array>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <vector>

#include "ui_runtime.h"

namespace amr {

struct UiAtlasPage {
    uint32_t offset, bytes;
    uint16_t width, height;
    uint8_t format;
    bool pinned;
};
struct UiQuad {
    uint16_t page, group;
    // Origin and local basis in screen pixels, with normalized UV bounds.
    float x, y, ux, uy, vx, vy;
    float u0, v0, u1, v1;
    std::array<uint8_t, 4> tint;
};
struct UiDraw {
    const UiQuad* quad;
    float x_offset, y_offset, alpha;
    UiAsset asset;
};

// Render-side AUI1 index. Only the directory and draw lists are retained in
// CPU memory. Atlas bytes are read into the renderer's resident page arena.
class UiLayout {
public:
    UiLayout() = default;
    UiLayout(const UiLayout&) = delete;
    UiLayout& operator=(const UiLayout&) = delete;
    ~UiLayout();
    bool load(const std::string& path, std::string* error);
    bool loaded() const { return file_ != nullptr; }
    void close();
    void draws(const std::vector<UiView>& views, const std::string& language,
               std::vector<UiDraw>& out) const;
    bool read_page(uint16_t page, void* dest) const;
    std::vector<uint16_t> pinned_pages() const;
    std::vector<uint16_t> movie_pages(UiAsset asset, const std::string& language) const;
    size_t page_count() const { return pages_.size(); }
    const UiAtlasPage& page(uint16_t index) const { return pages_[index]; }
private:
    struct Range { uint32_t first, count; };
    Range state(UiAsset asset, const std::string& language, int n) const;

    std::FILE* file_ = nullptr;
    uint32_t payload_ = 0;
    std::vector<UiAtlasPage> pages_;
    std::vector<UiQuad> quads_;
    std::unordered_map<std::string, Range> states_;
};

} // namespace amr
