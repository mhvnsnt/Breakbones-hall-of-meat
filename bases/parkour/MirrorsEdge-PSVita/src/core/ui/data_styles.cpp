// Skins and styles. A UISkin holds the styles, a UIStyle one UIStyle_Data for each state of a widget, and
// a widget names its style in a UIStyleReference.
// The table of the states is not a property: it follows the properties of a UIStyle in its package.
#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <unordered_map>

#include "core/audio_data.h"
#include "core/linker.h"
#include "core/ui/base.h"
#include "core/ui/data.h"

namespace amr::ui {
namespace {

using StyleId = std::array<int32_t, 4>;
constexpr StyleId kNoStyle{};
constexpr uint64_t kTemplate = RF_ClassDefaultObject | RF_ArchetypeObject;

struct Skin {
    Object* skin = nullptr;
    std::map<StyleId, Object*> by_id;             // StyleLookupTable
    std::unordered_map<uint64_t, Object*> by_tag;  // StyleNameMap
    std::unordered_map<const Object*, std::vector<std::pair<Object*, Object*>>> states;  // UIStyle.StateDataMap
    std::map<std::pair<const Object*, const Object*>, StyleValue> values;  // a style never changes in the game
};
Skin& loaded() {
    static Skin one;
    return one;
}

StyleId id_at(const apt::Value& value) {
    StyleId id{};
    if (value.data) std::memcpy(id.data(), value.data, sizeof id);  // A B C D
    return id;
}
Name name_at(const Object* object, const char* property) {
    return apt::property(object, property).as<Name>(PropKind::Name);
}

// 00c4cd00: after the properties, a count and then a state and its data each time.
void read_states(Runtime& rt, const Object* style, std::vector<std::pair<Object*, Object*>>& out) {
    if (!style->package || style->export_index < 0) return;
    size_t at = 0;
    std::string error;
    if (!audio_native_tail_offset(*style->package, style->export_index, &at, &error)) {
        rt.vm.log().push_back(style->path() + ": " + error);
        return;
    }
    const auto& entry = style->package->exports()[size_t(style->export_index)];
    std::vector<uint8_t> bytes(size_t(entry.serial_size) - at);
    if (bytes.size() < 4 || !style->package->read_range(uint64_t(entry.serial_offset) + at, bytes.data(), bytes.size())) return;
    Reader r(bytes.data(), bytes.size(), style->package->summary().big_endian());
    const int32_t count = r.i32();
    if (count < 0 || size_t(count) > r.remaining() / 8) {
        rt.vm.log().push_back(style->path() + ": bad table of states");
        return;
    }
    for (int32_t i = 0; i < count; ++i) {
        const int32_t state = r.i32(), data = r.i32();
        out.emplace_back(rt.world.linker().resolve(style->package, state), rt.world.linker().resolve(style->package, data));
    }
}

// 00c4ed10: the skin that this one is made from first, so that its own styles take their place.
void add_styles_of(Runtime& rt, Skin& to, const Object* skin) {
    if (!skin) return;
    if (apt::is_a(skin->archetype, "UISkin") && (skin->archetype->flags & RF_ClassDefaultObject) == 0)
        add_styles_of(rt, to, skin->archetype);
    const auto styles = apt::property(skin, "Styles");
    for (int32_t i = 0; i < styles.array().num; ++i) {
        auto* style = styles.element(i).object();
        if (!style) continue;
        to.by_id[id_at(apt::property(style, "StyleID"))] = style;
        to.by_tag[name_key(name_at(style, "StyleTag"))] = style;
    }
}

Skin& skin_of(Runtime& rt) {
    auto& one = loaded();
    if (one.skin == rt.skin) return one;
    one = {};
    one.skin = rt.skin;
    add_styles_of(rt, one, rt.skin);
    return one;
}

const std::vector<std::pair<Object*, Object*>>& states_of(Runtime& rt, const Object* style) {
    const auto [it, fresh] = loaded().states.try_emplace(style);
    if (fresh) read_states(rt, style, it->second);
    return it->second;
}

// The style that this one is made from. None when that is a template, or inside of one.
const Object* parent_style(const Object* style) {
    const auto* from = style->archetype;
    if (!apt::is_a(from, "UIStyle")) return nullptr;
    for (const auto* o = from; o; o = o->outer)
        if ((o->flags & kTemplate) != 0) return nullptr;
    return from;
}

// The template that a state of a widget was made from: the tables of the styles name those.
const Object* template_of(const Object* state) {
    // An object that the game made keeps no archetype here; on the PC it is the default object of its class.
    const auto* made = state;
    while (state && (state->flags & kTemplate) == 0) state = apt::is_a(state->archetype, "UIState") ? state->archetype : nullptr;
    if (!state && made) return made->cls->cdo;
    return state;
}

// 00c4fe80
Object* data_for(Runtime& rt, const Object* style, const Object* state) {
    const auto* first = template_of(state);
    for (; style; style = parent_style(style)) {
        const auto& table = states_of(rt, style);
        for (const auto* key = first; key && key->cls == state->cls;
             key = apt::is_a(key->archetype, "UIState") ? key->archetype : nullptr) {
            auto it = std::find_if(table.begin(), table.end(), [&](const auto& entry) { return entry.first == key; });
            if (it == table.end()) continue;
            if (it->second) return it->second;
            break;
        }
    }
    return nullptr;
}

// 00c4ffe0
Object* data_for_class(Runtime& rt, const Object* style, const Class* type) {
    for (; style; style = apt::is_a(style->archetype, "UIStyle") ? style->archetype : nullptr)
        for (const auto& [state, data] : states_of(rt, style))
            if (state && state->cls == type && data) return data;
    return nullptr;
}

// One half of a UIStyle_Combo: data of its own, else the data of another style for a state.
// 00c50620
Object* part(Runtime& rt, const Object* combo, const char* name) {
    const auto from = apt::property(combo, name);
    const auto* owner = from.field("OwnerStyle").object();
    if (!owner && apt::is_a(combo->outer, "UIStyle")) owner = combo->outer;  // 00c504a0
    if (auto* own = from.field("CustomStyleData").object(); own && own->outer) {
        const auto* holder = apt::is_a(own->outer, "UIStyle") ? own->outer : own->outer->outer;
        if (apt::is_a(holder, "UIStyle") && holder == owner && apt::property(own, "bEnabled").flag()) return own;
    }
    const auto* source = from.field("SourceStyle").object();
    if (const auto id = id_at(from.field("SourceStyleID")); id != kNoStyle) {  // 00c488c0
        const auto it = loaded().by_id.find(id);
        source = it == loaded().by_id.end() ? nullptr : it->second;
    }
    const auto* state = from.field("SourceState").object();
    if (!source || !state) return nullptr;
    if (auto* data = data_for(rt, source, state)) return data;
    return data_for_class(rt, source, rt.world.linker().find_class("Engine.UIState_Enabled"));  // GetDefaultStyle
}

template <class T, size_t N>
void values(const Object* data, const char* name, T (&out)[N]) {  // a property of N equal values, or a struct of them
    const auto value = apt::property(data, name);
    if (value.data) std::memcpy(out, value.data, sizeof out);
}

void text_part(const Object* text, StyleValue& out) {
    if (!text) {
        const float black[4] = {0.f, 0.f, 0.f, 1.f};
        std::memcpy(out.text_color, black, sizeof black);
        out.align[0] = out.align[1] = out.clip = out.clip_align = 4;  // past the last of the enum: nothing said
        return;
    }
    values(text, "StyleColor", out.text_color);
    values(text, "StylePadding", out.text_padding);
    out.font = apt::property(text, "StyleFont").object();
    static const char* const kAttributes[] = {"Bold", "Italic", "Underline", "Shadow", "Strikethrough"};
    const auto attributes = apt::property(text, "Attributes");
    for (uint32_t i = 0; i < 5; ++i)
        if (attributes.field(kAttributes[i]).flag()) out.attributes |= 1u << i;
    values(text, "Alignment", out.align);
    out.clip = apt::property(text, "ClipMode").as<uint8_t>(PropKind::Byte);
    out.clip_align = apt::property(text, "ClipAlignment").as<uint8_t>(PropKind::Byte);
    const auto fit = apt::property(text, "AutoScaling");
    out.auto_scale_minimum = fit.field("MinScale").as<float>(PropKind::Float);
    out.auto_scale = fit.field("AutoScaleMode").as<uint8_t>(PropKind::Byte);
    values(text, "Scale", out.text_scale);
    values(text, "SpacingAdjust", out.text_spacing);
}

void image_part(const Object* image, StyleValue& out) {
    if (!image) {
        const float black[4] = {0.f, 0.f, 0.f, 1.f};
        std::memcpy(out.image_color, black, sizeof black);
        return;
    }
    values(image, "StyleColor", out.image_color);
    values(image, "StylePadding", out.image_padding);
    out.image = apt::property(image, "DefaultImage").object();
    values(image, "Coordinates", out.coordinates);
    auto fit = apt::property(image, "AdjustmentType");
    for (int i = 0; fit.data && i < 2; ++i, fit.data += fit.property->elem_size) {
        out.image_adjust[i] = fit.field("AdjustmentType").as<uint8_t>(PropKind::Byte);
        out.image_align[i] = fit.field("Alignment").as<uint8_t>(PropKind::Byte);
    }
}

// 00c50840, always from the start: a part that the style has not is black and without a picture or a font.
StyleValue combined(Runtime& rt, const Object* data) {
    StyleValue out;
    out.data = data;
    const bool combo = apt::is_a(data, "UIStyle_Combo");
    const auto* text = combo ? part(rt, data, "TextStyle") : data;
    const auto* image = combo ? part(rt, data, "ImageStyle") : data;
    text_part(apt::is_a(text, "UIStyle_Text") ? text : nullptr, out);
    image_part(apt::is_a(image, "UIStyle_Image") ? image : nullptr, out);
    return out;
}

// UIStyleReference in the memory of our scripts.
struct Reference {
    int32_t tag = -1, type = -1, id = -1, resolved = -1;
};
const Reference& layout(Runtime& rt) {
    static Reference at;
    static const Linker* made_for = nullptr;
    if (made_for == &rt.world.linker()) return at;
    at = {};
    made_for = &rt.world.linker();
    if (const auto* type = rt.world.linker().find("Engine.UIRoot.UIStyleReference"))
        for (const auto* p : static_cast<const Struct*>(type)->all_props) {
            const auto name = names().str(p->name);
            if (name == "DefaultStyleTag") at.tag = p->offset;
            if (name == "RequiredStyleClass") at.type = p->offset;
            if (name == "AssignedStyleID") at.id = p->offset;
            if (name == "ResolvedStyle") at.resolved = p->offset;
        }
    return at;
}

bool fits(const Object* style, const Class* required) {
    const auto* type = static_cast<const Class*>(apt::property(style, "StyleDataClass").object());
    if (!type) return false;
    for (const Struct* c = type; required && c != required; c = static_cast<const Struct*>(c->super))
        if (!c) return false;
    return true;
}

Object* by_tag(const char* tag) {
    const auto it = loaded().by_tag.find(name_key(names().make_split(tag)));
    return it == loaded().by_tag.end() ? nullptr : it->second;
}

// 00c49d70: the style that the reference names, else its default, else the default of its kind.
Object* resolve(Runtime& rt, const uint8_t* reference) {
    const auto& at = layout(rt);
    auto& skin = skin_of(rt);
    StyleId id;
    std::memcpy(id.data(), reference + at.id, sizeof id);
    const Class* required = nullptr;
    std::memcpy(&required, reference + at.type, sizeof required);
    if (id != kNoStyle)
        if (const auto it = skin.by_id.find(id); it != skin.by_id.end() && fits(it->second, required)) return it->second;
    Name tag;  // 00c48950
    std::memcpy(&tag, reference + at.tag, sizeof tag);
    Object* style = nullptr;
    if (const auto it = skin.by_tag.find(name_key(tag)); tag.index && it != skin.by_tag.end()) style = it->second;
    auto kind = [&](const char* path) {
        const auto* type = rt.world.linker().find_class(path);
        for (const Struct* c = required; c; c = static_cast<const Struct*>(c->super))
            if (c == type) return true;
        return false;
    };
    if (!style && required)
        style = kind("Engine.UIStyle_Text") ? by_tag("DefaultTextStyle")
              : kind("Engine.UIStyle_Image") ? by_tag("DefaultImageStyle")
              : kind("Engine.UIStyle_Combo") ? by_tag("DefaultComboStyle") : nullptr;
    return style && fits(style, required) ? style : nullptr;
}

// 00c81910. Nobody keeps a value of a style here, so there is only the text to lay out again.
void styles_changed(Runtime& rt, Object* widget) {
    const auto& ops = rt.ops(widget);
    if (ops.style_resolved) ops.style_resolved(rt, widget, nullptr, true);
    rt.request(widget, Runtime::Formatting);
}

}  // namespace

bool style_in_state(Runtime& rt, const uint8_t* reference, const Object* state, StyleValue& out) {
    const auto& at = layout(rt);
    if (!reference || !rt.skin || at.resolved < 0) return false;
    auto& cache = skin_of(rt);
    Object* found = nullptr;  // 00c4b0b0
    std::memcpy(&found, reference + at.resolved, sizeof found);
    if (!found || found->outer != rt.skin) {
        found = resolve(rt, reference);
        if (!found) return false;
        std::memcpy(const_cast<uint8_t*>(reference) + at.resolved, &found, sizeof found);
    }
    const auto key = std::make_pair(static_cast<const Object*>(found), template_of(state));
    auto it = cache.values.find(key);
    if (it == cache.values.end()) it = cache.values.emplace(key, combined(rt, data_for(rt, found, state))).first;
    out = it->second;
    return true;
}

bool Runtime::style(Object* widget, const uint8_t* reference, StyleValue& out) {
    return widget && style_in_state(*this, reference, current_state(widget), out);
}

bool Runtime::style(Object* widget, const char* reference_property, StyleValue& out) {
    const auto reference = apt::property(widget, reference_property);
    return reference.data && style(widget, reference.data, out);
}

const std::vector<std::pair<Object*, Object*>>& style_states(Runtime& rt, const Object* style) {
    return states_of(rt, style);
}

void forget_skin() { loaded() = {}; }

void add_styles(Runtime& rt) { rt.impl().restyle = styles_changed; }

}  // namespace amr::ui
