// Pictures of the interface, laid out as the PC game does. No engine type here: a texture is its size.
#pragma once

#include <cstdint>
#include <vector>

namespace amr::ui {

enum class Adjust : uint8_t { None, Normal, Justified, Bound, Stretch };  // EMaterialAdjustmentType

// What a style says of a picture (UICombinedStyleData). ProtectedRegion is not here: it is zero in every package of
// the game, so the drawing in five pieces (0xC24740) never runs.
struct ImageLook {
    Adjust adjust[2] = {Adjust::Normal, Adjust::Normal};  // across, down
    uint8_t align[2] = {};                                // EUIAlignment
    float padding[2] = {};                                // StylePadding
    float coordinates[4] = {};                            // U V UL VL of the default picture, in texels
};

// Where a picture goes (FUIRenderParameters).
struct ImageBox {
    float x = 0, y = 0, w = 0, h = 0;
    float extent[2] = {};       // size asked for, 0: the one of the picture
    float coordinates[4] = {};  // U V UL VL, all zero: the whole picture
    bool whole = false;         // aligned to whole pixels
};

struct Tile {
    float x, y, w, h;
    float u, v, ul, vl;  // parts of the picture
};

// 0xC250C0 with 0xC1FA70, 0xC24A90 and 0xC24510. `size` is the one of the picture; `own` tells that the widget has a
// picture of its own, whose coordinates do not come from the style.
void image_tiles(const float* size, bool own, const ImageLook& look, const ImageBox& box, std::vector<Tile>& out);

// 0xC8F4B0. The fade of a component. Fade goes to `target` in `left` seconds; Pulse goes between the two for ever.
struct Fade {
    enum Kind : uint8_t { Off, Once, Pulse } kind = Off;
    float alpha = 0, target = 0;
    float left = 0;  // seconds, or the angle of a pulse
    float last = 0;  // clock of the last call
    float rate = 0;
};
// False when the component has no fade. `done` tells that this call ended it (OnFadeComplete).
bool fade(Fade& state, float clock, float dilation, float* alpha, bool* done);

}  // namespace amr::ui
