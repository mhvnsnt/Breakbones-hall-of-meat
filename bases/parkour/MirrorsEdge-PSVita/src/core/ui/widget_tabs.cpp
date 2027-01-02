// The tabs of the pages Bonus and Objectives. The scripts choose the page; here is what they ask of the engine: the
// places of the buttons, the look they take from their control, and the way of the focus.
//
// Every TdUITabControl turns bAllowPagePreviews off when it starts, and every one in the packages has TabSizeMode
// Fill: buttons as wide as their text never happen and are not written. A targeted tab without its page is there, as
// the bench gives it to the PC functions too.
#include <cstring>
#include <tuple>

#include "core/ui/data.h"
#include "core/ui/widget_objects.h"

namespace amr::ui {
namespace {

Runtime* running = nullptr;

constexpr uint8_t kFill = 1;  // EUITabAutosizeType

// What UIObject, the super class of the tab control and of the page, does for this step.
template <class F>
F above(Runtime& r, F WidgetOps::*step) {
    const auto& tables = r.impl().widget_tables;
    for (const char* path : {"Engine.UIObject", "Engine.UIScreenObject"})
        if (const auto it = tables.find(path); it != tables.end() && it->second.*step) return it->second.*step;
    return nullptr;
}

int32_t page_count(Object* o) { return apt::property(o, "Pages").array().num; }
Object* page_at(Object* o, int32_t i) {
    const auto pages = apt::property(o, "Pages").array();
    return i >= 0 && i < pages.num ? static_cast<Object**>(pages.data)[i] : nullptr;
}
Object* button_of(Runtime& r, Object* page) { return page ? r.world.get_object(page, "TabButton") : nullptr; }
bool is_control(const Object* o) { return apt::is_a(o, "UITabControl"); }
Object* linked(const Object* o, const char* name) { return apt::property(o, name).object(); }
bool previews(Runtime& r, Object* o) { return r.world.get_bool(o, "bAllowPagePreviews"); }
uint8_t dock_face(Runtime& r, Object* o) { return r.world.get_byte(o, "TabDockFace"); }
bool fills(Runtime& r, Object* o) { return r.world.get_byte(o, "TabSizeMode") == kFill && dock_face(r, o) < FaceCount; }

uint32_t bits(float v) {
    uint32_t n;
    std::memcpy(&n, &v, sizeof n);
    return n;
}
// These two are told to a bench first.
void dock(Runtime& r, Object* o, Face face, Object* target, Face target_face, float padding) {
    if (!o || !target) return;
    if (r.impl().probe && told(r, o, "dock " + std::to_string(face) + " " + names().str(target->name) + " " + std::to_string(target_face) +
                                         " " + std::to_string(bits(padding)))) return;
    dock_to(r, o, face, target, target_face, padding);
}
void move(Runtime& r, Object* o, float value, Face face, Scale scale) {
    if (r.impl().probe && told(r, o, "move " + std::to_string(face) + " " + std::to_string(bits(value)) + " " + std::to_string(int(scale)))) return;
    change_face(r, o, value, face, scale);
}

Class* targeted_state(Runtime& r) { return r.vm.linker().find_class("Engine.UIState_TargetedTab"); }
// 0x00e99da0
Object* targeted_tab(Runtime& r, Object* o, int32_t player) {
    const auto* targeted = targeted_state(r);
    for (int32_t i = 0; i < page_count(o); ++i)
        if (auto* button = button_of(r, page_at(o, i)); button && active_state(button, targeted, player)) return button;
    return nullptr;
}

// 0x00e987b0
void ask_layout(Runtime& r, Object* o) {
    r.world.set_bool(o, "bUpdateLayout", true);
    r.request(o, Runtime::Docking | Runtime::Positions);
}

// 0x00e99bd0: the buttons in a row along one side of the control, each page under its button.
void dock_pages(Runtime& r, Object* o) {
    if (dock_face(r, o) >= FaceCount) return;
    const Face side = Face(dock_face(r, o)), far = opposite(side);
    auto beside = apt::property(o, "TabButtonPadding");  // one along the row and one across
    beside.data += beside.property->elem_size;
    float size = extent_pixels(r, o, apt::property(o, "TabButtonSize")), padding = extent_pixels(r, o, beside);
    const Face first = side == Top || side == Bottom ? Left : Top;
    if (side == Bottom) size *= -1.f, padding *= -1.f;
    const float depth = padding + size;
    Object* before = o;
    Face before_face = first;
    for (int32_t i = 0; i < page_count(o); ++i) {
        auto* page = page_at(o, i);
        auto* button = button_of(r, page);
        dock(r, button, side, o, side, 0.f);
        dock(r, button, far, o, side, depth);
        dock(r, button, first, before, before_face, 0.f);
        before = button, before_face = opposite(first);
        dock(r, page, side, button, far, 0.f);
        for (int face = Left; face < FaceCount; ++face)
            if (face != side) dock(r, page, Face(face), o, Face(face), 0.f);
    }
}
// 0x00e99a60
void lay_out(Runtime& r, Object* o) {
    dock_pages(r, o);
    if (r.world.get_byte(o, "TabSizeMode") != kFill) return;
    for (int32_t i = 0; i < page_count(o); ++i)
        if (auto* button = button_of(r, page_at(o, i)))
            if (auto* text = r.world.get_object(button, "StringRenderComponent"); text && !told(r, text, "EnableAutoSizing 0 0")) event_call(r, text, "EnableAutoSizing", {int32_t(0), false});
}
// 0x00e987f0
void before_docking(Runtime& r, Object* o) {
    if (!r.world.get_bool(o, "bUpdateLayout")) return;
    r.world.set_bool(o, "bUpdateLayout", false);
    lay_out(r, o);
}
// 0x00e98830
void resolution_changed(Runtime& r, Object* o, const float* before, const float* now) {
    ask_layout(r, o);
    if (const auto up = above(r, &WidgetOps::resolution_changed)) up(r, o, before, now);
}

// 0x00e9bb00: the buttons need their own sides before the control gives them their width.
bool docking_node(Runtime& r, Object* o, std::vector<DockingNode>& stack, Face face) {
    if (fills(r, o) && face == (dock_face(r, o) & 1 ? Right : Bottom)) {
        bool there = false;
        for (const auto& node : stack) there = there || (node.widget == o && node.face == face);
        for (int32_t i = 0; !there && i < page_count(o); ++i)
            if (auto* button = button_of(r, page_at(o, i)))
                for (int side = Left; side < FaceCount; ++side) r.ops(button).add_docking_node(r, button, stack, Face(side));
    }
    const auto up = above(r, &WidgetOps::add_docking_node);
    return !up || up(r, o, stack, face);
}
// 0x00e99e30: with both ends of the control known, the buttons share its width.
void resolve_face(Runtime& r, Object* o, Face face) {
    if (const auto up = above(r, &WidgetOps::resolve_face)) up(r, o, face);
    const int32_t count = page_count(o);
    if (count <= 0 || !fills(r, o)) return;
    const bool vertical = !(dock_face(r, o) & 1);
    const Face first = vertical ? Top : Left, last = vertical ? Bottom : Right;
    if ((face != first && face != last) || !faces_resolved(r, o, first) || !faces_resolved(r, o, last)) return;
    const float width = float(double(get_extent(r, o, vertical, Scale::PixelViewport)) / count);
    float at = get_position(r, o, first, Scale::PixelViewport);
    for (int32_t i = 0; i < count; ++i) {
        auto* button = button_of(r, page_at(o, i));
        if (!button) continue;
        move(r, button, at, first, Scale::PixelViewport);
        move(r, button, width, last, Scale::PixelOwner);
        auto* bounds = bounds_of(r, button);
        bounds[first] = at;
        at += width;
        bounds[last] = at;
    }
}

// 0x00e9aec0 and 0x00e9dbc0: the control has the styles of its buttons. The parts of a button say by their
// StyleResolverTag which of the two they wear.
void style_buttons(Runtime& r, Object* o) {
    for (int32_t i = 0; i < page_count(o); ++i) {
        auto* button = button_of(r, page_at(o, i));
        if (!button) continue;
        for (const auto& [part, own, given] : {std::tuple{"BackgroundImageComponent", "ImageStyle", "TabButtonBackgroundStyle"},
                                               std::tuple{"StringRenderComponent", "StringStyle", "TabButtonCaptionStyle"}}) {
            auto* component = r.world.get_object(button, part);
            const auto from = apt::property(o, given).field("AssignedStyleID");
            if (!component || !from.data || !same_text(names().str(r.world.get_name(component, "StyleResolverTag")), given)) continue;
            const auto to = apt::property(component, own).field("AssignedStyleID");
            static const uint8_t kNone[16] = {};
            if (!to.data || !std::memcmp(from.data, kNone, 16) || !std::memcmp(from.data, to.data, 16)) continue;
            std::memcpy(const_cast<uint8_t*>(to.data), from.data, 16);
            const auto resolved = apt::property(component, own).field("ResolvedStyle");
            if (resolved.data) std::memset(const_cast<uint8_t*>(resolved.data), 0, sizeof(Object*));
            r.request(button, Runtime::Formatting);
        }
    }
}
// 0x00e99fa0
void control_initialize(Runtime& r, Object* o, Object* scene, Object* owner) {
    style_buttons(r, o);
    if (const auto up = above(r, &WidgetOps::initialize)) up(r, o, scene, owner);
}
void control_style(Runtime& r, Object* o, Object*, bool) { style_buttons(r, o); }

// ---- the focus ----

// 0x00e98290
void show_page(Runtime& r, Object* o, Object* button, int32_t player) {
    r.ops(o).gain_focus(r, o, nullptr, player, false);
    event_call(r, o, "ActivatePage", {linked(button, "TabPage"), player, false});
}
// 148, 14C: 0x00e9a0c0, 0x00e9a170
bool control_focus_first(Runtime& r, Object* o, Object* sender, int32_t player, bool first) {
    auto* tab = targeted_tab(r, o, player);
    if (!previews(r, o) || !tab) {
        if (auto* page = linked(o, "ActivePage")) return focus_first(r, page, nullptr, player, first);
        const auto up = above(r, &WidgetOps::focus_first);
        return up && up(r, o, sender, player, first);
    }
    if (tab != last_focused(o, player)) return show_page(r, o, tab, player), true;
    deactivate_class(r, tab, targeted_state(r), player);
    return focus_first(r, tab, o, player, first);
}
// A key of one of the tabs: the control answers in its place, or the tab only becomes the one that is aimed at.
bool from_tab(Runtime& r, Object* o, Object*& sender, int32_t player) {
    if (!apt::is_a(sender, "UITabButton") || parent_of(r, sender) != o) return false;
    if (!previews(r, o)) return sender = o, false;
    r.ops(o).gain_focus(r, o, nullptr, player, false);
    activate_class(r, sender, targeted_state(r), player);
    return true;
}
// 150, 154: 0x00e9a220, 0x00e9a2b0
bool control_next(Runtime& r, Object* o, Object* sender, int32_t player, bool forward) {
    if (from_tab(r, o, sender, player)) return true;
    const auto up = above(r, &WidgetOps::next_control);
    return up && up(r, o, sender, player, forward);
}
// 158, 0x00e9a340
bool control_navigate(Runtime& r, Object* o, Object* sender, Face face, int32_t player) {
    if (from_tab(r, o, sender, player)) return true;
    const auto up = above(r, &WidgetOps::navigate);
    return up && up(r, o, sender, face, player);
}
// 160, 0x00e9a000
bool control_set_focus(Runtime& r, Object* o, Object* sender, int32_t player) {
    auto* tab = targeted_tab(r, o, player);
    if (previews(r, o) && tab && !r.world.get_bool(o, "bHidden") && r.ops(o).can_accept_focus(r, o, player) &&
        (!sender || sender == parent_of(r, o))) {
        if (tab == last_focused(o, player)) return focus_first(r, tab, o, player, true);
        return show_page(r, o, tab, player), true;
    }
    const auto up = above(r, &WidgetOps::set_focus);
    return up && up(r, o, sender, player);
}

// ---- the keys ----

// 1B0, 0x00e9bc50
void control_names(Runtime& r, Object* o, std::vector<Name>& out) {
    if (const auto up = above(r, &WidgetOps::action_names)) up(r, o, out);
    for (const char* name : {"NextPage", "PreviousPage"}) out.push_back(names().make(name));
}
// 200, 0x00e98870
bool control_key(Runtime& r, Object* o, const InputEvent& event) {
    const auto& alias = names().str(event.alias);
    if (alias != "NextPage" && alias != "PreviousPage") {
        const auto up = above(r, &WidgetOps::input_key);
        return up && up(r, o, event);
    }
    if (event.event == KeyEvent::Pressed || event.event == KeyEvent::Repeat)
        event_call(r, o, alias == "NextPage" ? "ActivateNextPage" : "ActivatePreviousPage", {event.player, true, true});
    return true;
}
// 0x012687e0: the tabs of the game itself
bool plain_button_input(Runtime& r, Object* o, const InputEvent& input) {
    const auto& tables = r.impl().widget_tables;
    const auto up = tables.find("Engine.UIButton");
    return up != tables.end() && up->second.input_key && up->second.input_key(r, o, input);
}
// 0x00e9dcd0: only the control opens a page
bool button_input(Runtime& r, Object* o, const InputEvent& input) {
    if (auto* control = parent_of(r, o); is_control(control) && !previews(r, control) && names().str(input.alias) == "Clicked") return false;
    return plain_button_input(r, o, input);
}

// delegates of a saved page that point at it, 0x00e9b000
void leave_page(Runtime& r, Object* o, Object* page) {
    for (int32_t i = 0; i < children_of(r, o).num; ++i) {
        auto* child = child_of(r, o, i);
        if (!child) continue;
        if (const auto field = apt::property(child, "__NotifyPositionChanged__Delegate"); field.data) {
            auto& bound = *reinterpret_cast<ScriptDelegate*>(const_cast<uint8_t*>(field.data));
            if (!bound.function.none() && bound.object == page && names().str(bound.function) == "OnChildRepositioned") bound = {};
        }
        leave_page(r, child, page);
    }
}
// 0x00e9b000
void page_initialize(Runtime& r, Object* o, Object* scene, Object* owner) {
    if (apt::is_a(owner, "UITabButton")) r.world.set_object(o, "TabButton", owner);
    leave_page(r, o, o);
    if (const auto up = above(r, &WidgetOps::initialize)) up(r, o, scene, owner);
}

// ---- natives ----
// 0x00ae6ca0
void RequestLayoutUpdate(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    ask_layout(*running, self);
}
// 0x00e987d0
void GetPageCount(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.finish(f);
    if (out) put_int(out, page_count(self));
}
// 0x00e99d80
void GetPageAtIndex(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    const int32_t i = vm.get_int(f);
    vm.finish(f);
    if (out) put_object(out, page_at(self, i));
}
// 0x00e99da0
void FindTargetedTab(Vm& vm, Frame& f, Object* self, uint8_t* out) {  
    const int32_t player = vm.get_int(f);
    vm.finish(f);
    if (out) put_object(out, targeted_tab(*running, self, player));
}
// 0x00e98990
void CanActivateButton(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    const int32_t player = vm.get_int(f);
    vm.finish(f);
    bool yes = enabled(*running, self, player, true) && running->world.get_object(self, "TabPage");
    if (bool allowed = true; yes && delegate_call(*running, self, "IsActivationAllowed", {self, player}, &allowed)) yes = allowed;
    if (out) put_bool(out, yes);
}
// 0x00e98a40
void IsTargeted(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    int32_t player = vm.get_int(f);
    if (!vm.last_parm_given()) player = best_player(*running, self);
    int32_t spare = 0;
    auto* index = reinterpret_cast<int32_t*>(vm.get_ref(f, reinterpret_cast<uint8_t*>(&spare)));
    vm.finish(f);
    auto* state = active_state(self, running->vm.linker().find_class("Engine.UIState_TargetedTab"), player);
    const auto stack = apt::property(self, "StateStack").array();
    for (int32_t i = 0; state && index && i < stack.num; ++i)
        if (static_cast<Object**>(stack.data)[i] == state) *index = i;
    if (out) put_bool(out, state != nullptr);
}
// 0x00e9dd20
void GetOwnerTabControl(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.finish(f);
    auto& r = *running;
    auto* button = r.world.get_object(self, "TabButton");
    Object* found = nullptr;
    const auto owner_of = [&](Object* o) { return r.world.get_object(o, "Owner"); };  // 174
    for (auto* o = owner_of(self); o && !found; o = owner_of(o)) found = is_control(o) ? o : nullptr;
    if (button && button != owner_of(self))
        for (auto* o = owner_of(button); o && !found; o = owner_of(o)) found = is_control(o) ? o : nullptr;
    for (auto* o = self->outer; o && !found; o = o->outer) found = is_control(o) ? o : nullptr;
    if (out) put_object(out, found);
}

}  // namespace

void add_tabs(Runtime& r) {
    running = &r;
    WidgetOps control;
    control.initialize = control_initialize;
    control.resolution_changed = resolution_changed;
    control.style_resolved = control_style;
    control.add_docking_node = docking_node;
    control.resolve_face = resolve_face;
    control.before_docking = before_docking;
    control.focus_first = control_focus_first;
    control.next_control = control_next;
    control.navigate = control_navigate;
    control.set_focus = control_set_focus;
    control.input_key = control_key;
    control.action_names = control_names;
    widget_class(r, "Engine.UITabControl", control);
    WidgetOps button;
    button.input_key = button_input;
    widget_class(r, "Engine.UITabButton", button);
    WidgetOps own_button;
    own_button.input_key = plain_button_input;
    widget_class(r, "TdGame.TdUITabButton", own_button);
    WidgetOps page;
    page.initialize = page_initialize;
    widget_class(r, "Engine.UITabPage", page);
    r.vm.register_native("Engine.UITabControl.RequestLayoutUpdate", RequestLayoutUpdate);
    r.vm.register_native("Engine.UITabControl.GetPageCount", GetPageCount);
    r.vm.register_native("Engine.UITabControl.GetPageAtIndex", GetPageAtIndex);
    r.vm.register_native("Engine.UITabControl.FindTargetedTab", FindTargetedTab);
    r.vm.register_native("Engine.UITabButton.CanActivateButton", CanActivateButton);
    r.vm.register_native("Engine.UITabButton.IsTargeted", IsTargeted);
    r.vm.register_native("Engine.UITabPage.GetOwnerTabControl", GetOwnerTabControl);
}

}  // namespace amr::ui
