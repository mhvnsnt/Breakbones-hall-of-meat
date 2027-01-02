// The rules of the widgets that hold a value: sliders and option buttons. No object here, so that a bench can run them.
#pragma once

#include <cstdint>

#include "core/ui/widget_image.h"

namespace amr::ui {

struct Range {  // UIRangeData
    float current = 0, low = 0, high = 0, nudge = 0;
    bool whole = false;
};
float range_value(const Range& r);                      // 0xC1EE90
double range_nudge(const Range& r);                     // 0xC1EE60: a hundredth of the range when it has none
bool range_set(Range& r, float value, bool clamp);      // 0xC214A0
bool slider_set(Range& r, float value, bool part);      // 0xC5C3B0. `part`: 0 to 1. True when the value moved
float slider_get(const Range& r, bool part);              // 0xC57100. `part`: 0 to 1
bool slider_step(Range& r, bool up);                    // the keys of 0xC849E0

struct SliderPlace {
    float edges[4] = {};  // left, top, right, bottom
    bool vertical = false;
    float bar = 0;                             // BarSize in pixels
    float marker_height = 0, marker_width = 0;  // MarkerHeight, MarkerWidth in pixels
};
float slider_marker(const SliderPlace& place, const Range& r);  // 0xC57160
// 0xC5C480: where the background, the bar and the marker go.
void slider_boxes(const SliderPlace& place, const Range& r, ImageBox& background, ImageBox& bar, ImageBox& marker);
ImageBox widget_box(const float* edges);  // 0xC5B4F0, 0xC5B630, 0xC5B350: the picture of a widget fills it

// 0x0126A7F0. The background of an option button ends at its left arrow. Its text is moved down by `down` and has
// `height` pixels.
struct OptionPlace {
    ImageBox background;
    float down = 0, height = 0;
};
OptionPlace option_place(const float* edges, float left_arrow);

// The choice of an option button among `count`.
bool option_has_previous(int index, int count, bool wrap);  // 0x0126C1F0
bool option_has_next(int index, int count, bool wrap);      // 0x0126C220
int option_previous(int index, int count, bool wrap);       // 0x0126C260, -1: no move
int option_next(int index, int count, bool wrap);           // 0x0126C2C0, -1: no move

// What a key does to an option button, 0x0126E060. `event` is a KeyEvent; a key that stays down waits for `until`.
enum class OptionKey : uint8_t { Other, Clicked, Left, Right };
struct OptionStep {
    bool focus = false;  // the button takes the focus first
    bool move = false;   // the choice moves
    bool above = false;  // the super class gets the key
};
OptionStep option_key(OptionKey key, uint8_t event, bool focused, float now, float until, bool more);
// 0x012681C0. Its arrows are squares at its two sides: the four faces of each, docked to it.
struct ArrowDock {
    uint8_t face, target;
    float padding;
};
void option_arrows(float height, ArrowDock (&left)[4], ArrowDock (&right)[4]);
// 0x0126AA10: the rows of the list that can be chosen. `enabled` is asked from the last to the first.
template <class Enabled>
void option_rows(std::vector<int32_t>& rows, bool with_disabled, const Enabled& enabled) {
    for (size_t i = rows.size(); !with_disabled && i-- > 0;)
        if (!enabled(rows[i])) rows.erase(rows.begin() + long(i));
}
// 0x0126C330: the row of the present choice, over all the rows. -1: none.
inline int32_t option_value(const std::vector<int32_t>& rows, int32_t index) {
    return index >= 0 && index < int32_t(rows.size()) ? rows[size_t(index)] : -1;
}
// 0x00C5EFD0 as 0x01273210 uses it: the only player that a widget listens to, else the first.
inline int32_t only_player(uint8_t mask) {
    int32_t player = 0, count = 0;
    for (int32_t i = 0; i < 4; ++i)
        if (mask >> i & 1) player = i, ++count;
    return count == 1 ? player : 0;
}
// 0x01273210: a choice inside the list is taken and told, the present one too.
inline bool option_takes(int32_t index, int32_t count) { return index >= 0 && index < count; }
// 0x0126AAD0: the state that its side of the list gives to an arrow.
enum class ArrowState { disabled, enabled, focused };
inline ArrowState option_arrow(bool more, bool focused) {
    return !more ? ArrowState::disabled : focused ? ArrowState::focused : ArrowState::enabled;
}

float cosine_blend(float from, float to, float part);  // TdUtils.CosineInterp 0x011B3B80

}  // namespace amr::ui
