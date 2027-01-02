// The rules of a list and of its scroll bar. No object here, so that a bench can run them against the PC.
// Every list of the game has its elements in rows (LINKED_Columns) and hides the headers of its columns, so the other
// layouts are not here.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace amr::ui {

enum class CellSize : uint8_t { None, Uniform, Constrain, AdjustList };  // ECellAutoSizeMode
enum class ListWrap : uint8_t { None, Smooth, Jump };                    // EListWrapBehavior
enum class CellState : uint8_t { Normal, Active, Selected, UnderCursor };  // EUIListElementState

struct ListCell {               // the string of a cell
    float size[2] = {};         // of its text, once it is laid out
    float padding[2] = {};      // StylePadding of its text
    uint8_t clip = 0;           // ETextClipMode
    uint8_t auto_scale = 0;     // ETextAutoScaleMode
    float scale = 1.f;          // TextScale, down
    float line = 0.f;           // the height of a line of its font
};
struct ListColumn {
    float size = 0.f;  // CellSize in pixels
    float place = 0.f;  // CellPosition
    ListCell header;
};
struct ListRow {
    int32_t source = 0;  // the number of the element in the data store
    CellState state = CellState::Normal;
    std::vector<ListCell> cells;
};
struct ListBox {
    float x = 0.f, y = 0.f, w = 0.f, h = 0.f;
};

struct ListLayout {
    // Extents of the list, in pixels.
    float row_height = 0.f, column_width = 0.f, minimum_column = 0.f, spacing = 0.f, padding = 0.f, header_padding = 0.f;
    float bar = 0.f;           // the width of the scroll bar while it shows, 0 without it
    float size[2] = {};        // of the whole list
    float height = 0.f;        // text_height() of the viewport
    CellSize columns_mode = CellSize::Uniform, rows_mode = CellSize::Constrain;
    ListWrap wrap = ListWrap::None;
    int32_t index = -1, top = -1, visible = 0;
    std::vector<ListColumn> columns;
    std::vector<ListRow> rows;
    // Lays the string of a cell out in this box and gives its size back. Row -1: the header of the column.
    std::function<void(int32_t row, int32_t column, const ListBox& box, ListCell& cell)> format;
    std::function<void(int32_t column, float size)> resized;  // the last column takes what is left

    int32_t count() const { return int32_t(rows.size()); }
    float column(int32_t index) const;                            // 0xC873D0
    float row(int32_t index, bool unformatted) const;             // 0xC876E0
    bool set_top(int32_t top, bool clamp);                        // 0xC89750. True: another one
    void place_columns(ListBox& box);                             // 0xC94570
    void count_visible(float height);                             // 0xC906F0
    void format_rows(const ListBox& box);                         // 0xC98530, its last part, with 0xC98650 and 0xC94BB0
    // 0xC89800. The element that a key goes to, -1: the list does not move. `scrolled`: the list took the key.
    int32_t navigate(bool forward, bool page, bool across, bool* taken) const;

    // What is chosen. The elements are known by their number in the data store.
    std::vector<int32_t> selected;
    bool any = false;                       // bAllowDisabledItemSelection
    std::function<bool(int32_t)> enabled;   // whether the store lets this element be chosen
    std::function<bool()> allowed;          // IsSetIndexEnabled of the script
    bool can(int32_t i) const { return any || (i >= 0 && i < count() && enabled(i)); }
    bool chosen(int32_t source) const;
    int32_t current() const { return index >= 0 && index < count() ? rows[size_t(index)].source : -1; }  // 0xC87A30
    int32_t find(int32_t source) const;     // 0xC89640
    void select(int32_t i, bool on);        // 0xC89A70
    bool set_index(int32_t wanted, bool clamp);  // 0xC8B620. True: another one
    // 0xC89E20, after the elements took another order. `shown`: the scene is on the screen, the choice follows its element.
    void sorted(int32_t source, bool shown);
};

// 0xC98790, 0xC98A10, 0xC950D0. Where the cells go: `overlay` hears the strip of a row, `cell` the box of a string.
void list_boxes(const ListLayout& list, const float* edges, bool every_other,
                const std::function<void(int32_t row, const ListBox&)>& overlay,
                const std::function<void(int32_t row, int32_t column, const ListBox&)>& cell);

// ---- UIComp_ListElementSorter ----
struct ListOrder {
    int32_t primary = -1, secondary = -1;
    bool reverse[2] = {};
    bool exact = false;                      // capitals count
    enum Kind : uint8_t { Text, Whole, Real };
    Kind kind[2] = {Text, Text};
};
ListOrder::Kind list_kind(const std::u16string& value);  // 0xC9A630, from the first element
// 0xC95980. Of two elements, with the text of each of the two columns.
int list_compare(const ListOrder& order, const std::u16string (&a)[2], const std::u16string (&b)[2]);
// 0x12877F0, the time trials: those with the flag "B" last, the others and those among themselves as the store has them.
int stretch_compare(const std::u16string& flag_a, int32_t a, const std::u16string& flag_b, int32_t b);
// 0xC9CD40. Not a stable sort: elements that are equal end where the PC leaves them.
void list_sort(int32_t count, const std::function<int(int32_t, int32_t)>& compare, const std::function<void(int32_t, int32_t)>& swap);

// ---- UIScrollbar ----
struct ScrollMarker {
    float length = 0.f;  // 0xC76180
    float place = 0.f;   // 0xC760C0, from the start of the bar
    float nudge = 0.f;   // 0xC76310
};
// `start` and `end`: what the two buttons leave, `bar` the start of the scroll bar.
float marker_length(float start, float end, float part, float minimum);
float marker_place(float start, float end, float length, float part, float bar);
float marker_nudge(float start, float end, float part);
bool scroll_part(float& now, float wanted);  // 0xC789C0, 0xC78A30, 0xC78AA0: between 0 and 1. True: another one

}  // namespace amr::ui
