// The components of the widgets, UIComp_DrawString and UIComp_DrawImage, between the objects of the scripts and the
// rules of widget_text, widget_image and widget_style. Only widget_*.cpp includes this.
#pragma once

#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/ui/base.h"
#include "core/ui/widget_image.h"
#include "core/ui/widget_style.h"
#include "core/ui/widget_text.h"

namespace amr::ui {

// A font of the packages, and the pictures of its pages.
struct LoadedFont {
    Font font;
    std::vector<Object*> pages;  // Textures, Texture2D
};

// UUIStringNodeModifier: what <Styles:>, <Fonts:> and <Color:> change for the rest of a text.
struct TextLook {
    struct Group {
        StyleValue style;
        std::vector<Object*> fonts;
    };
    std::vector<Group> groups;
    StyleValue now;
    explicit TextLook(const StyleValue& base) : groups{{base, {}}}, now(base) {}
    bool open_style(const StyleValue& style);
    void close_style();
    void open_font(Object* font);
    void close_font();
    bool color(const std::string& field);
    // A markup of a store, with the search of a style or of a font by its name.
    bool style_markup(const std::string& field, const std::function<bool(const std::string&, StyleValue&)>& find);
    bool font_markup(const std::string& field, const std::function<Object*(const std::string&)>& find);
};

// What the PC keeps in the UIString of a component.
struct StringState {
    std::u16string value;             // with its markup
    std::vector<TextNode> source;     // Nodes before the layout
    std::vector<StyleValue> looks;    // for each of them
    std::vector<Object*> pictures;    // for each of them, for a node that is a picture
    std::vector<TextNode> nodes;      // laid out
    StyleValue style;                 // of the whole text
    TextBox box;
    Extent extent;
    bool parsed = false;
    bool waiting = true;              // to be laid out at the next pass over the positions
};

// Lives as long as Runtime.
struct Drawn {
    std::unordered_map<const Object*, StringState> strings;
    std::unordered_map<const Object*, LoadedFont> fonts;
    std::unordered_map<const Object*, const Object*> own_fonts;  // the one that stands for a copy in another package
};
Drawn& drawn(Runtime& r);
void forget_drawn(Runtime& r, Object* widget);  // the texts of a scene that left; its fonts too when no scene is left

// For a bench: true when it takes the call that a widget makes to its component.
bool told(Runtime& r, Object* component, const std::string& what);
bool told(Runtime& r, Object* component, const char* what, int number);

const LoadedFont* load_font(Runtime& r, const Object* font);
// The cooked level packages hold copies of fonts and pictures, and a level closes its files once it is loaded. Then the
// same object of a menu package, whose file is open.
const Object* readable(const Linker& linker, const Object* object);

// ---- UIComp_DrawString ----
void set_text(Runtime& r, Object* component, const std::string& value);     // 0x00c99b90
std::string text_of(Runtime& r, Object* component, bool processed);         // 0x00c93c80
void restyle_text(Runtime& r, Object* component);                           // 0x00c8d960
void relayout_text(Runtime& r, Object* component);                          // 0x00c90090
void parse_text(Runtime& r, Object* component, const StyleValue& style);    // 0x00cae8c0, the pieces of its value
void resolve_text(Runtime& r, Object* component);                           // 0x00c8fa20, after a face of the widget
// Where a text that is laid out goes, with all that decides it.
struct StringPlan {
    StyleValue style;
    StringPlace place;
    TextRules rules;
    TextBox box;                       // at the origin of the text
    bool whole = false;                // on whole pixels
    bool shadow = false;               // the drop shadow of Mirror's Edge, 0x0127bac0
    StyleValue shadow_style;
    float parts[2] = {};
    TextBox under;
};
bool plan_string(Runtime& r, Object* component, StringPlan& out);
void draw_string(Runtime& r, Object* component, float alpha, DrawList& out);  // 0x00c93600
bool text_docking(Runtime& r, Object* component, std::vector<DockingNode>& stack, Face face);  // 0x00c92790

// ---- a text without a component: the cells of a list ----
// `reference` is the UIStyleReference that `style` comes from. A picture stands in place of the text.
void set_free_text(StringState& state, const std::string& value);
std::string free_text(const StringState& state);
bool list_asks_layout(Runtime& r, Object* list);        // since the last question, for the bench
std::string list_looks(Runtime& r, Object* list);  // the state and the texts of each element, for the bench
void read_free_text(Runtime& r, Object* widget, const uint8_t* reference, const StyleValue& style, Object* picture,
                    StringState& state);
float line_of(Runtime& r, const StringState& state, float height);  // 0x00cad4d0, once it is read
void lay_out_free_text(Runtime& r, Object* widget, const TextBox& box, StringState& state);  // 0x00cad8a0
void draw_free_text(Runtime& r, Object* widget, const StringState& state, const TextBox& place, bool whole, float alpha,
                    DrawList& out);  // 0x00cafea0

// ---- a line that a widget writes itself: no markup, no box ----
Extent line_size(Runtime& r, const Object* font, const std::string& text);  // 0x00c37f80
void draw_line(Runtime& r, const Object* font, const std::string& text, float x, float y, bool whole, const float* color,
               float alpha, DrawList& out, float across = 1.f, float height = 0.f);  // 0x00c3d510. `height` 0: the one of the viewport
// Over several lines, on no whole pixels, until `width`. 0x00c3daf0
void draw_paragraph(Runtime& r, const Object* font, const std::string& text, float x, float y, float width, const float* color, DrawList& out);

// ---- UIComp_DrawImage ----
void set_image(Runtime& r, Object* component, Object* picture);             // 0x00c8f5d0
void draw_image(Runtime& r, Object* component, const ImageBox& box, float alpha, DrawList& out);  // 0x00c92710

void write_caption(Runtime& r, Object* button, const std::string& text);  // 0x00c5ff80: nothing when it is the same text
// The same without a component. `mine`: not the picture of the style.
void draw_picture(Runtime& r, Object* picture, bool mine, const StyleValue& style, const ImageBox& box, float alpha, DrawList& out);

// A UIScreenValue_Extent of `widget` in pixels, 0x00c1f560 and 0x00c1f490.
float extent_pixels(Runtime& r, Object* widget, const apt::Value& extent);

// ---- UIScrollbar, for its list ----
bool scrollbar_shown(Runtime& r, Object* bar);
float scrollbar_width(Runtime& r, Object* bar);
void scrollbar_marker(Runtime& r, Object* bar, int32_t count, int32_t visible, int32_t top);
void scrollbar_fit(Runtime& r, Object* bar, Object* list, bool wanted, int32_t count, int32_t visible, int32_t top);

void add_lists(Runtime& r);    // widget_lists.cpp
void add_scrollbars(Runtime& r);  // widget_scrollbar.cpp
void add_choices(Runtime& r);  // widget_choice.cpp: the option button and the slider
void add_tabs(Runtime& r);     // widget_tabs.cpp
void add_race(Runtime& r);     // widget_race.cpp: the bar of a time trial
void add_credits(Runtime& r);  // widget_credits.cpp

}  // namespace amr::ui
