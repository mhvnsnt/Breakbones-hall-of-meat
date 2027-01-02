// The components of the widgets: a text, UIComp_DrawString, and a picture, UIComp_DrawImage. The numbers come from
// widget_text and widget_image; here is what they take from the objects, and when.
#include "core/ui/widget_objects.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "core/audio_data.h"
#include "core/ui/save_sign.h"
#include "core/ui/widget_markup.h"
#include "core/ui/widget_style.h"
#include "core/ui/widget_values.h"

namespace amr::ui {
namespace {

constexpr uint8_t kUndocked = 4;  // UIFACE_MAX

template <class T>
T& in(Object* o, const Property* p) {
    return *reinterpret_cast<T*>(o->props + p->offset);
}
const Property* need(const Object* o, const char* name) { return apt::find_property(o->cls, name); }

// Our scripts have strings of bytes: UTF-8 from the localization files, Latin-1 from the packages.
std::u16string widen(std::string_view text) {
    std::u16string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        const auto c = uint8_t(text[i]);
        const size_t more = c >= 0xE0 && c < 0xF0 ? 2 : c >= 0xC2 && c < 0xE0 ? 1 : 0;
        uint32_t code = more == 2 ? c & 0x0Fu : more ? c & 0x1Fu : c;
        bool whole = i + more < text.size();
        for (size_t k = 1; k <= more && whole; ++k) {
            const auto next = uint8_t(text[i + k]);
            whole = (next & 0xC0) == 0x80;
            code = code << 6 | (next & 0x3Fu);
        }
        out.push_back(char16_t(whole ? code : c));
        if (whole) i += more;
    }
    return out;
}
std::string narrow(std::u16string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char16_t c : text) {
        if (c >= 0x800) out.push_back(char(0xE0 | c >> 12));
        if (c >= 0x80) out.push_back(char(c >= 0x800 ? 0x80 | (c >> 6 & 0x3F) : 0xC0 | c >> 6));
        out.push_back(char(c >= 0x80 ? 0x80 | (c & 0x3F) : c));
    }
    return out;
}

// The size of a Texture2D. The PC gives the same one to every material, 0x00d5f530.
bool picture_size(const Object* picture, float* size) {
    if (apt::is_a(picture, "MaterialInterface")) {
        size[0] = size[1] = 272.f;
        return true;
    }
    size[0] = float(apt::property(picture, "SizeX").as<int32_t>(PropKind::Int));
    size[1] = float(apt::property(picture, "SizeY").as<int32_t>(PropKind::Int));
    return size[0] > 0.f && size[1] > 0.f;
}

// The value of a parameter: the one of the instance, or of the first of its parents that has one, or the one that the
// material was made with.
void parameter(const Object* material, const char* list, const char* expression, const char* name, float* to, int count) {
    const auto key = names().make(name);
    const auto take = [&](apt::Value value) {
        if (value.data) std::memcpy(to, value.data, size_t(count) * sizeof *to);
    };
    for (int depth = 0; material && depth < 8; ++depth) {
        const auto rows = apt::property(material, list);
        for (int32_t i = 0; rows.data && i < rows.array().num; ++i)
            if (rows.element(i).field("ParameterName").as<Name>(PropKind::Name) == key) return take(rows.element(i).field("ParameterValue"));
        if (const auto nodes = apt::property(material, "Expressions"); nodes.data) {
            for (int32_t i = 0; i < nodes.array().num; ++i) {
                const auto* node = nodes.element(i).object();
                if (node && apt::is_a(node, expression) && apt::property(node, "ParameterName").as<Name>(PropKind::Name) == key)
                    return take(apt::property(node, "DefaultValue"));
            }
            return;
        }
        material = apt::property(material, "Parent").object();
    }
}
bool read_column(const Object* picture, Column& c) {
    if (!apt::is_a(picture, "MaterialInstance")) return false;
    const Object* top = picture;
    for (int depth = 0; top && depth < 8 && apt::is_a(top, "MaterialInstance"); ++depth)
        top = apt::property(top, "Parent").object();
    static const auto kColumn = names().make("M_MainMenuStick_01");
    if (!top || top->name != kColumn) return false;
    const auto number = [&](const char* name, float& to) {
        parameter(picture, "ScalarParameterValues", "MaterialExpressionScalarParameter", name, &to, 1);
    };
    number("StickWidth", c.width);
    number("MovementOffset", c.movement_offset);
    number("MovementAmount", c.movement);
    number("LeftSideOffset", c.left);
    number("RightSideOffset", c.right);
    number("SelectTop", c.select_top);
    number("SelectBottom", c.select_bottom);
    number("SelectOpacity", c.select_opacity);
    parameter(picture, "VectorParameterValues", "MaterialExpressionVectorParameter", "SelectColor", c.select, 3);
    parameter(picture, "VectorParameterValues", "MaterialExpressionVectorParameter", "StickColor", c.stick, 3);
    return true;
}

// UIComp_DrawComponents, 0x00c8f4b0: true when the component has a fade, `alpha` is then its opacity now.
bool run_fade(Runtime& r, Object* component, float* alpha) {
    const auto* kind = need(component, "FadeType");
    if (!kind) return false;
    auto& type = in<uint8_t>(component, kind);
    if (!type) return false;
    Fade state;
    state.kind = Fade::Kind(type);
    float* const values[] = {&state.alpha, &state.target, &state.left, &state.last, &state.rate};
    static const char* const kNames[] = {"FadeAlpha", "FadeTarget", "FadeTime", "LastRenderTime", "FadeRate"};
    for (int i = 0; i < 5; ++i) *values[i] = r.world.get_float(component, kNames[i]);
    auto* info = r.world.world_info();
    bool done = false;
    const bool on = fade(state, r.world.get_float(info, "RealTimeSeconds"), r.world.get_float(info, "TimeDilation"), alpha, &done);
    type = state.kind;
    for (int i = 0; i < 5; ++i) r.world.set_float(component, kNames[i], *values[i]);
    if (done) delegate_call(r, component, "OnFadeComplete", {component});
    return on;
}

// 0x00c8fc90, 0x00c8f6b0, 0x012790b0: the style of the component, or the one of the widget when the component names none.
bool component_style(Runtime& r, Object* component, const char* name, StyleValue& out) {
    const auto own = apt::property(component, name);
    if (!own.data) return false;
    const auto id = own.field("AssignedStyleID");
    int32_t words[4] = {};
    if (id.data) std::memcpy(words, id.data, sizeof words);
    const bool named = words[0] || words[1] || words[2] || words[3] || own.field("ResolvedStyle").object() ||
                       own.field("RequiredStyleClass").object();
    // 0x00c49d70: a tag resolves by itself; without one the widget's own style serves, but never for a shadow.
    if (r.style(component->outer, own.data, out)) return true;
    return !named && std::strcmp(name, "DropShadowStyle") != 0 && r.style(component->outer, "PrimaryStyle", out);
}

// A widget and the style that its text has: another style in the text is looked up the same way.
struct Writer {
    Object* widget;
    apt::Value reference;
};

// A style of the skin by its name, for the state of this widget.
bool style_named(Runtime& r, const Writer& writer, const std::string& tag, StyleValue& out) {
    const auto& own = writer.reference;
    const auto name = own.field("DefaultStyleTag");
    const Name wanted{names().find(tag), 0};  // not by the memo of existing_name, which would keep this text for good
    if (!own.data || !name.data || wanted.index == UINT32_MAX) return false;
    std::vector<uint8_t> reference(size_t(own.property->elem_size), 0);
    std::memcpy(reference.data() + (name.data - own.data), &wanted, sizeof wanted);
    return r.style(writer.widget, reference.data(), out);
}

// 0x00c8fd20
bool string_style(Runtime& r, Object* component, StyleValue& out) {
    if (!component_style(r, component, "StringStyle", out)) return false;
    if (const auto* own = need(component, "TextStyleCustomization")) customize(in<TextOverride>(component, own), out);
    return true;
}

// ---- the text ----

struct Modifier : TextLook {
    using TextLook::TextLook;
    bool apply(Runtime& r, const Writer& writer, const Chunk& chunk) {
        const auto field = narrow(chunk.field);
        if (chunk.store == u"Styles")
            return style_markup(field, [&](const std::string& name, StyleValue& out) { return style_named(r, writer, name, out); });
        if (chunk.store == u"Fonts")
            return font_markup(field, [&](const std::string& name) {
                auto* font = r.world.linker().find(name);
                return apt::is_a(font, "Font") ? font : nullptr;
            });
        return chunk.store == u"Color" && color(field);
    }
};

struct Parser {
    Runtime& r;
    Writer writer;
    StringState& state;
    Modifier style;
    bool plain;

    // 0x00cbaf60
    void add(std::u16string text, Object* picture = nullptr) {
        TextNode node;
        node.text = std::move(text);
        node.source = int(state.source.size());
        if (picture) {
            node.picture = true;
            picture_size(picture, node.image);
        }
        const auto& look = style.now;
        const auto* font = load_font(r, look.font);
        node.style.font = font ? &font->font : nullptr;
        std::copy(look.text_spacing, look.text_spacing + 2, node.style.spacing);
        std::copy(look.align, look.align + 2, node.style.align);
        node.style.clip_align = look.clip_align;
        state.source.push_back(std::move(node));
        state.looks.push_back(look);
        state.pictures.push_back(picture);
    }
    // 0x00cae8c0
    void parse(std::u16string_view text, int depth = 0) {
        for (const auto& chunk : chunks(text, plain)) {
            if (!chunk.markup) {
                add(chunk.source);
                continue;
            }
            if (!chunk.usable()) continue;
            if (style.apply(r, writer, chunk)) continue;  // an empty node on the PC
            FieldValue value;
            if (!r.read(narrow(chunk.source), scene_of(r, writer.widget), value)) {
                // An empty piece when the store exists and has nothing to say, none without a store.
                if (r.store(narrow(chunk.source), scene_of(r, writer.widget), nullptr)) add({});
                continue;
            }
            if (value.type == FieldType::RangeProperty && (value.current != 0.f || value.minimum != 0.f || value.maximum != 0.f ||
                                                           value.nudge != 0.f || value.whole_numbers)) {
                char number[64];  // 0x00cbaf60
                std::snprintf(number, sizeof number, "%f", double(range_value({value.current, value.minimum, value.maximum,
                                                                               value.nudge, value.whole_numbers})));
                value.text = number;
                value.image = nullptr;
            }
            const auto shown = widen(value.text);
            if (!value.image && depth < 8 && has_markup(shown, plain)) parse(shown, depth + 1);
            else add(shown, value.image);
        }
    }
};

// AutoSizeParameters: across, then down.
auto auto_size(Object* component, bool down) {
    auto size = apt::property(component, "AutoSizeParameters");
    if (down && size.data) size.data += size.property->elem_size;
    return size;
}

StringPlace place_of(Runtime& r, Object* component, const StyleValue& style) {
    StringPlace place;
    auto* widget = component->outer;
    const auto& dock = dock_of(r, widget);
    std::copy_n(bounds_of(r, widget), 4, place.edges);
    for (int i = 0; i < 4; ++i) {
        place.docked[i] = dock.target_face[i] < kUndocked;
        place.resolved |= uint8_t((dock.resolved[i] != 0) << i);
    }
    viewport_size(r, widget, place.viewport);
    for (const bool down : {false, true}) {
        const auto size = auto_size(component, down);
        const bool on = size.field("bAutoSizeEnabled").flag();
        (down ? place.auto_height : place.auto_width) = on;
        if (!on) continue;
        const auto least = size.field("Extent");
        const float value = least.field("Value").as<float>(PropKind::Float);
        const auto unit = least.field("EvalType").as<uint8_t>(PropKind::Byte);  // EUIExtentEvalType
        auto* base = unit == 1 ? widget : unit == 2 ? parent_of(r, widget) : scene_of(r, widget);  // 0x00c1f490
        (down ? place.least_height : place.least_width) = !unit ? value
                                                          : unit == 4 ? value * place.viewport[down]
                                                                      : value * get_extent(r, base, down, Scale::PixelViewport);
    }
    if (auto region = apt::property(component, "ClampRegion"); region.data) {
        region.data += region.property->elem_size;  // [1]: down
        if (region.field("bSubregionEnabled").flag())
            place.clamp = region.field("ClampRegionSize").field("Value").as<float>(PropKind::Float);
    }
    if (const auto* font = load_font(r, style.font)) place.font = &font->font;
    std::copy(style.text_padding, style.text_padding + 2, place.padding);
    return place;
}

TextRules rules_of(Runtime& r, const StyleValue& style, const float* viewport) {
    TextRules rules;
    if (const auto* font = load_font(r, style.font)) rules.font = &font->font;
    rules.clip = Clip(style.clip);
    rules.clip_align = style.clip_align;
    rules.align_x = style.align[0];
    rules.auto_scale = AutoScale(style.auto_scale);
    rules.minimum_scale = style.auto_scale_minimum;
    std::copy(viewport, viewport + 2, rules.viewport);
    return rules;
}

// 0x00c931a0
void size_widget(Runtime& r, Object* component, const StringPlace& place, const Extent& text) {
    auto* widget = component->outer;
    auto* bounds = bounds_of(r, widget);
    const auto set = [&](Face near, Face far, float size) {
        if (place.docked[near] && place.docked[far]) return;
        const bool before = !place.docked[near] && place.docked[far];
        const Face face = before ? near : far;
        const float value = before ? bounds[far] - size : size;
        change_face(r, widget, value, face, before ? Scale::PixelViewport : Scale::PixelOwner);
        bounds[face] = before ? value : bounds[near] + size;
        position_of(r, widget).invalid[face] = 0;
        dock_of(r, widget).resolved[face] = 1;
    };
    if (place.auto_height) set(Top, Bottom, string_height(place, text.h));
    if (place.auto_width) set(Left, Right, string_width(place, text.w));
}

void quad(const Object* texture, float x, float y, float w, float h, const float* uv, const float* color, float alpha,
          DrawList& out) {
    Quad q;
    q.texture = const_cast<Object*>(texture);
    q.x[0] = q.x[3] = x;
    q.x[1] = q.x[2] = x + w;
    q.y[0] = q.y[1] = y;
    q.y[2] = q.y[3] = y + h;
    q.u0 = uv[0];
    q.v0 = uv[1];
    q.u1 = uv[2];
    q.v1 = uv[3];
    std::copy_n(color, 4, q.color);
    q.color[3] *= alpha;
    q.blend = 2;  // BLEND_Translucent
    out.quads.push_back(q);
}

void draw_glyphs(const LoadedFont& font, const TextMetrics& m, float x, float y, std::u16string_view text, bool whole,
                 const float* color, float alpha, DrawList& out) {
    static std::vector<Glyph> glyphs;
    glyphs.clear();
    draw_text(m, x, y, text, whole, glyphs);
    for (const auto& glyph : glyphs) {
        const auto& c = *glyph.character;
        const auto* page = c.texture < font.pages.size() ? font.pages[c.texture] : nullptr;
        float size[2];
        if (!page || !picture_size(page, size) || !(glyph.w > 0.f) || !(glyph.h > 0.f)) continue;
        const float uv[4] = {float(c.u) / size[0], float(c.v) / size[1], float(c.u + c.w) / size[0],
                             float(c.v + c.h) / size[1]};
        quad(page, glyph.x, glyph.y, glyph.w, glyph.h, uv, color, alpha, out);
    }
}

// `color` null: each piece has the one of its own style.
void draw_nodes(Runtime& r, const StringState& state, const TextBox& box, const TextRules& rules, bool whole,
                const float* color, float alpha, DrawList& out) {
    std::vector<TextRun> runs;
    place(rules, box, state.nodes, runs);
    for (const auto& run : runs) {
        const auto& node = *run.node;
        const auto& look = state.looks[size_t(node.source)];
        if (node.picture) {
            const float all[4] = {0.f, 0.f, 1.f, 1.f};
            quad(state.pictures[size_t(node.source)], run.x, run.y, node.w, node.h, all, look.image_color, alpha, out);
            continue;
        }
        const auto* font = load_font(r, look.font);
        if (!font) continue;
        TextMetrics m;
        m.font = &font->font;
        std::copy(node.scale, node.scale + 2, m.scale);
        std::copy(node.style.spacing, node.style.spacing + 2, m.spacing);
        m.height = box.height;
        draw_glyphs(*font, m, run.x, run.y, node.text, whole, color ? color : look.text_color, alpha, out);
    }
}

bool same(const StyleValue& a, const StyleValue& b) {
    auto equal = [](const auto& x, const auto& y) { return std::equal(std::begin(x), std::end(x), std::begin(y)); };
    return a.font == b.font && a.image == b.image && a.attributes == b.attributes && a.clip == b.clip &&
           a.clip_align == b.clip_align && a.auto_scale == b.auto_scale && a.auto_scale_minimum == b.auto_scale_minimum &&
           equal(a.text_color, b.text_color) && equal(a.image_color, b.image_color) && equal(a.align, b.align) &&
           equal(a.text_scale, b.text_scale) && equal(a.text_spacing, b.text_spacing) &&
           equal(a.text_padding, b.text_padding);
}

// The nodes of the text, again when its value or its style is another one.
void read_text(Runtime& r, const Writer& writer, const StyleValue& style, bool plain, Object* picture, StringState& state) {
    if (state.parsed && same(style, state.style)) return;
    state.source.clear();
    state.looks.clear();
    state.pictures.clear();
    Parser parser{r, writer, state, Modifier(style), plain};
    if (picture) parser.add({}, picture);
    else parser.parse(state.value);
    state.style = style;
    state.parsed = true;
}

}  // namespace

Extent line_size(Runtime& r, const Object* font, const std::string& text) {
    const auto* loaded = load_font(r, font);
    TextMetrics m;
    m.font = loaded ? &loaded->font : nullptr;
    m.height = text_height(r.viewport()[0]);
    return measure(m, widen(text));
}
void draw_line(Runtime& r, const Object* font, const std::string& text, float x, float y, bool whole, const float* color,
               float alpha, DrawList& out, float across, float height) {
    const auto* loaded = load_font(r, font);
    if (!loaded) return;
    TextMetrics m;
    m.font = &loaded->font;
    m.scale[0] = across;
    m.height = height != 0.f ? height : text_height(r.viewport()[0]);
    draw_glyphs(*loaded, m, x, y, widen(text), whole, color, alpha, out);
}

void draw_paragraph(Runtime& r, const Object* font, const std::string& text, float x, float y, float width, const float* color, DrawList& out) {
    const auto* loaded = load_font(r, font);
    if (!loaded) return;
    TextMetrics m;
    m.font = &loaded->font;
    m.height = text_height(r.viewport()[0]);
    std::vector<ParagraphLine> lines;
    const auto wide = widen(text);
    paragraph(loaded->font, m.height, y, width, wide, lines);
    for (const auto& line : lines) draw_glyphs(*loaded, m, x, line.y, std::u16string_view(wide).substr(line.first, line.count), false, color, 1.f, out);
}

// 0x00ca9ae0
bool TextLook::open_style(const StyleValue& style) {
    if (!style.data) return false;
    for (size_t i = 1; i < groups.size(); ++i)  // the first is the look of the text itself
        if (groups[i].style.data == style.data) return false;  // a style that is open already is not opened again
    groups.push_back({style, {}});
    now = style;
    return true;
}
// 0x00c50ea0
bool TextLook::style_markup(const std::string& field, const std::function<bool(const std::string&, StyleValue&)>& find) {
    if (field.empty()) return false;
    if (field == "/") return close_style(), true;
    StyleValue style;
    if (!find(field, style) || !style.data) return false;  // no such style, or nothing in it for this state
    open_style(style);
    return true;  // also when it was open
}
// 0x00cb5b40
bool TextLook::font_markup(const std::string& field, const std::function<Object*(const std::string&)>& find) {
    if (field.empty()) return false;
    if (field == "/") return close_font(), true;
    auto* font = find(field);
    if (font) open_font(font);
    return font != nullptr;
}
// 0x00cabc30
void TextLook::close_style() {
    if (groups.size() < 2) return;
    groups.pop_back();
    now = groups.back().style;
    if (!groups.back().fonts.empty()) now.font = groups.back().fonts.back();
}
// 0x00caa8d0
void TextLook::open_font(Object* font) {
    auto& stack = groups.back().fonts;
    if (std::find(stack.begin(), stack.end(), font) != stack.end()) return;
    stack.push_back(font);
    now.font = font;
}
// 0x00caa940
void TextLook::close_font() {
    auto& stack = groups.back().fonts;
    if (stack.empty()) return;
    stack.pop_back();
    if (stack.empty()) now = groups.back().style;
    else now.font = stack.back();
}
// 0x00cb33c0
bool TextLook::color(const std::string& field) {
    static const char* const kParts[] = {"R=", "G=", "B=", "A="};
    for (int i = 0; i < 4; ++i) number_after(field, kParts[i], now.text_color[i]);
    return true;
}

bool told(Runtime& r, Object* component, const std::string& what) {
    return r.impl().probe && r.impl().probe(component, what, nullptr);
}
bool told(Runtime& r, Object* component, const char* what, int number) {
    return r.impl().probe && r.impl().probe(component, what + (" " + std::to_string(number)), nullptr);
}

Drawn& drawn(Runtime& r) {
    auto& one = r.impl().drawn;
    if (!one) one = std::make_shared<Drawn>();
    return *one;
}

void forget_drawn(Runtime& r, Object* scene) {
    auto& all = drawn(r);
    for (auto it = all.strings.begin(); it != all.strings.end();) {
        const Object* o = it->first;
        while (o && o != scene) o = o->outer;
        it = o ? all.strings.erase(it) : std::next(it);
    }
    if (!apt::property(r.client, "ActiveScenes").array().num && !r.world.get_object(r.client, "DiskAccessScene")) all = {};
}

const Object* readable(const Linker& linker, const Object* object) {
    if (!object || !object->package || !object->package->released()) return object;
    const auto path = object->path();
    for (const auto* other : linker.objects())
        if (other && other->name == object->name && other->cls == object->cls && other->package && !other->package->released() &&
            other->export_index >= 0 && other->path() == path)
            return other;
    return object;
}

// TdGame holds its own copy of six western fonts, and what names a font by its path gets that one. With Polish letters the PC
// has one font of that path, with these letters: ours is the one of the package that the path names.
const Object* font_of_package(const Linker& linker, const Object* font) {
    const Object* root = font;
    while (root->outer) root = root->outer;
    if (!font->package || font->package->fname() == root->name) return font;
    for (size_t i = 0; i < linker.packages().size(); ++i) {
        if (linker.packages()[i]->fname() != root->name) continue;
        for (const auto* o : linker.package_exports(i))
            if (o && o->name == font->name && o->cls == font->cls && o->path() == font->path()) return o;
    }
    return font;
}

// UFont. The tables of the characters are properties, the three that follow them are not: CharRemap, KerningPairs and
// KerningPairPageStarts.
const LoadedFont* load_font(Runtime& r, const Object* object) {
    if (!object) return nullptr;
    auto& fonts = drawn(r).fonts;
    auto& own = drawn(r).own_fonts[object];
    if (!own) own = font_of_package(r.world.linker(), object);
    object = own;
    if (const auto it = fonts.find(object); it != fonts.end()) return it->second.font.count ? &it->second : nullptr;
    auto& made = fonts[object];
    auto fail = [&](const std::string& why) -> const LoadedFont* {
        r.vm.log().push_back(object->path() + ": " + why);
        made.font.count = 0;
        return nullptr;
    };
    auto& font = made.font;
    const auto characters = apt::property(object, "Characters");
    for (int32_t i = 0; i < characters.array().num; ++i) {
        const auto c = characters.element(i);
        auto number = [&](const char* name) { return int16_t(c.field(name).as<int32_t>(PropKind::Int)); };
        font.characters.push_back({number("StartU"), number("StartV"), number("USize"), number("VSize"),
                                   number("VerticalOffset"), c.field("TextureIndex").as<uint8_t>(PropKind::Byte)});
    }
    const auto pages = apt::property(object, "Textures");
    for (int32_t i = 0; i < pages.array().num; ++i) {
        made.pages.push_back(pages.element(i).object());
        font.textures.push_back(made.pages.back() != nullptr);
    }
    const auto resolutions = apt::property(object, "ResolutionTestTable");
    for (int32_t i = 0; i < resolutions.array().num; ++i)
        font.resolutions.push_back(resolutions.element(i).as<float>(PropKind::Float));
    font.count = apt::property(object, "NumCharacters").as<int32_t>(PropKind::Int);
    font.kerning = apt::property(object, "Kerning").as<int32_t>(PropKind::Int);
    font.remapped = apt::property(object, "IsRemapped").as<int32_t>(PropKind::Int) != 0;

    size_t at = 0;
    std::string error;
    object = readable(r.world.linker(), object);
    if (!object->package || object->export_index < 0) return fail("a font of no package");
    if (!audio_native_tail_offset(*object->package, object->export_index, &at, &error)) return fail(error);
    const auto& entry = object->package->exports()[size_t(object->export_index)];
    std::vector<uint8_t> bytes(size_t(entry.serial_size) - at);
    if (!object->package->read_range(uint64_t(entry.serial_offset) + at, bytes.data(), bytes.size()))
        return fail("cannot read the font");
    Reader in(bytes.data(), bytes.size(), object->package->summary().big_endian());
    auto count = [&](size_t size) {
        const int32_t n = in.remaining() >= 4 ? in.i32() : 0;
        return n < 0 || size_t(n) > in.remaining() / size ? size_t(0) : size_t(n);
    };
    for (size_t n = count(4); n; --n) {
        const char16_t from = in.u16();
        font.remap.emplace_back(from, char16_t(in.u16()));
    }
    std::sort(font.remap.begin(), font.remap.end());
    for (size_t n = count(8); n; --n) {
        const uint32_t key = in.u32();
        font.pairs.push_back({key, in.f32()});
    }
    for (size_t n = count(4); n; --n) font.pages.push_back(in.i32());
    font.prepare();
    return font.count ? &made : fail("no characters");
}

void set_text(Runtime& r, Object* component, const std::string& value) {
    if (told(r, component, "value " + value)) return;
    auto& state = drawn(r).strings[component];
    state.value = widen(value);
    state.parsed = false;
    relayout_text(r, component);
}

std::string text_of(Runtime& r, Object* component, bool processed) {
    const auto& strings = drawn(r).strings;
    const auto it = strings.find(component);
    if (it == strings.end()) return {};
    if (!processed) return narrow(it->second.value);  // 0x00ca9790
    std::string out;
    for (const auto& node : it->second.source) out += narrow(node.text);
    return out;
}

void relayout_text(Runtime& r, Object* component) {
    if (told(r, component, "layout")) return;
    drawn(r).strings[component].waiting = true;
    r.request(component->outer, Runtime::Positions);
}

void restyle_text(Runtime& r, Object* component) {
    StyleValue style;
    string_style(r, component, style);
    if (!same(style, drawn(r).strings[component].style)) relayout_text(r, component);
}

void parse_text(Runtime& r, Object* component, const StyleValue& style) {
    auto& state = drawn(r).strings[component];
    state.parsed = false;
    read_text(r, {component->outer, apt::property(component, "StringStyle")}, style, r.world.get_bool(component, "bIgnoreMarkup"),
              nullptr, state);
}

void resolve_text(Runtime& r, Object* component) {
    if (told(r, component, "resolve")) return;
    auto& state = drawn(r).strings[component];
    if (!state.waiting) return;
    StyleValue style;
    string_style(r, component, style);
    const auto place = place_of(r, component, style);
    TextBox box;
    if (!string_box(place, box)) return;
    if (!state.parsed || !same(style, state.style)) parse_text(r, component, style);
    std::copy(style.text_scale, style.text_scale + 2, box.scale);
    state.waiting = false;
    state.extent = format(rules_of(r, style, place.viewport), box, state.source, state.nodes);
    state.box = box;
    size_widget(r, component, place, state.extent);
}

void set_free_text(StringState& state, const std::string& value) {
    state.value = widen(value);
    state.parsed = false;
}
std::string free_text(const StringState& state) {
    std::string out;
    for (const auto& node : state.source) out += narrow(node.text);
    return out;
}
void read_free_text(Runtime& r, Object* widget, const uint8_t* reference, const StyleValue& style, Object* picture,
                    StringState& state) {
    auto own = apt::property(widget, "PrimaryStyle");
    own.data = reference;
    read_text(r, {widget, own}, style, false, picture, state);
}
float line_of(Runtime& r, const StringState& state, float height) {
    float tall = 0.f;
    const auto look = [&](const Object* object) {
        const auto* font = load_font(r, object);
        return font ? float(font->font.scale(height)) * default_size(font->font, nullptr, height).h : 0.f;
    };
    for (size_t i = 0; i < state.source.size(); ++i)
        if (!state.source[i].picture) tall = std::max(tall, look(state.looks[i].font));
    return tall != 0.f ? tall : look(state.style.font);
}
void lay_out_free_text(Runtime& r, Object* widget, const TextBox& box, StringState& state) {
    float viewport[2];
    viewport_size(r, widget, viewport);
    state.box = box;
    std::copy(state.style.text_scale, state.style.text_scale + 2, state.box.scale);
    state.box.height = text_height(viewport[0]);
    state.extent = format(rules_of(r, state.style, viewport), state.box, state.source, state.nodes);
}
void draw_free_text(Runtime& r, Object* widget, const StringState& state, const TextBox& place, bool whole, float alpha,
                    DrawList& out) {
    float viewport[2];
    viewport_size(r, widget, viewport);
    TextBox box = state.box;
    box.x = place.x, box.y = place.y, box.w = place.w, box.h = place.h;
    draw_nodes(r, state, box, rules_of(r, state.style, viewport), whole, nullptr, alpha, out);
}

bool plan_string(Runtime& r, Object* component, StringPlan& plan) {
    auto& style = plan.style;
    if (!string_style(r, component, style)) return false;
    const auto& state = drawn(r).strings[component];
    plan.place = place_of(r, component, style);
    plan.rules = rules_of(r, style, plan.place.viewport);
    const float text[2] = {state.extent.w, state.extent.h};
    float origin[4];
    string_origin(plan.place, style.align, text, origin);
    plan.box = state.box;
    plan.box.x = origin[0];
    plan.box.y = origin[1];
    plan.box.w = origin[2];
    plan.box.h = origin[3];
    plan.whole = !r.world.get_bool(component, "bDisablePixelAligning");
    if (need(component, "DropShadowStyle") && component_style(r, component, "DropShadowStyle", plan.shadow_style))
        if (const auto* font = load_font(r, plan.shadow_style.font)) {
            plan.shadow = true;
            plan.parts[0] = r.world.get_float(component, "HorizontalPctOffset");
            plan.parts[1] = r.world.get_float(component, "VerticalPctOffset");
            plan.under = plan.box;
            shadow_origin(font->font, plan.box.height, plan.parts, plan.whole, &plan.under.x, &plan.under.y);
        }
    return true;
}

void draw_string(Runtime& r, Object* component, float alpha, DrawList& out) {
    auto& state = drawn(r).strings[component];
    if (state.nodes.empty() && !(state.extent.w != 0.f || state.extent.h != 0.f)) {
        if (!state.value.empty() && !state.parsed) relayout_text(r, component);
        return;
    }
    if (float now; run_fade(r, component, &now))
        if (const auto* own = need(component, "TextStyleCustomization");
            own && set_opacity(in<TextOverride>(component, own), now))
            restyle_text(r, component);
    StringPlan plan;
    if (!plan_string(r, component, plan)) return;
    if (plan.shadow) draw_nodes(r, state, plan.under, plan.rules, false, plan.shadow_style.text_color, alpha, out);
    draw_nodes(r, state, plan.box, plan.rules, plan.whole, nullptr, alpha, out);
}

// The faces that a text needs before it can be laid out (text_faces), then the ones that they hang on. False for a
// circle.
bool text_docking(Runtime& r, Object* component, std::vector<DockingNode>& stack, Face face) {
    if (told(r, component, "docking", face)) return true;
    auto* widget = component->outer;
    for (const auto& node : stack)
        if (node.widget == widget && node.face == face) return true;
    auto& dock = dock_of(r, widget);
    if (dock.linking[face]) return false;  // a circle
    dock.linking[face] = 1;
    bool docked[4], ok = true;
    for (int i = 0; i < 4; ++i) docked[i] = dock.target_face[i] < kUndocked;
    int before[3];
    const int count = text_faces(docked, auto_size(component, false).field("bAutoSizeEnabled").flag(),
                                 auto_size(component, true).field("bAutoSizeEnabled").flag(), face, before);
    for (int i = 0; i < count; ++i) ok = ok && text_docking(r, component, stack, Face(before[i]));
    if (docked[face])
        if (auto* target = dock.target[face] == dock.owner ? nullptr : dock.target[face])
            ok = r.ops(target).add_docking_node(r, target, stack, Face(dock.target_face[face])) && ok;
    stack.push_back({widget, face});
    dock.linking[face] = 0;
    return ok;
}

// ---- the picture ----

void set_image(Runtime& r, Object* component, Object* picture) {
    if (told(r, component, "image", picture != nullptr)) return;
    auto* reference = r.world.get_object(component, "ImageRef");
    if (!reference) {
        auto* type = r.world.linker().find_class("Engine.UITexture");
        if (!type) return;
        reference = r.vm.new_object(type, component, names().make("ImageRef"));
        r.vm.note_lifetime(reference);
        r.world.set_object(component, "ImageRef", reference);
    }
    r.world.set_object(reference, "ImageTexture", picture);
}

void draw_image(Runtime& r, Object* component, const ImageBox& place, float alpha, DrawList& out) {
    // 0x00c8f770 makes the reference as soon as there is a style: without one the picture is the one of the style.
    auto* reference = r.world.get_object(component, "ImageRef");
    const auto* own = need(component, "StyleCustomization");
    if (!own) return;
    auto& custom = in<ImageOverride>(component, own);
    if (float now; run_fade(r, component, &now)) set_opacity(custom, now);
    StyleValue style;
    if (!component_style(r, component, "ImageStyle", style)) return;
    customize(custom, style);
    auto* picture = reference ? r.world.get_object(reference, "ImageTexture") : nullptr;
    const bool mine = picture != nullptr;
    if (!mine) picture = style.image;
    if (!picture) return;
    ImageBox box = place;
    if (custom.set & 1) std::copy_n(custom.coordinates, 4, box.coordinates);  // 0x00c43210
    box.whole = !r.world.get_bool(component, "bDisablePixelAligning");
    draw_picture(r, picture, mine, style, box, alpha, out);
}

// AnimationLoading, the picture of the sign that the disk is at work: a white circle that turns over its own shadow. Its
// expressions: the place times 1.05, less .04 for the shadow, turned around the middle by -5 radians a second of real time
// (the rows of the turn: 0x00bf1a40); the opacity is c + .5 (1 - c) s. The picture turns here and not its coordinates.
// AnimationLoadingBlack, for the signs with black words, is the same circle in black and without a shadow.
const Object* sign_picture(const Object* material, Name name) {  // among the pictures that its expressions read
    const auto nodes = apt::property(material, "Expressions");
    for (int32_t i = 0; nodes.data && i < nodes.array().num; ++i)
        if (const auto* node = nodes.element(i).object(); node && apt::is_a(node, "MaterialExpressionTextureSample"))
            if (const auto* picture = apt::property(node, "Texture").object(); picture && picture->name == name) return picture;
    return nullptr;
}
void draw_circle(const Object* circle, bool black, const Tile& t, float seconds, float alpha, DrawList& out) {
    const double turn = std::fmod(double(seconds) * -5., 2. * 3.14159265358979323846);
    const float s = float(std::sin(turn)), c = float(std::cos(turn)), whole[4] = {0, 0, 1, 1};
    static const float shadow[4] = {0.f, .31f, .51f, .5f}, white[4] = {1, 1, 1, 1}, dark[4] = {0, 0, 0, 1};
    for (const bool under : {true, false}) {
        if (under && black) continue;
        quad(circle, 0, 0, 1, 1, whole, under ? shadow : black ? dark : white, alpha, out);
        auto& q = out.quads.back();
        q.opacity = true;
        for (int i = 0; i < 4; ++i) {
            const float x = q.x[i] - .5f, y = q.y[i] - .5f, off = under ? .54f : .5f;
            q.x[i] = t.x + ((c * x + s * y + off) / 1.05f - t.u) / t.ul * t.w;
            q.y[i] = t.y + ((c * y - s * x + off) / 1.05f - t.v) / t.vl * t.h;
        }
    }
}
void draw_save_sign(const Object* const* pictures, const Tile& t, float seconds, float alpha, DrawList& out) {
    static const float shadow[4] = {0.f, .31f, .51f, .5f}, white[4] = {1, 1, 1, 1};
    static std::vector<SignPiece> pieces;
    pieces.clear();
    save_sign(seconds, pieces);
    for (const auto& p : pieces) {
        const float uv[4] = {p.u0, p.v0, p.u1, p.v1};
        quad(pictures[p.arrow], t.x + (p.x0 - t.u) / t.ul * t.w, t.y + (p.y0 - t.v) / t.vl * t.h, (p.x1 - p.x0) / t.ul * t.w,
             (p.y1 - p.y0) / t.vl * t.h, uv, p.shadow ? shadow : white, alpha, out);
        out.quads.back().opacity = true;
    }
}

void draw_picture(Runtime& r, Object* picture, bool mine, const StyleValue& style, const ImageBox& box, float alpha, DrawList& out) {
    ImageLook look;
    for (int i = 0; i < 2; ++i) {
        look.adjust[i] = Adjust(style.image_adjust[i]);
        look.align[i] = style.image_align[i];
        look.padding[i] = style.image_padding[i];
    }
    std::copy_n(style.coordinates, 4, look.coordinates);
    float size[2];
    if (!picture_size(picture, size)) size[0] = size[1] = 1.f;
    std::vector<Tile> tiles;
    image_tiles(size, mine, look, box, tiles);
    int16_t column = -1;
    if (Column c; read_column(picture, c)) column = int16_t(out.columns.size()), out.columns.push_back(c);
    static const auto kLoading = names().make("AnimationLoading"), kBlack = names().make("AnimationLoadingBlack"), kSaving = names().make("AnimationSaving"),
                      kCircle = names().make("LoadingCircle"), kRing = names().make("SavingRing"), kArrow = names().make("SavingArrow");
    if ((picture->name == kLoading || picture->name == kBlack || picture->name == kSaving) && apt::type_name(picture) == "Material") {
        const bool saving = picture->name == kSaving;
        const Object* parts[] = {sign_picture(picture, saving ? kRing : kCircle), saving ? sign_picture(picture, kArrow) : nullptr};
        const float seconds = r.world.get_float(r.world.world_info(), "RealTimeSeconds"), seen = style.image_color[3] * alpha;
        if (parts[0] && (parts[1] || !saving)) {
            for (const auto& t : tiles)
                saving ? draw_save_sign(parts, t, seconds, seen, out) : draw_circle(parts[0], picture->name == kBlack, t, seconds, seen, out);
            return;
        }
    }
    for (const auto& t : tiles) {
        const float uv[4] = {t.u, t.v, t.u + t.ul, t.v + t.vl};
        quad(picture, t.x, t.y, t.w, t.h, uv, style.image_color, alpha, out);
        out.quads.back().column = column;
    }
}

}  // namespace amr::ui
