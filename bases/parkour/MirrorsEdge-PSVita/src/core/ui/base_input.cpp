// A key or a stick goes to the scenes, and there to the widgets whose present states understand it. What a key means
// for a class of widgets in a state is in the player's configuration: WidgetInputAliases of Engine.UIInputConfiguration.
#include "core/ui/base.h"

#include <algorithm>
#include <cmath>

namespace amr::ui {
namespace {

constexpr int32_t kPlayers = 4;

struct Meaning {  // UIRoot.UIInputAliasValue
    uint8_t modifiers;
    Name alias;
};
struct Alias {  // UIRoot.UIInputActionAlias
    Name name;
    std::vector<Name> keys;
};
struct StateKeys {  // UIRoot.UIInputAliasClassMap, its two tables for one state
    std::vector<Alias> aliases;
    std::unordered_map<int64_t, std::vector<Meaning>> meanings;  // of a key, the newest last
};
using ClassKeys = std::unordered_map<const Class*, StateKeys>;

int64_t id_of(Name name) { return int64_t(name.index) << 32 | uint32_t(name.number); }

struct Action {  // UIRoot.InputKeyAction, in the ActionMap of a UIEvent_ProcessInput
    Object* state;
    Name key;
    uint8_t event;
    std::vector<Object*> operations;
};
struct Subscription {  // UIRoot.InputEventSubscription
    std::vector<Object*> widgets[kPlayers];
};

}  // namespace

struct Input {
    bool built = false;
    std::unordered_map<const Class*, ClassKeys> classes;
    std::unordered_map<const Object*, std::vector<Action>> actions;                          // of a widget
    std::unordered_map<const Object*, std::unordered_map<int64_t, Subscription>> subscribed;  // of a scene
    std::vector<Name> held;  // InitialPressedKeys: down since before the menu, so not for it
    bool processing = false;
    Name stick;              // UIAxisEmulationData
    double next_repeat = 0.0;
    double now = 0.0;
};

namespace {

Input& input_of(Runtime& r) {
    if (!r.impl().input) r.impl().input = std::make_shared<Input>();
    return *r.impl().input;
}

Object* defaults(Runtime& r) {
    auto* type = r.vm.linker().find_class("Engine.UIInputConfiguration");
    return type ? type->cdo : nullptr;
}
const Class* class_named(Runtime& r, const apt::Value& text) {
    if (!text.data || text.property->pk != PropKind::Str) return nullptr;
    const auto name = str_get(*reinterpret_cast<const ScriptArray*>(text.data));
    return name.empty() ? nullptr : r.vm.linker().find_class(name);
}

// 0x00c2f320, 0x00c369f0 and 0x00c2ecd0: a class has the keys of the classes above it, and its own win.
void build(Runtime& r, Input& input) {
    input.built = true;
    auto* config = defaults(r);
    if (!config) return;
    const auto list = apt::property(config, "WidgetInputAliases");
    std::unordered_map<const Class*, apt::Value> own;
    for (int32_t i = 0; i < list.array().num; ++i)
        if (const auto* type = class_named(r, list.element(i).field("WidgetClassName"))) own[type] = list.element(i);
    for (const auto& row : own) {
        auto& keys = input.classes[row.first];
        std::vector<const Class*> line;
        for (const auto* type = row.first; type; type = type->super_class()) line.push_back(type);
        for (auto type = line.rbegin(); type != line.rend(); ++type) {
            const auto found = own.find(*type);
            if (found == own.end()) continue;
            const auto states = found->second.field("WidgetStates");
            for (int32_t i = 0; i < states.array().num; ++i) {
                const auto* state = class_named(r, states.element(i).field("StateClassName"));
                if (!state) continue;
                auto& to = keys[state];
                const auto aliases = states.element(i).field("StateInputAliases");
                for (int32_t k = 0; k < aliases.array().num; ++k) {
                    Alias alias{aliases.element(k).field("InputAliasName").as<Name>(PropKind::Name), {}};
                    const auto linked = aliases.element(k).field("LinkedInputKeys");
                    for (int32_t n = 0; n < linked.array().num; ++n) {
                        const auto key = linked.element(n).field("InputKeyName").as<Name>(PropKind::Name);
                        const auto modifiers = linked.element(n).field("ModifierKeyFlags").as<uint8_t>(PropKind::Byte);
                        auto& meanings = to.meanings[id_of(key)];
                        meanings.erase(std::remove_if(meanings.begin(), meanings.end(),
                                                      [&](const Meaning& m) { return m.modifiers == modifiers; }),
                                       meanings.end());
                        meanings.push_back({modifiers, alias.name});
                        alias.keys.push_back(key);
                    }
                    to.aliases.push_back(std::move(alias));
                }
            }
        }
    }
}

const StateKeys* keys_of(Runtime& r, const Object* o, const Class* state) {
    auto& input = input_of(r);
    if (!input.built) build(r, input);
    const auto type = input.classes.find(o->cls);
    if (type == input.classes.end()) return nullptr;
    const auto found = type->second.find(state);
    return found == type->second.end() ? nullptr : &found->second;
}

// 0x00c1fec0: the low bits ask for Alt, Ctrl and Shift, the next ones refuse them.
bool fits(uint8_t mask, uint32_t pressed) {
    for (uint32_t bit = 1; bit < 8; bit <<= 1)
        if (pressed & bit ? mask & bit << 3 : mask & bit) return false;
    return true;
}

// 0x00c79da0
Name meaning(Runtime& r, Object* o, const InputEvent& event) {
    const auto stack = apt::property(o, "StateStack").array();
    for (int32_t i = stack.num - 1; i >= 0; --i) {
        const auto* keys = keys_of(r, o, static_cast<Object**>(stack.data)[i]->cls);
        if (!keys) continue;
        const auto found = keys->meanings.find(id_of(event.key));
        if (found == keys->meanings.end()) continue;
        for (auto m = found->second.rbegin(); m != found->second.rend(); ++m)
            if (fits(m->modifiers, event.modifiers)) return m->alias;
    }
    return {};
}

bool accepts(Runtime& r, Object* scene, int32_t player) {
    return player >= 0 && player < kPlayers && r.world.get_byte(scene, "PlayerInputMask") >> player & 1;
}

// UIScene 0x00c7d130
void subscribe(Runtime& r, Object* scene, Name key, Object* widget, int32_t player) {
    auto& entry = input_of(r).subscribed[scene][id_of(key)];
    if (!accepts(r, scene, player)) return;
    auto& list = entry.widgets[player];
    if (std::find(list.begin(), list.end(), widget) == list.end()) list.insert(list.begin(), widget);
}
// UIScene 0x00c6ca30
void unsubscribe(Runtime& r, Object* scene, Name key, Object* widget, int32_t player) {
    auto& keys = input_of(r).subscribed[scene];
    const auto entry = keys.find(id_of(key));
    if (entry == keys.end() || !accepts(r, scene, player)) return;
    auto& list = entry->second.widgets[player];
    if (const auto at = std::find(list.begin(), list.end(), widget); at != list.end()) list.erase(at);
}

bool disabled(const Object* provider, Name alias) {
    const auto list = apt::property(provider, "DisabledEventAliases").array();
    const auto* names = static_cast<const Name*>(list.data);
    return std::find(names, names + list.num, alias) != names + list.num;
}

// UIScreenObject 1FC, 0x00c7cdc0: the operations that a state of the widget ties to a key.
bool run_actions(Runtime& r, Object* o, const InputEvent& event) {
    const auto found = input_of(r).actions.find(o);
    if (found == input_of(r).actions.end()) return false;
    const auto actions = found->second;
    bool used = false;
    for (auto action = actions.rbegin(); action != actions.rend(); ++action) {
        if (action->key != event.key || action->event != uint8_t(event.event)) continue;
        if (action->operations.empty()) return true;
        for (auto* op : action->operations) {
            if (!op) {
                used = true;
                continue;
            }
            set_number(op, "PlayerIndex", event.player);
            used = queue_operation(r, op);
        }
    }
    return used;
}

// 0x00c7cc60
bool offer(Runtime& r, Object* o, const InputEvent& event) {
    bool used = false;
    if (delegate_call(r, o, "OnRawInputKey", {event}, &used) && used) return true;
    if (run_actions(r, o, event)) return true;
    InputEvent known = event;
    known.alias = meaning(r, o, event);
    if (known.alias.none()) return false;
    const bool axis = event.event == KeyEvent::Axis;
    if (delegate_call(r, o, axis ? "OnProcessInputAxis" : "OnProcessInputKey", {known}, &used) && used) return true;
    const auto& ops = r.ops(o);
    const auto handler = axis ? ops.input_axis : ops.input_key;
    return handler && handler(r, o, known);
}

enum Mode : uint8_t { None, Locked, MatchingOnly, ActiveOnly, Free, Simultaneous };  // EScreenInputMode

uint8_t mode_of(Runtime& r, Object* scene) {
    uint8_t mode = None;
    const auto bound = apt::property(scene, "__GetSceneInputMode__Delegate").as<ScriptDelegate>(PropKind::Delegate);
    auto* target = bound.function.none() || !bound.object ? scene : bound.object;
    r.world.event_parms(target, bound.function.none() ? "GetSceneInputMode" : names().str(bound.function).c_str(), nullptr,
                        [&](Function* fn, const uint8_t* parms) {
                            if (fn->return_prop) mode = parms[fn->return_prop->offset];
                        });
    return mode;
}

}  // namespace

// UIScene 23C 0x00c7d350, for a stick 0x00c7d580
bool scene_input(Runtime& r, Object* scene, InputEvent event) {
    const uint8_t mode = mode_of(r, scene);  // 0x00c55b90
    if (mode == None) return false;
    if (!accepts(r, scene, event.player)) return mode != MatchingOnly;
    set_number(scene, "LastPlayerIndex", event.player);
    bool used = false;
    auto& keys = input_of(r).subscribed[scene];
    if (const auto entry = keys.find(id_of(event.key)); entry != keys.end()) {
        const auto& list = entry->second.widgets[event.player];  // a widget may leave it while it is read
        for (size_t i = 0; i < list.size() && !used; ++i) used = offer(r, list[i], event);
    }
    const bool axis = event.event == KeyEvent::Axis;
    if (!used && delegate_call(r, scene, axis ? "OnRawInputAxis" : "OnRawInputKey", {event}, &used) && used && !axis)
        event_call(r, scene, "PlayInputKeyNotification", {event});
    return used || mode != MatchingOnly;
}

namespace {

// GameUISceneClient 144 0x00c278f0, 148 0x00c213e0
bool client_input(Runtime& r, const InputEvent& event) {
    auto& held = input_of(r).held;
    if (event.event == KeyEvent::Released || event.event == KeyEvent::Repeat)
        if (const auto at = std::find(held.begin(), held.end(), event.key); at != held.end()) {
            if (event.event == KeyEvent::Released) held.erase(at);
            return true;
        }
    for (int32_t i = apt::property(r.client, "ActiveScenes").array().num - 1; i >= 0; --i) {
        const auto scenes = apt::property(r.client, "ActiveScenes").array();
        if (i < scenes.num && scene_input(r, static_cast<Object**>(scenes.data)[i], event)) return true;
    }
    return false;
}

// The key that a stick stands for, AxisEmulationDefinitions of the configuration.
Name stick_key(Runtime& r, Name axis, bool positive) {
    auto* config = defaults(r);
    const auto list = config ? apt::property(config, "AxisEmulationDefinitions") : apt::Value{};
    for (int32_t i = 0; list.data && i < list.array().num; ++i) {
        const auto row = list.element(i);
        if (row.field("AxisInputKey").as<Name>(PropKind::Name) != axis || !row.field("bEmulateButtonPress").flag()) continue;
        const auto keys = row.field("InputKeyToEmulate");
        Name key;
        std::memcpy(&key, keys.data + (positive ? 0 : keys.property->elem_size), sizeof key);
        return key;
    }
    return {};
}

bool blocked(Runtime& r) { return apt::property(r.interaction, "BlockUIInputSemaphore").data &&
                                  apt::property(r.interaction, "BlockUIInputSemaphore").as<int32_t>(PropKind::Int); }

// UIScreenObject 200, 0x00c554f0
bool screen_key(Runtime& r, Object* o, const InputEvent& event) {
    const auto& text = names().str(event.alias);
    const bool now = event.event == KeyEvent::Pressed || event.event == KeyEvent::Repeat;
    if (text == "Consume") return true;
    if (text == "NextControl" || text == "PrevControl") {
        if (now) next_control(r, o, o, event.player, text == "NextControl");
        return true;
    }
    static const struct { const char *alias, *cue; Face face; } moves[] = {
        {"NavFocusUp", "NavigateUpCue", Top}, {"NavFocusDown", "NavigateDownCue", Bottom},
        {"NavFocusLeft", "NavigateLeftCue", Left}, {"NavFocusRight", "NavigateRightCue", Right}};
    for (const auto& move : moves)
        if (text == move.alias) {
            if (!now || !navigate(r, o, nullptr, move.face, event.player)) return false;
            r.sound(r.world.get_name(o, move.cue), event.player);
            return true;
        }
    return false;
}

// UIScreenObject 204, 0x00c55690
bool screen_axis(Runtime& r, Object* o, const InputEvent& event) {
    const auto& text = names().str(event.alias);
    if (text == "Consume") return true;
    const Face face = text == "NavFocusUp" ? Top : text == "NavFocusDown" ? Bottom : text == "NavFocusLeft" ? Left : Right;
    if (face == Right && text != "NavFocusRight") return false;
    return navigate(r, o, nullptr, face, event.player);
}

// UIScene 200, 0x00c5aae0
bool scene_key(Runtime& r, Object* scene, const InputEvent& event) {
    if (event.event == KeyEvent::Released) {
        const auto& text = names().str(event.alias);
        if (text == "CloseScene") return r.close(scene), true;
        if (text == "Clicked") return true;  // the context menu goes away
    }
    return screen_key(r, scene, event);
}

// UIButton 200, 0x00c83be0
bool button_key(Runtime& r, Object* o, const InputEvent& event) {
    const auto& t = r.impl().types;
    if (names().str(event.alias) != "Clicked") return screen_key(r, o, event);
    if (event.event == KeyEvent::Pressed || event.event == KeyEvent::DoubleClick) {
        delegate_call(r, o, "OnPressed", {o, event.player});
        if (event.event == KeyEvent::DoubleClick) delegate_call(r, o, "OnDoubleClick", {o, event.player});
        activate_class(r, o, t.pressed, event.player);
        if (event.event == KeyEvent::DoubleClick) r.fire(o, "Engine.UIEvent_OnDoubleClick", event.player, o);
        return true;
    }
    if (event.event == KeyEvent::Repeat) return delegate_call(r, o, "OnPressRepeat", {o, event.player}), true;
    if (event.event != KeyEvent::Released) return screen_key(r, o, event);
    delegate_call(r, o, "OnPressRelease", {o, event.player});
    if (!active_state(o, t.pressed, event.player)) return true;
    r.sound(r.world.get_name(o, "ClickedCue"), event.player);
    bool used = false;
    if (!delegate_call(r, o, "OnClicked", {o, event.player}, &used) || !used)
        r.fire(o, "Engine.UIEvent_OnClick", event.player, o);
    deactivate_class(r, o, t.pressed, event.player);
    return true;
}
// TdUIButtonBarButton 200, 0x01268660
bool bar_button_key(Runtime& r, Object* o, const InputEvent& event) {
    const bool used = button_key(r, o, event);
    if (used) delegate_call(r, o, "OnClickNotification", {o, event});
    return used;
}

}  // namespace

void state_keys(Runtime& r, Object* o, Object* state, int32_t player, bool on) {
    auto* provider = apt::property(o, "EventProvider").object();
    auto* scene = scene_of(r, o);
    if (!provider || !scene) return;
    auto& actions = input_of(r).actions[o];
    const auto own = apt::property(state, "StateInputActions");
    if (on) {  // UIComp_Event.RegisterInputEvents 0x00c9e090
        for (int32_t i = 0; i < own.array().num; ++i) {
            const auto row = own.element(i);
            Action action{state, row.field("InputKeyName").as<Name>(PropKind::Name),
                          row.field("InputKeyState").as<uint8_t>(PropKind::Byte), {}};
            const auto list = row.field("ActionsToExecute").array();
            action.operations.assign(static_cast<Object**>(list.data), static_cast<Object**>(list.data) + list.num);
            const bool known = std::any_of(actions.begin(), actions.end(), [&](const Action& a) {
                return a.state == state && a.key == action.key && a.event == action.event && a.operations == action.operations;
            });
            if (!known) actions.push_back(action);
            subscribe(r, scene, action.key, o, player);
        }
        if (const auto* keys = keys_of(r, o, state->cls))
            for (const auto& alias : keys->aliases)
                if (!disabled(provider, alias.name))
                    for (const auto key : alias.keys) subscribe(r, scene, key, o, player);
        return;
    }
    // UIComp_Event.UnregisterInputEvents 0x00c9e620
    for (int32_t i = 0; i < own.array().num; ++i) {
        const auto key = own.element(i).field("InputKeyName").as<Name>(PropKind::Name);
        const auto event = own.element(i).field("InputKeyState").as<uint8_t>(PropKind::Byte);
        for (auto a = actions.begin(); a != actions.end(); ++a)
            if (a->state == state && a->key == key && a->event == event) {
                actions.erase(a);
                break;
            }
        if (std::none_of(actions.begin(), actions.end(), [&](const Action& a) { return a.key == key; }))
            unsubscribe(r, scene, key, o, player);
    }
    const auto* keys = keys_of(r, o, state->cls);
    if (!keys) return;
    const auto stack = apt::property(o, "StateStack").array();
    auto** states = static_cast<Object**>(stack.data);
    const int32_t at = int32_t(std::find(states, states + stack.num, state) - states);
    for (const auto& row : keys->meanings) {
        bool wanted = false;  // by a state below this one
        for (int32_t i = at - 1; i >= 0 && !wanted; --i)
            if (const auto* below = keys_of(r, o, states[i]->cls)) wanted = below->meanings.count(row.first) != 0;
        if (wanted) continue;
        const Name key{uint32_t(row.first >> 32), int32_t(uint32_t(row.first))};
        unsubscribe(r, scene, key, o, player);
    }
}

std::vector<Object*> key_listeners(Runtime& r, Object* scene, Name key, int32_t player) {
    auto& keys = input_of(r).subscribed[scene];
    const auto found = keys.find(id_of(key));
    return found == keys.end() ? std::vector<Object*>{} : found->second.widgets[player];
}

void forget_input(Runtime& r, Object* o) {
    auto& input = input_of(r);
    input.subscribed.erase(o);
    input.actions.erase(o);
    for (int32_t i = 0; i < children_of(r, o).num; ++i)
        if (auto* child = child_of(r, o, i)) forget_input(r, child);
}

// 0x00c2ddc0
void update_input(Runtime& r) {
    auto& input = input_of(r);
    const auto scenes = apt::property(r.client, "ActiveScenes").array();
    bool processing = false, flush = scenes.num > 0;
    for (int32_t i = 0; i < scenes.num; ++i) {
        auto* scene = static_cast<Object**>(scenes.data)[i];
        processing |= mode_of(r, scene) != None;
        flush &= r.world.get_bool(scene, "bFlushPlayerInput");
    }
    if (processing != input.processing) input.stick = {}, input.next_repeat = 0.0;
    if (flush && processing && !input.processing) {
        input.held.clear();
        if (r.impl().pressed) r.impl().pressed(input.held);
    }
    input.processing = processing;
    r.world.set_bool(r.interaction, "bProcessInput", processing);
}

Name Runtime::alias(Object* widget, Name key) {
    InputEvent event;
    event.key = key;
    return meaning(*this, widget, event);
}

// TdUIInteraction 11C 0x0126b350, UIInteraction 11C 0x00c31420. For a stick 120: 0x0126b390, 0x00c32550.
bool Runtime::key(Name key, KeyEvent kind, float amount, float dt) {
    if (blocked(*this)) return true;
    auto& input = input_of(*this);
    if (!input.processing) return false;
    InputEvent event;
    event.key = key;
    event.event = kind;
    event.delta = amount;
    if (kind != KeyEvent::Axis) return client_input(*this, event);
    event.dt = dt;
    if (const Name as_key = stick_key(*this, key, amount > 0.f); !as_key.none()) {
        const float delay = world.get_float(interaction, "AxisRepeatDelay");
        InputEvent press = event;
        press.key = as_key;
        press.delta = 1.f;  // it comes from a pad
        press.dt = 0.f;
        bool used = false;
        if (std::fabs(amount) < world.get_float(interaction, "UIJoystickDeadZone")) {
            if (input.stick == key) {
                input.stick = {};
                press.event = KeyEvent::Released;
                used = client_input(*this, press);
            } else used = world.get_bool(interaction, "bCaptureUnprocessedInput");
        } else if (input.stick == key) {
            if (input.now < input.next_repeat) return true;
            input.next_repeat = input.now + delay * 0.5;
            press.event = KeyEvent::Repeat;
            used = client_input(*this, press);
        } else {
            input.stick = key;
            input.next_repeat = input.now + delay * 1.5;
            press.event = KeyEvent::Pressed;
            used = client_input(*this, press);
        }
        if (used) return true;
    }
    return client_input(*this, event);
}

void pass_time(Runtime& r, float dt) { input_of(r).now += dt; }

void add_input(Runtime& r) {
    WidgetOps screen;
    screen.input_key = screen_key;
    screen.input_axis = screen_axis;
    widget_class(r, "Engine.UIScreenObject", screen);
    WidgetOps scene;
    scene.input_key = scene_key;
    widget_class(r, "Engine.UIScene", scene);
    WidgetOps button;
    button.input_key = button_key;
    widget_class(r, "Engine.UIButton", button);
    WidgetOps bar;
    bar.input_key = bar_button_key;
    widget_class(r, "TdGame.TdUIButtonBarButton", bar);
}

}  // namespace amr::ui
