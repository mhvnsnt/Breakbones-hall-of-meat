// Fonts of the PC game, and the layout of a text in a widget: measure, wrapping, clipping, scaling, lines.
// The rules and the order of the arithmetic are the ones of the PC functions named beside each entry, so that
// a position is the same number. Nothing here knows the VM: tools/ui_text_bench runs both sides.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace amr::ui {

// The height that the fonts and the paddings are scaled for, from the width of the viewport. The number is the
// one of the PC (0x01c1b728), a little under 9 / 16.
inline float text_height(float width) { return float(double(width) * double(0.56249994f)); }

// Where a point of the canvas is seen when its widget is `away` from it (ZDepth). `middle` is half
// of the width or of the height for x or y. The canvas is a plane seen under 90 degrees, 0x00c39e20, and the PC counts from the
// middle of a pixel.
inline float seen(float at, float middle, float away, float width) {
    const float scale = width * .5f / (width * .5f + away);
    return (middle + .5f) * (1.f - scale) + at * scale;
}

struct FontCharacter {
    int16_t u = 0, v = 0, w = 0, h = 0;
    int16_t offset = 0;    // VerticalOffset
    uint8_t texture = 0;
};

struct Font {
    std::vector<FontCharacter> characters;                 // one block of `count` for each resolution
    std::vector<std::pair<char16_t, char16_t>> remap;      // sorted
    std::vector<float> resolutions;                        // ResolutionTestTable, empty for a plain font
    std::vector<int> tallest;                              // for each block
    std::vector<uint8_t> textures;                         // whether the slot of Textures has one
    int count = 0;
    int kerning = 0;
    bool remapped = false;
    // KerningPairs: the first character in the high half of the key, the second in the low half. Each block has its
    // own part, sorted, from pages[b] to pages[b + 1].
    struct Pair {
        uint32_t key;
        float space;
    };
    std::vector<Pair> pairs;
    std::vector<int> pages;

    void prepare();                                        // 0xE75E40, 0xE75F90
    int resolution(float height) const;                    // 0xE75A50
    int block(float height) const;                         // 0xE75550, 0xE75C30
    double scale(float height) const;                      // 0xE75560, 0xE75CB0
    int character(char16_t c) const;                       // its number inside a block
    // Null when the font has nothing to draw for it.
    const FontCharacter* find(char16_t c, int block) const;
    float pair(int block, char16_t first, char16_t second) const;  // 0xC38D90
};

struct Extent {
    float w = 0.f, h = 0.f;
};

// The size of the first character, of '0' without one, and of 'A' when that one is empty. 0xCAC030
Extent default_size(const Font& font, const char16_t* first, float height);

struct TextMetrics {
    const Font* font = nullptr;
    float scale[2] = {1.f, 1.f};
    float spacing[2] = {0.f, 0.f};
    float height = 0.f;  // text_height() of the viewport
};

// 0xCAC1F0, the way a node of a text asks for its size: no space after the last character.
Extent measure(const TextMetrics& m, std::u16string_view text);

struct TextLine {
    std::u16string text;
    float w = 0.f, h = 0.f;
};
// 0xCAC9F0. `x` is where the first line starts, `left` where the others do, `width` the right edge.
void wrap(const TextMetrics& m, float left, float width, float x, std::u16string_view text, std::vector<TextLine>& out);
// 0x01049140. The start of the next word, -1 at the end.
int next_word(std::u16string_view text, int from);

// 0xCAC530. What fits between `left` and `right`. Aligned to the right it keeps the end of the text.
std::u16string clip(const TextMetrics& m, float left, float right, std::u16string_view text, bool keep_end, Extent* size);

enum class Clip : uint8_t { None, Normal, Ellipsis, Wrap };             // ETextClipMode
enum class AutoScale : uint8_t { None, Normal, Justified, Resolution };  // ETextAutoScaleMode

struct TextStyle {
    const Font* font = nullptr;
    float spacing[2] = {0.f, 0.f};
    uint8_t align[2] = {0, 0};  // EUIAlignment
    uint8_t clip_align = 0;
};

// A piece of a text with one style: a UIStringNode.
struct TextNode {
    std::u16string text;
    TextStyle style;
    int source = 0;             // the node of the string it comes from
    float scale[2] = {1.f, 1.f};
    float w = 0.f, h = 0.f;
    float image[2] = {0.f, 0.f};  // the size of a picture, for a node without text
    bool picture = false;
    bool new_line = false;
};

struct TextBox {
    float x = 0.f, y = 0.f, w = 0.f, h = 0.f;
    float scale[2] = {1.f, 1.f};
    float height = 0.f;    // of the viewport
};

struct TextRules {         // of the style of the whole string
    const Font* font = nullptr;
    Clip clip = Clip::None;
    uint8_t clip_align = 0;
    uint8_t align_x = 0;
    AutoScale auto_scale = AutoScale::None;
    float minimum_scale = 0.f;
    float viewport[2] = {0.f, 0.f};  // for AutoScale::Resolution
};

// UUIString::ReapplyFormatting 0xCAD8A0. `source` are the nodes of the string, `out` the ones to draw.
// Returns the size of the text.
Extent format(const TextRules& rules, const TextBox& box, const std::vector<TextNode>& source, std::vector<TextNode>& out);

// One piece on the screen: the top left corner of its text.
struct TextRun {
    const TextNode* node = nullptr;
    float x = 0.f, y = 0.f;
};
// UUIString::Render_String 0xCAFEA0 and the node 0xCA8BB0.
void place(const TextRules& rules, const TextBox& box, const std::vector<TextNode>& nodes, std::vector<TextRun>& out);

// 0x00c3daf0, a text without a widget: lines from `y` down, none wider than `width`. It breaks at a space, or anywhere in
// a word that begins a line and does not fit.
struct ParagraphLine {
    size_t first = 0, count = 0;
    float y = 0.f;
};
void paragraph(const Font& font, float height, float y, float width, std::u16string_view text, std::vector<ParagraphLine>& out);

struct Glyph {
    const FontCharacter* character = nullptr;
    float x = 0.f, y = 0.f, w = 0.f, h = 0.f;
};
// 0xC3D510. The rectangles of the characters. `whole` rounds each corner to a pixel, as the PC does unless
// bDisablePixelAligning is set.
void draw_text(const TextMetrics& m, float x, float y, std::u16string_view text, bool whole, std::vector<Glyph>& out);

// What UIComp_DrawString knows of its widget. No scene of the game sets a padding of the component, a widest or a
// tallest size, or a clamp region other than a part of the height: these are not here.
struct StringPlace {
    float edges[4] = {};          // left, top, right, bottom of the widget, in pixels
    bool docked[4] = {};           // whether the face hangs on another one
    uint8_t resolved = 0;         // a bit for each face that the scene has resolved
    float viewport[2] = {};
    bool auto_width = false;      // AutoSizeParameters[0]
    bool auto_height = false;     // AutoSizeParameters[1], the text of a message box
    float least_width = 0.f;
    float least_height = 0.f;
    float clamp = 0.f;            // the part of the height of ClampRegion[1], 0 when it is off
    const Font* font = nullptr;   // of the style, for the scale of its padding
    float padding[2] = {};        // TextPadding of the style
};
// 0xC92B00 and 0xC8FB30. False until the faces that it needs are resolved. Leaves the scale of the text alone.
bool string_box(const StringPlace& place, TextBox& box);
// 0xC931A0. The width that the widget takes for a text of this width.
float string_width(const StringPlace& place, float text);
float string_height(const StringPlace& place, float text);
// 0xC92790. The faces of the widget to lay out before `face`, in order, in `out`. Returns how many.
int text_faces(const bool* docked, bool auto_width, bool auto_height, int face, int* out);

// 0xC93600. Where the component draws a text of this size: x, y, width, height. `align` is the one of the style, across
// then down. Always starts from the whole widget, clamped.
void string_origin(const StringPlace& place, const uint8_t* align, const float* text, float* out);

// 0x0127BAC0, UIComp_TdDropShadowString: moves the origin of a text to the one of its shadow, which is drawn first, in
// the colour of its own style and with no alignment to whole pixels. `parts` are HorizontalPctOffset and
// VerticalPctOffset, `font` the one of the style of the shadow. `whole` is the alignment that the text itself has.
void shadow_origin(const Font& font, float height, const float* parts, bool whole, float* x, float* y);

}  // namespace amr::ui
