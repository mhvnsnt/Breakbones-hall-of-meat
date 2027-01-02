// The widgets that change a value of a data store: the option button of Mirror's Edge and the slider.
#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include "core/ui/data.h"
#include "core/ui/widget_objects.h"
#include "core/ui/widget_values.h"

namespace amr::ui {
namespace {

Runtime* running = nullptr;

// What the super classes of `path` do for this step.
template <class F>
F above(Runtime& r, F WidgetOps::*step, bool game) {
    const auto& tables = r.impl().widget_tables;
    for (const char* path : {game ? "TdGame.TdUIObject" : "Engine.UIObject", "Engine.UIObject", "Engine.UIScreenObject"})
        if (const auto it = tables.find(path); it != tables.end() && it->second.*step) return it->second.*step;
    return nullptr;
}
template <class T>
T* place_of(Object* o, const char* name, const char* field = nullptr) {
    const auto whole = apt::property(o, name);
    const auto value = field ? whole.field(field) : whole;
    return reinterpret_cast<T*>(const_cast<uint8_t*>(value.data));
}
std::string source_of(Object* o) {
    const auto* text = place_of<ScriptArray>(o, "DataSource", "MarkupString");
    return text ? str_get(*text) : std::string();
}
Name key_name(const char* text) { return names().make(text); }
Object* part(Runtime& r, Object* o, const char* name) { return r.world.get_object(o, name); }

float pixels(Runtime& r, Object* widget, const char* name) { return extent_pixels(r, widget, apt::property(widget, name)); }

bool has_focus(Runtime& r, Object* o) { return active_state(o, r.impl().types.focused, 0) != nullptr; }  // 0x00c5a110

// ---- UITdOptionButton ----
struct Choice {
    Object* store = nullptr;
    std::string field;
};
Choice choice_of(Runtime& r, Object* o) {
    Choice c;
    c.store = r.store(source_of(o), scene_of(r, o), &c.field);
    return c;
}
bool rows_of(Runtime& r, const Choice& c, std::vector<int32_t>& out) {
    if (!c.store) return false;
    const auto& ops = r.store_ops(c.store);
    return ops.rows && ops.rows(r, c.store, c.field, out);
}
bool row_enabled(Runtime& r, const Choice& c, int32_t row) {
    const auto& ops = r.store_ops(c.store);
    return !ops.enabled || ops.enabled(r, c.store, c.field, row);
}
// 0x0126aa10
std::vector<int32_t> elements(Runtime& r, Object* o, const Choice& c) {
    std::vector<int32_t> rows;
    if (!rows_of(r, c, rows)) return {};
    option_rows(rows, r.world.get_bool(o, "bIncludeDisabledItems"), [&](int32_t row) { return row_enabled(r, c, row); });
    return rows;
}
int32_t count_of(Runtime& r, Object* o) { return int32_t(elements(r, o, choice_of(r, o)).size()); }  // 0x0126be30
int32_t current_of(Object* o) { return apt::property(o, "CurrentIndex").as<int32_t>(PropKind::Int); }

bool element_text(Runtime& r, Object* o, const Choice& c, const std::vector<int32_t>& rows, int32_t index, std::string& out) {
    if (index < 0 || index >= int32_t(rows.size())) return false;
    const auto& ops = r.store_ops(c.store);
    Name tag = apt::property(o, "CellTag").as<Name>(PropKind::Name);
    if (tag.none()) tag = names().make_split(c.field.c_str());
    FieldValue value;
    if (!ops.cell || !ops.cell(r, c.store, c.field, rows[size_t(index)], tag, value)) return false;
    out = value.text;
    return true;
}
// 0x01270290
bool element_text(Runtime& r, Object* o, int32_t index, std::string& out) {
    const auto c = choice_of(r, o);
    return element_text(r, o, c, elements(r, o, c), index, out);
}

// 0x01272c60: the store, and the element that has the value of the field now. Without one the choice stays.
void find_choice(Runtime& r, Object* o) {
    r.bind(o, "DataSource");
    const auto c = choice_of(r, o);
    if (!c.store) return;
    const auto source = source_of(o);
    FieldValue value;
    if (!r.read(source, scene_of(r, o), value)) {
        const Name tag = apt::property(o, "CellTag").as<Name>(PropKind::Name);
        if (tag.none()) return;
        auto other = source;
        const bool closed = !other.empty() && other.back() == '>';
        if (closed) other.pop_back();
        other += "." + names().str(tag) + (closed ? ">" : "");
        value = {};
        if (!r.read(other, scene_of(r, o), value)) return;
    }
    if (!value.set) return;
    const auto rows = elements(r, o, c);
    std::string text;
    for (int32_t i = 0; i < int32_t(rows.size()); ++i)
        if (text.clear(), element_text(r, o, c, rows, i, text) && same_text(text, value.text)) return set_number(o, "CurrentIndex", i);
}
// 0x01270480
void show_choice(Runtime& r, Object* o) {
    std::string text;
    auto* string = part(r, o, "StringRenderComponent");
    if (string && element_text(r, o, current_of(o), text)) set_text(r, string, text);
}

// 0x0126bee0 and 0x0126aad0. Without a state the arrow takes the one that its side of the list calls for.
void arrow_state(Runtime& r, Object* o, bool right, const Class* state = nullptr) {
    const auto& types = r.impl().types;
    auto* arrow = part(r, o, right ? "ArrowRightButton" : "ArrowLeftButton");
    if (!state) {
        const bool wrap = r.world.get_bool(o, "bWrapOptions");
        const bool more = right ? option_has_next(current_of(o), count_of(r, o), wrap)
                                : option_has_previous(current_of(o), count_of(r, o), wrap);
        const Class* const states[] = {types.disabled, types.enabled, types.focused};
        state = states[int(option_arrow(more, has_focus(r, o)))];
    }
    if (!arrow || told(r, arrow, "state " + names().str(state->name))) return;
    if (state != types.focused) deactivate_class(r, arrow, types.focused, 0);
    if (state != types.pressed) deactivate_class(r, arrow, types.pressed, 0);
    if (state != types.disabled)
        if (const auto& ops = r.ops(arrow); ops.set_enabled) ops.set_enabled(r, arrow, true, 0);
    activate_class(r, arrow, state, 0);
}
// 0x0126c110
void arrow_states(Runtime& r, Object* o) {
    arrow_state(r, o, false);
    arrow_state(r, o, true);
}

// 0x00c5efd0: the only one that the widget listens to, else the first
int32_t first_player(Runtime& r, Object* o) {
    return only_player(r.world.get_byte(o, "PlayerInputMask"));
}
// 0x01273210, 0x01273020
void set_choice(Runtime& r, Object* o, int32_t index) {
    if (!option_takes(index, count_of(r, o))) return;
    set_number(o, "CurrentIndex", index);
    const int32_t player = first_player(r, o);
    show_choice(r, o);
    delegate_call(r, o, "OnValueChanged", {o, player});
    r.fire(o, "Engine.UIEvent_ValueChanged", player, o);
}

// The two arrows are buttons of the widget itself. A scene often has them already.
void make_arrow(Runtime& r, Object* o, const char* property, const char* name, const char* style) {
    auto* arrow = part(r, o, property);
    if (!arrow) {
        arrow = r.vm.new_object(r.vm.linker().find_class("Engine.UIButton"), o, key_name(name));
        own_components(r, arrow);
        r.world.set_object(o, property, arrow);
        set_number(arrow, "PrivateFlags", apt::property(arrow, "PrivateFlags").as<int32_t>(PropKind::Int) | 0x827);
        auto& list = children_of(r, o);
        array_resize(list, list.num + 1, sizeof(Object*));
        static_cast<Object**>(list.data)[list.num - 1] = arrow;
        r.vm.note_lifetime(o);
    }
    // Their pictures come from the two styles of the widget: 0x0126bc70 hands each style on when it is resolved. Here
    // the reference itself is given, once.
    const auto from = apt::property(o, style);
    auto* back = part(r, arrow, "BackgroundImageComponent");
    if (auto* to = back ? place_of<uint8_t>(back, "ImageStyle") : nullptr; to && from.data)
        std::memcpy(to, from.data, size_t(from.property->elem_size));
}
// 0x01273e70
void option_initialize(Runtime& r, Object* o, Object* scene, Object* owner) {
    if (auto* text = part(r, o, "StringRenderComponent"))
        if (auto region = apt::property(text, "ClampRegion"); region.data) {
            region.data += region.property->elem_size;  // [1]: down
            const auto on = region.field("bSubregionEnabled");
            if (on.data && !on.flag()) {
                bool_set(on.property, const_cast<uint8_t*>(on.data), true);
                relayout_text(r, text);
            }
        }
    make_arrow(r, o, "ArrowLeftButton", "DecrementButton", "DecrementStyle");
    make_arrow(r, o, "ArrowRightButton", "IncrementButton", "IncrementStyle");
    if (const auto up = above(r, &WidgetOps::initialize, true)) up(r, o, scene, owner);
    find_choice(r, o);
    arrow_state(r, o, true);
    arrow_state(r, o, false);
}
// 0x0126a7b0, 0x012681c0: an arrow is a square beside the widget
void option_pre_render(Runtime& r, Object* o) {
    const float tall = get_extent(r, o, true, Scale::PixelViewport);
    ArrowDock docks[2][4];
    option_arrows(tall, docks[0], docks[1]);
    for (int side = 0; side < 2; ++side)
        if (auto* arrow = part(r, o, side ? "ArrowRightButton" : "ArrowLeftButton"))
            for (const auto& d : docks[side]) set_dock_parameters(r, arrow, Face(d.face), o, Face(d.target), d.padding);
    if (const auto up = above(r, &WidgetOps::pre_render, true)) up(r, o);
}
// 0x0126a7f0
void option_render(Runtime& r, Object* o, DrawList& out) {
    const float* edges = bounds_of(r, o);
    auto* arrow = part(r, o, "ArrowLeftButton");
    const auto place = option_place(edges, arrow ? get_position(r, arrow, Left, Scale::PixelViewport) : edges[Left]);
    if (auto* back = part(r, o, "BackgroundImageComponent")) draw_image(r, back, place.background, out.alpha, out);
    auto* text = part(r, o, "StringRenderComponent");
    if (!text) return;
    if (auto region = apt::property(text, "ClampRegion"); region.data) {  // 0x00c8ff20
        region.data += region.property->elem_size;
        const auto size = region.field("ClampRegionSize").field("Value");
        const float tall = edges[Bottom] - edges[Top], part = tall > 0.f ? place.height / tall : 0.f;
        if (size.data && size.as<float>(PropKind::Float) != part) {
            std::memcpy(const_cast<uint8_t*>(size.data), &part, sizeof part);
            relayout_text(r, text);
        }
    }
    const size_t first = out.quads.size();
    draw_string(r, text, out.alpha, out);
    for (size_t i = first; i < out.quads.size(); ++i)
        for (float& y : out.quads[i].y) y += place.down;
}

// 0x0126bda0
void option_names(Runtime&, Object*, std::vector<Name>& out) {
    for (const char* name : {"MoveSelectionRight", "MoveSelectionLeft", "Clicked"}) out.push_back(key_name(name));
}
// 0x0126e060
bool option_input(Runtime& r, Object* o, const InputEvent& input) {
    arrow_states(r, o);
    static const Name kClicked = key_name("Clicked"), kLeft = key_name("MoveSelectionLeft"), kRight = key_name("MoveSelectionRight");
    const auto key = input.alias == kLeft      ? OptionKey::Left
                     : input.alias == kRight   ? OptionKey::Right
                     : input.alias == kClicked ? OptionKey::Clicked
                                               : OptionKey::Other;
    const bool left = key == OptionKey::Left, wrap = r.world.get_bool(o, "bWrapOptions");
    const auto more = [&] {
        const int32_t now = current_of(o), count = count_of(r, o);
        return left ? option_has_previous(now, count, wrap) : option_has_next(now, count, wrap);
    };
    auto* info = r.world.world_info();
    const auto step = option_key(key, uint8_t(input.event), has_focus(r, o), info ? r.world.get_float(info, "RealTimeSeconds") : 0.f,
                                 r.world.get_float(o, "PreventChangeSelection"), key > OptionKey::Clicked && more());
    if (step.focus)
        if (const auto& ops = r.ops(o); ops.set_focus) ops.set_focus(r, o, nullptr, 0);
    if (step.move) {
        arrow_state(r, o, !left, r.impl().types.pressed);
        event_call(r, o, left ? "OnMoveSelectionLeft" : "OnMoveSelectionRight", {input.player});
    }
    if (!step.above) return true;
    const auto up = above(r, &WidgetOps::input_key, true);
    return up && up(r, o, input);
}
// 0x0126c130
bool option_gain(Runtime& r, Object* o, Object* sender, int32_t player, bool to_child) {
    const auto up = above(r, &WidgetOps::gain_focus, true);
    const bool done = up && up(r, o, sender, player, to_child);
    arrow_state(r, o, true);
    arrow_state(r, o, false);
    return done;
}
// 0x0126c170
bool option_lose(Runtime& r, Object* o, Object* sender, int32_t player) {
    const auto up = above(r, &WidgetOps::lose_focus, true);
    const bool done = up && up(r, o, sender, player);
    arrow_state(r, o, true);
    arrow_state(r, o, false);
    return done;
}
// 0x01273140
bool option_refresh(Runtime& r, Object* o, int32_t) {
    find_choice(r, o);
    show_choice(r, o);
    arrow_state(r, o, true);
    arrow_state(r, o, false);
    return true;
}
// 0x01270530
bool option_save(Runtime& r, Object* o, int32_t) {
    FieldValue value;
    value.set = true;
    return element_text(r, o, current_of(o), value.text) && r.write(source_of(o), scene_of(r, o), value);
}
void clear_source(Runtime& r, Object* o) { r.unbind(o, "DataSource"); }  // 0x01276730, 0x00c800f0

// ---- the parts that both have: a text of its own beside the pictures ----
Object* own_text(Runtime& r, Object* o) {
    const char* name = apt::find_property(o->cls, "StringRenderComponent") ? "StringRenderComponent" : "CaptionRenderComponent";
    return part(r, o, name);
}
// 0x01268170, 0x00c5c450
void invalidate(Runtime& r, Object* o, Face face) {
    if (const auto up = above(r, &WidgetOps::invalidate_position, false)) up(r, o, face);
    auto* text = own_text(r, o);
    if (text && !(face & 1) && !drawn(r).strings[text].waiting) relayout_text(r, text);
}
// 0x0126a7c0
void formatting(Runtime& r, Object* o) {
    if (auto* text = own_text(r, o)) relayout_text(r, text);
}
// 0x01268140, 0x00c57250
void resolve(Runtime& r, Object* o, Face face) {
    if (const auto up = above(r, &WidgetOps::resolve_face, false)) up(r, o, face);
    if (auto* text = own_text(r, o)) resolve_text(r, text);
}
// 0x01268120
bool docking_node(Runtime& r, Object* o, std::vector<DockingNode>& stack, Face face) {
    if (auto* text = own_text(r, o)) return text_docking(r, text, stack, face);
    const auto up = above(r, &WidgetOps::add_docking_node, false);
    return up && up(r, o, stack, face);
}

// ---- UISlider ----
Range range_of(Object* o) {
    const auto v = apt::property(o, "SliderValue");
    const auto number = [&](const char* name) { return v.field(name).as<float>(PropKind::Float); };
    return {number("CurrentValue"), number("MinValue"), number("MaxValue"), number("NudgeValue"), v.field("bIntRange").flag()};
}
void give_range(Object* o, const Range& range) {
    const auto v = apt::property(o, "SliderValue");
    const std::pair<const char*, float> numbers[] = {{"CurrentValue", range.current}, {"MinValue", range.low},
                                                     {"MaxValue", range.high}, {"NudgeValue", range.nudge}};
    for (const auto& [name, value] : numbers)
        if (const auto to = v.field(name); to.data) std::memcpy(const_cast<uint8_t*>(to.data), &value, sizeof value);
    if (const auto to = v.field("bIntRange"); to.data) bool_set(to.property, const_cast<uint8_t*>(to.data), range.whole);
}
// 0x00c5c3b0
bool slider_value(Object* o, float value, bool part_of_range) {
    Range range = range_of(o);
    const bool moved = slider_set(range, value, part_of_range);
    give_range(o, range);
    return moved;
}
// 0x00c68520, 0x00c5fa50
void slider_changed(Runtime& r, Object* o, int32_t player, int32_t) {
    if (player == -1) player = best_player(r, o);
    delegate_call(r, o, "OnValueChanged", {o, player});
    r.fire(o, "Engine.UIEvent_SliderValueChanged", player, o);
    // Its variable Value, before the operations behind it run.
    const float value = range_value(range_of(o));
    for (auto* event : events_of(r, o, r.vm.linker().find_class("Engine.UIEvent_SliderValueChanged"))) {
        const auto links = apt::property(event, "VariableLinks");
        for (int32_t i = 0; i < links.array().num; ++i) {
            const auto name = links.element(i).field("LinkDesc");
            if (!name.data || !same_text(str_get(*reinterpret_cast<const ScriptArray*>(name.data)), "Value")) continue;
            const auto variables = links.element(i).field("LinkedVariables");
            for (int32_t k = 0; k < variables.array().num; ++k)
                if (auto* one = variables.element(k).object(); one && apt::is_a(one, "SeqVar_Float")) r.world.set_float(one, "FloatValue", value);
        }
    }
}
// 0x00c6dc20. The mouse has DragSlider: not here
void slider_names(Runtime&, Object*, std::vector<Name>& out) {
    for (const char* name : {"Clicked", "IncrementSliderValue", "DecrementSliderValue"}) out.push_back(key_name(name));
}
// 0x00c849e0
bool slider_input(Runtime& r, Object* o, const InputEvent& input) {
    static const Name kUp = key_name("IncrementSliderValue"), kDown = key_name("DecrementSliderValue");
    const bool more = input.alias == kUp;
    if (more || input.alias == kDown) {
        if (input.event != KeyEvent::Pressed && input.event != KeyEvent::Repeat) return true;
        Range range = range_of(o);
        const bool moved = slider_step(range, more);
        give_range(o, range);
        if (!moved) return true;
        if (const auto& ops = r.ops(o); ops.value_changed) ops.value_changed(r, o, input.player, 0);
        r.sound(apt::property(o, more ? "IncrementCue" : "DecrementCue").as<Name>(PropKind::Name), input.player);
        return true;
    }
    const auto up = above(r, &WidgetOps::input_key, false);
    return up && up(r, o, input);
}
// 0x00c5c480
void slider_render(Runtime& r, Object* o, DrawList& out) {
    SliderPlace place;
    std::copy_n(bounds_of(r, o), 4, place.edges);
    place.vertical = r.world.get_byte(o, "SliderOrientation") != 0;
    place.bar = pixels(r, o, "BarSize");
    place.marker_height = pixels(r, o, "MarkerHeight");
    place.marker_width = pixels(r, o, "MarkerWidth");
    ImageBox boxes[3];
    slider_boxes(place, range_of(o), boxes[0], boxes[1], boxes[2]);
    const char* const parts[] = {"BackgroundImageComponent", "SliderBarImageComponent", "MarkerImageComponent"};
    for (int i = 0; i < 3; ++i)
        if (auto* image = part(r, o, parts[i])) draw_image(r, image, boxes[i], out.alpha, out);
    auto* text = part(r, o, "CaptionRenderComponent");
    if (text && r.world.get_bool(o, "bRenderCaption")) draw_string(r, text, out.alpha, out);
}
// 0x00c6da80
bool slider_refresh(Runtime& r, Object* o, int32_t binding) {
    bool handled = false;
    if (delegate_call(r, o, "OnRefreshSubscriberValue", {o, binding}, &handled) && handled) return true;
    if (binding > 99) return false;
    r.bind(o, "DataSource");
    FieldValue value;
    if (!r.read(source_of(o), scene_of(r, o), value)) return false;
    if (value.type == FieldType::RangeProperty &&
        (value.current != 0.f || value.minimum != 0.f || value.maximum != 0.f || value.nudge != 0.f || value.whole_numbers)) {
        give_range(o, {value.current, value.minimum, value.maximum, value.nudge, value.whole_numbers});
        return true;
    }
    if (value.text.empty()) return false;
    slider_value(o, float(std::atof(value.text.c_str())), false);
    return true;
}
// 0x00c688a0
bool slider_save(Runtime& r, Object* o, int32_t) {
    const Range range = range_of(o);
    FieldValue value;
    value.type = FieldType::RangeProperty;
    char text[64];
    if (range.whole) std::snprintf(text, sizeof text, "%d", int(range_value(range)));
    else std::snprintf(text, sizeof text, "%f", double(range_value(range)));
    value.text = text;
    value.current = range.current, value.minimum = range.low, value.maximum = range.high, value.nudge = range.nudge;
    value.whole_numbers = range.whole;
    value.set = true;
    return r.write(source_of(o), scene_of(r, o), value);
}

// ---- the functions of the scripts ----
// 0x0126c1f0
void HasPrevValue(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.finish(f);
    if (out) put_bool(out, option_has_previous(current_of(self), count_of(*running, self), running->world.get_bool(self, "bWrapOptions")));
}
// 0x0126c220
void HasNextValue(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.finish(f);
    if (out) put_bool(out, option_has_next(current_of(self), count_of(*running, self), running->world.get_bool(self, "bWrapOptions")));
}
// 0x0126c260
void SetPrevValue(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    const int32_t to = option_previous(current_of(self), count_of(*running, self), running->world.get_bool(self, "bWrapOptions"));
    if (to >= 0) set_choice(*running, self, to);
}
// 0x0126c2c0
void SetNextValue(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    const int32_t to = option_next(current_of(self), count_of(*running, self), running->world.get_bool(self, "bWrapOptions"));
    if (to >= 0) set_choice(*running, self, to);
}
// 0x0126c110
void UpdateArrowStates(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    arrow_states(*running, self);
}
// 0x01268310
void GetCurrentIndex(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.finish(f);
    if (out) put_int(out, current_of(self));
}
// 0x01273210
void SetCurrentIndex(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const int32_t index = vm.get_int(f);
    vm.finish(f);
    set_choice(*running, self, index);
}
// 0x0126c330: the row in the store, over all of them
int32_t current_value(Runtime& r, Object* o) {
    std::vector<int32_t> rows;
    return rows_of(r, choice_of(r, o), rows) ? option_value(rows, current_of(o)) : -1;
}
// 0x0126c330
void GetCurrentValue(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.finish(f);
    if (out) put_int(out, current_value(*running, self));
}
// 0x0126ab70
void IsCurrentElementEnabled(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.finish(f);
    const auto c = choice_of(*running, self);
    if (out) put_bool(out, !c.store || row_enabled(*running, c, current_value(*running, self)));
}
// 0x00c5c3b0
void SliderSetValue(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    const float value = vm.get_float(f);
    bool part_of_range = vm.get_bool(f);
    if (!vm.last_parm_given()) part_of_range = false;
    vm.finish(f);
    const bool moved = slider_value(self, value, part_of_range);
    if (out) put_bool(out, moved);
}
// 0x00c57100
void SliderGetValue(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    bool part_of_range = vm.get_bool(f);
    if (!vm.last_parm_given()) part_of_range = false;
    vm.finish(f);
    const Range range = range_of(self);
    if (out) put_float(out, slider_get(range, part_of_range));
}

}  // namespace

float extent_pixels(Runtime& r, Object* widget, const apt::Value& extent) {
    const float value = extent.field("Value").as<float>(PropKind::Float);
    const auto unit = extent.field("ScaleType").as<uint8_t>(PropKind::Byte);  // EUIExtentEvalType
    const bool down = extent.field("Orientation").as<uint8_t>(PropKind::Byte) != 0;
    if (!unit) return value;
    if (unit == 4) return value * r.viewport()[down];
    auto* base = unit == 1 ? widget : unit == 2 ? parent_of(r, widget) : scene_of(r, widget);
    return value * get_extent(r, base, down, Scale::PixelViewport);
}

void add_choices(Runtime& r) {
    running = &r;
    WidgetOps option;
    option.initialize = option_initialize;
    option.pre_render = option_pre_render;
    option.render = option_render;
    option.action_names = option_names;
    option.input_key = option_input;
    option.gain_focus = option_gain;
    option.lose_focus = option_lose;
    option.refresh_value = option_refresh;
    option.save_value = option_save;
    option.clear_stores = clear_source;
    option.invalidate_position = invalidate;
    option.refresh_formatting = formatting;
    option.resolve_face = resolve;
    option.add_docking_node = docking_node;
    widget_class(r, "TdGame.UITdOptionButton", option);

    WidgetOps slider;
    slider.render = slider_render;
    slider.action_names = slider_names;
    slider.input_key = slider_input;
    slider.value_changed = slider_changed;
    slider.refresh_value = slider_refresh;
    slider.save_value = slider_save;
    slider.clear_stores = clear_source;
    slider.invalidate_position = invalidate;
    slider.resolve_face = resolve;
    widget_class(r, "Engine.UISlider", slider);

    const struct { const char* path; void (*run)(Vm&, Frame&, Object*, uint8_t*); } natives[] = {
        {"TdGame.UITdOptionButton.HasPrevValue", HasPrevValue},
        {"TdGame.UITdOptionButton.HasNextValue", HasNextValue},
        {"TdGame.UITdOptionButton.SetPrevValue", SetPrevValue},
        {"TdGame.UITdOptionButton.SetNextValue", SetNextValue},
        {"TdGame.UITdOptionButton.UpdateArrowStates", UpdateArrowStates},
        {"TdGame.UITdOptionButton.GetCurrentIndex", GetCurrentIndex},
        {"TdGame.UITdOptionButton.SetCurrentIndex", SetCurrentIndex},
        {"TdGame.UITdOptionButton.GetCurrentValue", GetCurrentValue},
        {"TdGame.UITdOptionButton.IsCurrentElementEnabled", IsCurrentElementEnabled},
        {"Engine.UISlider.SetValue", SliderSetValue},
        {"Engine.UISlider.GetValue", SliderGetValue}};
    for (const auto& native : natives) r.vm.register_native(native.path, native.run);
}

}  // namespace amr::ui
