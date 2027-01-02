// States of the widgets, the focus of the keyboard and pad, and the events that both raise.
#include "core/ui/base.h"

#include <algorithm>
#include <cstring>

namespace amr::ui {
namespace {

constexpr int32_t kPlayers = 4;

struct FocusControl {  // UIScreenObject.PlayerInteractionData
    Object* focused;
    Object* last;
};
struct FocusTargets {  // UIScreenObject.UIFocusPropagationData
    Object* first;
    Object* last;
    Object* next;
    Object* previous;
    uint32_t pending;
};

template<class T>
T* player_entry(Object* o, const char* property, int32_t player) {
    const auto list = apt::property(o, property).array();
    return list.data && player >= 0 && player < list.num ? static_cast<T*>(list.data) + player : nullptr;
}

FocusControl* focus_of(Object* o, int32_t player) { return player_entry<FocusControl>(o, "FocusControls", player); }
FocusTargets* targets_of(Object* o, int32_t player) {
    return player_entry<FocusTargets>(o, "FocusPropagation", player);
}

Object* focused_child(Object* o, int32_t player) {
    const auto* entry = focus_of(o, player);
    return entry ? entry->focused : nullptr;
}

ScriptArray& stack_of(Object* o) {
    return *reinterpret_cast<ScriptArray*>(o->props + apt::find_property(o->cls, "StateStack")->offset);
}
int32_t index_in(const ScriptArray& list, const Object* wanted) {
    for (int32_t i = 0; i < list.num; ++i)
        if (static_cast<Object**>(list.data)[i] == wanted) return i;
    return -1;
}

uint8_t priority_of(Object* state) { return apt::property(state, "StackPriority").as<uint8_t>(PropKind::Byte); }
uint8_t mask_of(Object* state) { return apt::property(state, "PlayerIndexMask").as<uint8_t>(PropKind::Byte); }
bool active_for(Object* state, int32_t player) { return mask_of(state) & (1u << (player & 31)); }
// 0x00c2c5b0: the one of the archetype, else of the class
uint8_t own_priority(Object* state) {
    const auto* model = state->archetype ? state->archetype : state->cls->cdo;
    return model ? apt::property(model, "StackPriority").as<uint8_t>(PropKind::Byte) : priority_of(state);
}

Object* inactive_state(Object* o, const Class* type) {
    const auto list = apt::property(o, "InactiveStates").array();
    for (int32_t i = 0; i < list.num; ++i) {
        auto* state = static_cast<Object**>(list.data)[i];
        if (state && state->is_a(type)) return state;
    }
    return nullptr;
}

bool inherits(const Class* type, const Class* super) {
    for (; type; type = type->super_class())
        if (type == super) return true;
    return false;
}

Object* widget_of_state(Runtime& r, Object* state) {
    for (auto* outer = state->outer; outer; outer = outer->outer)
        if (is_widget(r, outer) || outer->is_a(r.impl().scene_type)) return outer;
    return nullptr;
}

// 0x00c1de60
void tell_state(Runtime& r, Object* o, int32_t player, Object* now, Object* before) {
    delegate_call(r, o, "NotifyActiveStateChanged", {o, player, now, before});
}

// UIState 134: the place in the stack after a change of priority.
void sort_state(Runtime& r, Object* state, int32_t player, bool tell) {
    auto* o = widget_of_state(r, state);
    if (!o) return;
    auto& stack = stack_of(o);
    auto** states = static_cast<Object**>(stack.data);
    int32_t at = index_in(stack, state);
    if (at < 0) return;
    auto* top = states[stack.num - 1];
    const uint8_t mine = priority_of(state);
    for (int32_t i = at + 1; i < stack.num; ++i)
        if (priority_of(states[i]) < mine) {
            std::swap(states[at], states[i]);
            at = i;
        }
    for (int32_t i = at - 1; i >= 0; --i)
        if (mine < priority_of(states[i])) {
            std::swap(states[at], states[i]);
            at = i;
        }
    if (tell && top && top != states[stack.num - 1]) {
        tell_state(r, o, player, state, top);
        if (is_widget(r, o)) restyle(r, o);
    }
}

void set_priority(Runtime& r, Object* state, uint8_t priority, int32_t player, bool tell) {
    r.world.set_byte(state, "StackPriority", priority);
    sort_state(r, state, player, tell);
}

// UIScreenObject.PrivateFlags bit 0x400: the children take the state of the widget too.
void pass_to_children(Runtime& r, Object* o, bool on, int32_t player) {
    if (!is_widget(r, o) || !(uint32_t(apt::property(o, "PrivateFlags").as<int32_t>(PropKind::Int)) & 0x400u)) return;
    for (int32_t i = 0; i < children_of(r, o).num; ++i) {
        auto* child = child_of(r, o, i);
        if (child && r.world.get_bool(child, "bInitialized")) r.ops(child).set_enabled(r, child, on, player);
    }
}

// client 17C, 0x00c1eb70
void set_active_control(Runtime& r, Object* o, Object* control) {
    if (!scene_of(r, o) || !r.client) return;
    r.world.set_object(r.client, "ActiveControl", control);
    if (control) r.sound(r.world.get_name(control, "MouseEnterCue"), 0);
}

// UIState 124
void state_entered(Runtime& r, Object* state, Object* o, int32_t player, bool pushed) {
    const auto& t = r.impl().types;
    if (state->is_a(t.pressed)) r.ops(o).set_focus(r, o, nullptr, player);                         // 0x00c25780
    if (state->is_a(t.active)) set_active_control(r, o, is_widget(r, o) ? o : nullptr);            // 0x00c2e8d0
    if (pushed) {  // 0x00c255d0
        auto& stack = stack_of(o);
        int32_t at = 0;
        while (at < stack.num && priority_of(static_cast<Object**>(stack.data)[at]) <= priority_of(state)) ++at;
        array_resize(stack, stack.num + 1, sizeof(Object*));
        auto** states = static_cast<Object**>(stack.data);
        std::memmove(states + at + 1, states + at, size_t(stack.num - 1 - at) * sizeof(Object*));
        states[at] = state;
    }
    fire(r, o, player, t.enter, state);
    if (!state->is_a(t.focused)) state_keys(r, o, state, player, true);  // the focus does it later, 0x00c256b0
    Class* other = state->is_a(t.enabled) ? t.disabled : state->is_a(t.disabled) ? t.enabled : nullptr;
    if (!other) return;
    if (auto* active = active_state(o, other, player)) r.ops(o).deactivate_state(r, o, active, player);
    pass_to_children(r, o, other == t.disabled, player);  // 0x00c2d300, 0x00c2d3d0
}

// UIState 128
void state_left(Runtime& r, Object* state, Object* o, int32_t player, bool popped) {
    const auto& t = r.impl().types;
    fire(r, o, player, t.leave, state);  // 0x00c21be0
    if (popped) {
        auto& stack = stack_of(o);
        if (const int32_t at = index_in(stack, state); at >= 0) {
            auto** states = static_cast<Object**>(stack.data);
            std::memmove(states + at, states + at + 1, size_t(stack.num - at - 1) * sizeof(Object*));
            array_resize(stack, stack.num - 1, sizeof(Object*));
        }
    }
    state_keys(r, o, state, player, false);
    if (state->is_a(t.focused)) deactivate_class(r, o, t.pressed, player);  // 0x00c2d2b0
    if (state->is_a(t.active) && popped && !active_state(o, t.active, player))
        set_active_control(r, o, nullptr);  // 0x00c2e940
}

// 0x00c2cd80
bool enter_state(Runtime& r, Object* state, Object* o, int32_t player) {
    const auto held = [&] { return stack_of(o); };
    if (index_in(held(), state) >= 0 && active_for(state, player)) {
        set_priority(r, state, own_priority(state), player, false);
        return true;
    }
    for (int32_t i = 0; i < held().num; ++i) {
        bool allowed = false;
        event_call(r, static_cast<Object**>(held().data)[i], "IsStateAllowed", {o, state, player}, &allowed);
        if (!allowed) return false;
    }
    bool ready = false;
    event_call(r, state, "ActivateState", {o, player}, &ready);
    if (!ready) return false;
    const bool pushed = mask_of(state) == 0;
    r.world.set_byte(state, "PlayerIndexMask", uint8_t(mask_of(state) | 1u << (player & 31)));
    auto* before = current_state(o);
    state_entered(r, state, o, player, pushed);
    tell_state(r, o, player, state, before);
    event_call(r, state, "OnActivate", {o, player, pushed});
    return true;
}

// 0x00c2cfd0
bool leave_state(Runtime& r, Object* state, Object* o, int32_t player) {
    if (index_in(stack_of(o), state) < 0) return false;
    bool ready = false;
    event_call(r, state, "DeactivateState", {o, player}, &ready);
    if (!ready) return false;
    r.world.set_byte(state, "PlayerIndexMask", uint8_t(mask_of(state) & ~(1u << (player & 31))));
    auto* before = current_state(o);
    const bool popped = mask_of(state) == 0;
    set_priority(r, state, own_priority(state), player, false);
    state_left(r, state, o, player, popped);
    if (auto* now = current_state(o); now != before) tell_state(r, o, player, now, before);
    event_call(r, state, "OnDeactivate", {o, player, popped});
    return true;
}

// UIState_Active 0x00c2d0e0: a press comes back above, and with a mouse the focus follows.
bool enter_active(Runtime& r, Object* state, Object* o, int32_t player) {
    if (!enter_state(r, state, o, player)) return false;
    if (auto* pressed = active_state(o, r.impl().types.pressed, player)) r.ops(o).activate_state(r, o, pressed, player);
    if (r.interaction && r.world.get_bool(r.interaction, "bFocusOnActive") && r.ops(o).can_accept_focus(r, o, player))
        r.ops(o).set_focus(r, o, nullptr, 0);
    return true;
}

// UIState_Active 0x00c2d170: a button that is held stays pressed below the enabled state.
bool leave_active(Runtime& r, Object* state, Object* o, int32_t player) {
    auto* pressed = active_state(o, r.impl().types.pressed, player);
    auto* scene = scene_of(r, o);
    if (pressed && scene) {
        if (scene_active(r, scene)) {
            const uint8_t enabled = apt::property(r.impl().types.enabled->cdo, "StackPriority").as<uint8_t>(PropKind::Byte);
            set_priority(r, pressed, uint8_t(enabled - 1), player, false);
            set_priority(r, state, uint8_t(enabled - 2), player, true);
            return false;
        }
        r.ops(o).deactivate_state(r, o, pressed, player);
        set_priority(r, pressed, own_priority(pressed), player, false);
        set_priority(r, state, own_priority(state), player, true);
    }
    return leave_state(r, state, o, player);
}

// 0x00c599e0
bool screen_activate(Runtime& r, Object* o, Object* state, int32_t player) {
    if (!state || index_in(apt::property(o, "InactiveStates").array(), state) < 0) return false;
    return state->is_a(r.impl().types.active) ? enter_active(r, state, o, player) : enter_state(r, state, o, player);
}
// 0x00c59cb0
bool screen_deactivate(Runtime& r, Object* o, Object* state, int32_t player) {
    if (!state || index_in(apt::property(o, "InactiveStates").array(), state) < 0) return false;
    return state->is_a(r.impl().types.active) ? leave_active(r, state, o, player) : leave_state(r, state, o, player);
}
template<bool (*Change)(Runtime&, Object*, Object*, int32_t)>
// 0x00c81fa0, 0x00c820f0
bool widget_change(Runtime& r, Object* o, Object* state, int32_t player) {
    const auto top = [&] { const auto& s = stack_of(o); return s.num ? static_cast<Object**>(s.data)[s.num - 1] : nullptr; };
    auto* before = top();
    const bool changed = Change(r, o, state, player);
    if (changed && (!top() || top() != before)) restyle(r, o);
    return changed;
}

// 0x00c59fd0
bool screen_enable(Runtime& r, Object* o, bool on, int32_t player) {
    const auto& t = r.impl().types;
    return activate_class(r, o, on ? t.enabled : t.disabled, player);
}

// ---- focus ----

// 0x00c59300
bool contains(Runtime& r, Object* o, const Object* child) {
    const auto& list = children_of(r, o);
    return child && index_in(list, child) >= 0;
}
// 0x00c5a3a0
bool passes_focus(Runtime& r, Object* o, Object* child) {
    return child && (contains(r, o, child) || child->is_a(r.impl().types.context_menu));
}

// 0x00c5f4b0
bool screen_can_focus(Runtime& r, Object* o, int32_t player) {
    auto& w = r.world;
    if (w.get_bool(o, "bHidden") || !enabled(r, o, player, true) || player >= kPlayers) return false;
    if (!(w.get_byte(o, "PlayerInputMask") & 1u << (player & 31))) return false;
    if (!w.get_bool(o, "bNeverFocus") && inactive_state(o, r.impl().types.focused)) return true;
    for (int32_t i = 0; i < children_of(r, o).num; ++i)
        if (auto* child = child_of(r, o, i); child && r.ops(child).can_accept_focus(r, child, player)) return true;
    return false;
}
// 0x00c5fe00
bool widget_can_focus(Runtime& r, Object* o, int32_t player) {
    if (uint32_t(apt::property(o, "PrivateFlags").as<int32_t>(PropKind::Int)) & 4u) return false;
    return screen_can_focus(r, o, player);
}

// 0x00c74180
bool screen_set_focus(Runtime& r, Object* o, Object* sender, int32_t player) {
    if (r.world.get_bool(o, "bHidden")) return false;
    const auto& ops = r.ops(o);
    if (!sender ? ops.can_accept_focus(r, o, player) : sender == parent_of(r, o)) {
        const auto* entry = focus_of(o, player);
        if (ops.set_focus_to_child(r, o, entry ? entry->last : nullptr, player)) return true;
        return ops.can_accept_focus(r, o, player) && ops.gain_focus(r, o, nullptr, player, false);
    }
    return is_widget(r, sender) && passes_focus(r, o, sender) && ops.gain_focus(r, o, sender, player, true);
}

// 0x00c5a400
bool screen_focus_child(Runtime& r, Object* o, Object* child, int32_t player) {
    if (!child) {
        const auto* targets = targets_of(o, player);
        auto* first = targets ? targets->first : nullptr;
        return passes_focus(r, o, first) && r.ops(first).set_focus(r, first, o, player);
    }
    if (passes_focus(r, o, child) && r.ops(child).set_focus(r, child, o, player)) return true;
    return child == focused_child(o, player);
}

// 0x00c74260
bool screen_kill_focus(Runtime& r, Object* o, Object* sender, int32_t player) {
    const auto& ops = r.ops(o);
    if (!sender ? active_state(o, r.impl().types.focused, player) != nullptr : sender == parent_of(r, o)) {
        if (auto* child = focused_child(o, player)) {
            if (passes_focus(r, o, child)) return r.ops(child).kill_focus(r, child, o, player);
            r.ops(child).kill_focus(r, child, nullptr, player);
        }
        return ops.lose_focus(r, o, nullptr, player);
    }
    return is_widget(r, sender) && passes_focus(r, o, sender) && ops.lose_focus(r, o, sender, player);
}

// 0x00c219e0
void put_focus(Object* o, Object* child, int32_t player) {
    if (auto* entry = focus_of(o, player)) {
        entry->focused = child;
        if (child) entry->last = child;
    }
}

// 0x00c5f100
bool screen_gain_focus(Runtime& r, Object* o, Object* child, int32_t player, bool) {
    const auto& t = r.impl().types;
    if (r.world.get_bool(o, "bNeverFocus")) return false;
    bool lost = true;
    auto* parent = parent_of(r, o);
    auto* targets = targets_of(o, player);
    if (!parent || (active_state(o, t.focused, player) && focused_child(parent, player) == o)) {
        auto* scene = scene_of(r, o);
        if (!scene) scene = o;
        if (targets) targets->pending = (targets->pending & ~1u) | (active_state(o, t.focused, player) ? 1u : 0u);
        if (auto* old = focused_child(scene, player)) {
            if (auto* deep = focused_control(old, true, player)) old = deep;
            lost = r.ops(old).kill_focus(r, old, nullptr, player);
        }
    }
    bool gained = false;
    const auto finish = [&] {
        if (targets) targets->pending &= ~1u;
        if (gained && !child) r.sound(r.world.get_name(o, "FocusedCue"), player);
        return gained;
    };
    const bool focused = active_state(o, t.focused, player) != nullptr;
    if (!lost) {
        if (!focused || !child) return finish();
        auto* now = focused_child(o, player);
        if (now && player != 0)
            if (auto* deep = focused_control(now, true, player)) now = deep;
        if (now == child) return finish();
    } else {
        Object* entered = nullptr;
        if (!focused && (!child || inactive_state(o, t.focused)) && !activate_class(r, o, t.focused, player, &entered))
            return finish();
        gained = true;
        if (parent) r.ops(parent).set_focus(r, parent, o, player);
        if (entered) state_keys(r, o, entered, player, true);
    }
    put_focus(o, child, player);
    return finish();
}

// 0x00c5f3a0
bool screen_lose_focus(Runtime& r, Object* o, Object* child, int32_t player) {
    const auto& t = r.impl().types;
    if (const auto* targets = targets_of(o, player); targets && targets->pending & 1u) return false;
    if ((!child || inactive_state(o, t.focused)) && !deactivate_class(r, o, t.focused, player)) return false;
    put_focus(o, nullptr, player);
    if (auto* parent = parent_of(r, o)) r.ops(parent).kill_focus(r, parent, o, player);
    return true;
}

}  // namespace

// 0x00c59870
Object* active_state(Object* o, const Class* type, int32_t player) {
    const auto& stack = stack_of(o);
    for (int32_t i = 0; i < stack.num; ++i) {
        auto* state = static_cast<Object**>(stack.data)[i];
        if (state && (!type || state->is_a(type)) && active_for(state, player)) return state;
    }
    return nullptr;
}

// 0x00c59810
Object* current_state(Object* o, int32_t player) {
    const auto& stack = stack_of(o);
    for (int32_t i = stack.num - 1; i >= 0; --i) {
        auto* state = static_cast<Object**>(stack.data)[i];
        if (state && (player == -1 || active_for(state, player))) return state;
    }
    return nullptr;
}

// 0x00c59a40
bool activate_class(Runtime& r, Object* o, const Class* type, int32_t player, Object** which) {
    if (!type) return false;
    for (int32_t i = 0; i < apt::property(o, "InactiveStates").array().num; ++i) {
        auto* state = static_cast<Object**>(apt::property(o, "InactiveStates").array().data)[i];
        if (!state || !state->is_a(type) || !r.ops(o).activate_state(r, o, state, player)) continue;
        if (which) *which = state;
        return true;
    }
    return false;
}

// 0x00c59d10
bool deactivate_class(Runtime& r, Object* o, const Class* type, int32_t player, Object** which) {
    if (!type) return false;
    for (int32_t i = stack_of(o).num - 1; i >= 0; --i) {
        if (i >= stack_of(o).num) continue;
        auto* state = static_cast<Object**>(stack_of(o).data)[i];
        if (!state->is_a(type) || !r.ops(o).deactivate_state(r, o, state, player)) continue;
        if (which) *which = state;
        return true;
    }
    return false;
}

// 0x00c5a050
bool enabled(Runtime& r, Object* o, int32_t player, bool owners) {
    const auto* type = r.impl().types.enabled;
    if (!active_state(o, type, player)) return false;
    if (owners)
        for (auto* parent = parent_of(r, o); parent; parent = parent_of(r, parent))
            if (!active_state(parent, type, player)) return false;
    return true;
}

// 0x00c5a2d0
Object* focused_control(Object* o, bool deep, int32_t player) {
    auto* child = focused_child(o, player);
    if (child && deep)
        if (auto* below = focused_control(child, true, player)) return below;
    return child;
}

// 0x00c5a320, of this widget alone
Object* last_focused(Object* o, int32_t player) {
    const auto* entry = focus_of(o, player);
    return entry ? entry->last : nullptr;
}

// 0x00c62b20 and 0x00c78140: one object for each default state. Then 0x00c5ed10 makes it.
void make_states(Runtime& r, Object* o) {
    const auto& t = r.impl().types;
    const uint32_t flags = is_widget(r, o) ? uint32_t(apt::property(o, "PrivateFlags").as<int32_t>(PropKind::Int)) : 0;
    const bool focus = !is_widget(r, o) || (!r.world.get_bool(o, "bNeverFocus") && !(flags & 4u)) || flags & 0x800u;
    for (int32_t i = 0; i < apt::property(o, "DefaultStates").array().num; ++i) {
        auto* type = static_cast<Class**>(apt::property(o, "DefaultStates").array().data)[i];
        if (!type || (!focus && inherits(type, t.focused)) || inactive_state(o, type)) continue;
        auto* state = r.vm.new_object(type, o, type->name);
        auto* property = apt::find_property(o->cls, "InactiveStates");
        auto& list = *reinterpret_cast<ScriptArray*>(o->props + property->offset);
        array_resize(list, list.num + 1, sizeof(Object*));
        static_cast<Object**>(list.data)[list.num - 1] = state;
    }
}

// 0x00c5eda0
void enter_first_state(Runtime& r, Object* o, int32_t player) {
    const auto& t = r.impl().types;
    auto* first = static_cast<Class*>(apt::property(o, "InitialState").object());
    if (!first || active_state(o, first, player)) return;
    if (first != t.enabled && first != t.disabled && !activate_class(r, o, t.enabled, player)) return;
    activate_class(r, o, first, player);
}

void add_states(Runtime& r) {
    WidgetOps screen;
    screen.set_enabled = screen_enable;
    screen.activate_state = screen_activate;
    screen.deactivate_state = screen_deactivate;
    screen.can_accept_focus = screen_can_focus;
    screen.set_focus = screen_set_focus;
    screen.set_focus_to_child = screen_focus_child;
    screen.kill_focus = screen_kill_focus;
    screen.gain_focus = screen_gain_focus;
    screen.lose_focus = screen_lose_focus;
    widget_class(r, "Engine.UIScreenObject", screen);
    WidgetOps widget;
    widget.activate_state = widget_change<screen_activate>;
    widget.deactivate_state = widget_change<screen_deactivate>;
    widget.can_accept_focus = widget_can_focus;
    widget_class(r, "Engine.UIObject", widget);
}

}  // namespace amr::ui
