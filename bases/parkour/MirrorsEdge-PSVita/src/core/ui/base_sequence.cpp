// The events of the widgets and the operations that hang on them.
#include "core/kismet.h"
#include "core/ui/base.h"
#include "core/ui/text_property.h"
#include "core/ui/data.h"
#include "core/ue_math.h"

#include <algorithm>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace amr::ui {
namespace {

struct Link {  // SequenceOp.SeqOpOutputInputLink
    Object* op;
    int32_t input;
};

apt::Value entry(const Object* op, const char* list, int32_t i) { return apt::property(op, list).element(i); }
uint8_t* writable(const apt::Value& value) { return const_cast<uint8_t*>(value.data); }
void set_flag(const apt::Value& value, bool on) {
    if (value.data && value.property->pk == PropKind::Bool) bool_set(value.property, writable(value), on);
}
std::string text_of(const apt::Value& value) {
    return value.data && value.property->pk == PropKind::Str ? str_get(*reinterpret_cast<const ScriptArray*>(value.data))
                                                             : std::string();
}

void append(Object* o, const char* list, Object* value) {
    auto* property = apt::find_property(o->cls, list);
    if (!property) return;
    auto& array = *reinterpret_cast<ScriptArray*>(o->props + property->offset);
    array_resize(array, array.num + 1, sizeof(Object*));
    static_cast<Object**>(array.data)[array.num - 1] = value;
}
void remove_at(Object* o, const char* list, int32_t at) {
    auto& array = *reinterpret_cast<ScriptArray*>(o->props + apt::find_property(o->cls, list)->offset);
    auto** items = static_cast<Object**>(array.data);
    std::memmove(items + at, items + at + 1, size_t(array.num - at - 1) * sizeof(Object*));
    array_resize(array, array.num - 1, sizeof(Object*));
}
int32_t find_in(Object* o, const char* list, const Object* wanted) {
    const auto array = apt::property(o, list).array();
    for (int32_t i = 0; i < array.num; ++i)
        if (static_cast<Object**>(array.data)[i] == wanted) return i;
    return -1;
}

void raise(const Object* op, const char* links, int32_t i, bool always = false) {
    const auto link = entry(op, links, i);
    if (always || !link.field("bDisabled").flag()) set_flag(link.field("bHasImpulse"), true);
}
void raise_all(const Object* op) {
    for (int32_t i = 0; i < apt::property(op, "OutputLinks").array().num; ++i) raise(op, "OutputLinks", i);
}

// ---- variables ----

// The storage of a variable that can hold a value of this kind.
apt::Value slot(const Object* variable, PropKind kind) {
    const char* names[2] = {};
    switch (kind) {
    case PropKind::Object: names[0] = "ObjValue", names[1] = "ObjectValue"; break;
    case PropKind::Int: names[0] = "IntValue"; break;
    case PropKind::Str: names[0] = "StrValue", names[1] = "StringValue"; break;
    case PropKind::Name: names[0] = "NameValue"; break;
    case PropKind::Float: names[0] = "FloatValue"; break;
    default: return {};
    }
    for (const char* name : names)
        if (name)
            if (const auto value = apt::property(variable, name); value.data && value.property->pk == kind) return value;
    return {};
}

const char* wanted_of(PropKind kind) {
    return kind == PropKind::Object ? "SeqVar_Object" : kind == PropKind::Int ? "SeqVar_Int"
         : kind == PropKind::Str ? "SeqVar_String" : kind == PropKind::Name ? "SeqVar_Name" : "SeqVar_Float";
}

// USequenceOp.GetObjectVars and the like: all the variables of the links with this description.
// 0x00e1bca0 and its sisters. Only the links that expect this very class count, 0x00e1ba20; for objects a class above
// it will do, and a list of objects gives all it holds, 0x00e25e30.
std::vector<apt::Value> slots(const Object* op, const std::string* text, PropKind kind) {
    std::vector<apt::Value> out;
    const char* wanted = wanted_of(kind);
    const auto links = apt::property(op, "VariableLinks");
    for (int32_t i = 0; i < links.array().num; ++i) {
        const auto link = links.element(i);
        const auto* expected = static_cast<const Class*>(link.field("ExpectedType").object());
        if (!expected) continue;
        const std::string type = names().str(expected->name);
        const bool objects = kind == PropKind::Object, lists = objects && type == "SeqVar_ObjectList";
        if (type != wanted && !lists && !(objects && (type == "SequenceVariable" || type == "SequenceObject"))) continue;
        if (text && text_of(link.field("LinkDesc")) != *text) continue;
        const auto variables = link.field("LinkedVariables").array();
        for (int32_t k = 0; k < variables.num; ++k)
            if (auto* variable = static_cast<Object**>(variables.data)[k]) {
                const bool list = objects && apt::is_a(variable, "SeqVar_ObjectList");
                if (list) {
                    const auto held = apt::property(variable, "ObjList");
                    for (int32_t n = 0; n < held.array().num; ++n) out.push_back(held.element(n));
                } else if (const auto value = slot(variable, kind); value.data && !lists) {
                    out.push_back(value);
                }
            }
    }
    return out;
}

// The class a union stands for in a link: the first of its own that the expected one is or comes from.
std::string union_kind(const Object* variable, const Object* expected) {
    const auto supported = apt::property(variable, "SupportedVariableClasses");
    for (int32_t i = 0; expected && i < supported.array().num; ++i)
        for (auto* type = static_cast<const Class*>(expected); type; type = type->super_class())
            if (type == supported.element(i).object()) return names().str(type->name);
    return {};
}

// SeqVar_Union 180, 0x00e1c950: what was written as one kind is there as every other kind too. The page of the
// checkpoints reads the number of the chapter as a text and gives it on as a number.
// Left out: the object that a text names; no menu reads it.
void spread(Object* variable, const Object* expected) {
    if (!apt::is_a(variable, "SeqVar_Union")) return;
    const auto put = [&](const char* name, auto value) { std::memcpy(writable(apt::property(variable, name)), &value, sizeof value); };
    const auto put_text = [&](const std::string& text) {
        str_set(*reinterpret_cast<ScriptArray*>(writable(apt::property(variable, "StringValue"))), text);
    };
    const std::string kind = union_kind(variable, expected);
    Object* const nothing = nullptr;
    if (kind == "SeqVar_Bool") {
        const int32_t on = apt::property(variable, "BoolValue").as<int32_t>(PropKind::Int);
        put("IntValue", on), put("FloatValue", float(on)), put_text(on ? "True" : "False");
    } else if (kind == "SeqVar_Int") {
        const int32_t whole = apt::property(variable, "IntValue").as<int32_t>(PropKind::Int);
        put("BoolValue", int32_t(whole != 0)), put("FloatValue", float(whole)), put_text(std::to_string(whole));
    } else if (kind == "SeqVar_Object") {
        const Object* held = apt::property(variable, "ObjectValue").object();
        put("IntValue", int32_t(0)), put("FloatValue", 0.f), put("BoolValue", int32_t(held != nullptr));
        put_text(held ? held->path() : "None");
        return;
    } else if (kind == "SeqVar_String") {
        const std::string text = text_of(apt::property(variable, "StringValue"));
        const auto is = [&](std::initializer_list<const char*> words) {
            return std::any_of(words.begin(), words.end(), [&](const char* word) { return same_text(text, word); });
        };
        int32_t whole = 0, on = 0;
        float number = 0;
        if (is({"1", "True", "Yes"})) {
            whole = on = 1;
        } else if (!text.empty() && !is({"0", "False", "No"})) {
            const std::string digits = text.substr(0, text.find_first_not_of("+-0123456789.eE \t"));
            on = 1;
            whole = int32_t(std::clamp<long long>(std::strtoll(digits.c_str(), nullptr, 10), INT32_MIN, INT32_MAX));
            number = float(std::strtod(digits.c_str(), nullptr));
        }
        put("BoolValue", on), put("IntValue", whole), put("FloatValue", number);
    } else if (kind == "SeqVar_Float") {
        const float number = apt::property(variable, "FloatValue").as<float>(PropKind::Float);
        char text[64];
        std::snprintf(text, sizeof text, "%f", double(number));
        put("BoolValue", int32_t(number != 0)), put("IntValue", ue_trunc(number)), put_text(text);
    } else {
        return;
    }
    put("ObjectValue", nothing);
}

template<class T>
void put_all(const Object* op, const char* text, PropKind kind, T value) {
    const std::string wanted = text;
    for (const auto& to : slots(op, &wanted, kind)) std::memcpy(writable(to), &value, sizeof value);
}

// The first variable of a link does the copy, so a property of another kind than its own stays as it is.
bool carries(const apt::Value& link, PropKind kind) {
    const auto variables = link.field("LinkedVariables").array();
    for (int32_t k = 0; k < variables.num; ++k)
        if (auto* variable = static_cast<Object**>(variables.data)[k]) {
            if (apt::is_a(variable, "SeqVar_Union") &&  // 0x00e08470, 0x00e084f0
                union_kind(variable, link.field("ExpectedType").object()) != wanted_of(kind)) return false;
            return slot(variable, kind).data || (kind == PropKind::Object && apt::is_a(variable, "SeqVar_ObjectList"));
        }
    return false;
}

void write_variable(Object* op, const apt::Value& link) {
    const auto name = link.field("PropertyName").as<Name>(PropKind::Name);
    if (name.none()) return;
    const auto from = property_named(op, std::string(names().str(name)));
    if (!from.data) return;
    const std::string text = text_of(link.field("LinkDesc"));
    const bool list = from.property->pk == PropKind::Array;
    const auto* inner = list ? prop_inner(from.property) : from.property;
    if (!carries(link, inner->pk) || (list && (inner->pk == PropKind::Str || inner->pk == PropKind::Name))) return;
    const auto to = slots(op, &text, inner->pk);
    const int32_t count = list ? std::min<int32_t>(from.array().num, int32_t(to.size())) : int32_t(to.size());
    for (int32_t k = 0; k < count; ++k)
        prop_copy_elem(to[size_t(k)].property, writable(to[size_t(k)]), list ? from.element(k).data : from.data);
}

}  // namespace

// USequenceOp 154, 0x00e0e240
void read_variables(Object* op) {
    const auto links = apt::property(op, "VariableLinks");
    for (int32_t i = 0; i < links.array().num; ++i) {
        const auto link = links.element(i);
        const auto name = link.field("PropertyName").as<Name>(PropKind::Name);
        if (name.none()) continue;
        const auto to = property_named(op, std::string(names().str(name)));
        if (!to.data) continue;
        const std::string text = text_of(link.field("LinkDesc"));
        const bool list = to.property->pk == PropKind::Array;
        const auto* kind_of = list ? prop_inner(to.property) : to.property;
        if (!carries(link, kind_of->pk)) continue;
        const auto from = slots(op, &text, kind_of->pk);
        if (list) {
            auto& array = *reinterpret_cast<ScriptArray*>(writable(to));
            const int32_t stride = prop_element_stride(kind_of);
            if (kind_of->pk != PropKind::Int && kind_of->pk != PropKind::Object && kind_of->pk != PropKind::Float) continue;
            array_resize(array, 0, stride);
            array_resize(array, int32_t(from.size()), stride);
            for (size_t k = 0; k < from.size(); ++k)
                if (kind_of->pk != PropKind::Object || !kind_of->ref ||
                    (from[k].object() && from[k].object()->is_a(static_cast<Class*>(kind_of->ref))))
                    std::memcpy(static_cast<uint8_t*>(array.data) + k * size_t(stride), from[k].data, size_t(stride));
        } else if (to.property->pk == PropKind::Object) {  // 0x00e264a0: the first object of the right class
            for (const auto& value : from) {
                auto* object = value.object();
                if (!object || (to.property->ref && !object->is_a(static_cast<Class*>(to.property->ref)))) continue;
                std::memcpy(writable(to), &object, sizeof object);
                break;
            }
        } else if (to.property->pk == PropKind::Int) {  // 0x00e1d370: the sum
            int32_t sum = 0;
            for (const auto& value : from) sum += value.as<int32_t>(PropKind::Int);
            std::memcpy(writable(to), &sum, sizeof sum);
        } else if (to.property->pk == PropKind::Float) {
            float sum = 0;
            for (const auto& value : from) sum += value.as<float>(PropKind::Float);
            std::memcpy(writable(to), &sum, sizeof sum);
        } else if (to.property->pk == PropKind::Str) {  // 0x00e1d8a0: one after the other
            std::string all;
            for (const auto& value : from) all += text_of(value);
            str_set(*reinterpret_cast<ScriptArray*>(writable(to)), all);
        } else if (to.property->pk == PropKind::Name) {  // 0x00e1d660: the last one
            const Name last = from.empty() ? Name{} : from.back().as<Name>(PropKind::Name);
            std::memcpy(writable(to), &last, sizeof last);
        }
    }
}

// USequenceOp 150, 0x00e0e300
void write_variables(Object* op) {
    const auto links = apt::property(op, "VariableLinks");
    for (int32_t i = 0; i < links.array().num; ++i) {
        const auto link = links.element(i);
        write_variable(op, link);
        const auto held = link.field("LinkedVariables").array();
        for (int32_t k = 0; k < held.num; ++k)
            if (auto* variable = static_cast<Object**>(held.data)[k]) spread(variable, link.field("ExpectedType").object());
    }
}

namespace {

// ---- operations ----

}  // namespace

const ActionOps& action_ops(Runtime& r, const Object* op) {
    auto& i = r.impl();
    auto& found = i.actions[op->cls];
    if (found) return *found;
    found = std::make_unique<ActionOps>();
    for (auto* type = static_cast<const Class*>(op->cls); type; type = type->super_class())
        if (const auto it = i.action_tables.find(type->path()); it != i.action_tables.end()) {
            if (!found->activated) found->activated = it->second.activated;
            if (!found->update) found->update = it->second.update;
        }
    return *found;
}

namespace {

// USequenceAction 0x00e12820: OnTdOpenScene for UIAction_TdOpenScene, on each target.
void call_handler(Runtime& r, Object* op) {
    if (!r.world.get_bool(op, "bCallHandler")) return;
    std::string name = names().str(r.world.get_name(op, "HandlerName"));
    if (r.world.get_name(op, "HandlerName").none()) {
        const std::string type = names().str(op->cls->name);
        const size_t at = type.find('_');
        if (at == std::string::npos) return;
        name = "On" + type.substr(at + 1);
        r.world.set_name(op, "HandlerName", names().make(name));
    }
    for (int32_t i = 0; i < apt::property(op, "Targets").array().num; ++i)
        if (auto* target = static_cast<Object**>(apt::property(op, "Targets").array().data)[i])
            event_call(r, target, name.c_str(), {op});
}

// UIAction 16C, 0x00e60160
void action_variables(Object* op) {
    put_all(op, "Player Index", PropKind::Int, apt::property(op, "PlayerIndex").as<int32_t>(PropKind::Int));
    put_all(op, "Gamepad Id", PropKind::Int, apt::property(op, "GamepadID").as<int32_t>(PropKind::Int));
}

}  // namespace

// UIAction 0x00e6ce60
void action_activated(Runtime& r, Object* op) {
    if (r.world.get_bool(op, "bAutoTargetOwner") && !apt::property(op, "Targets").array().num)
        if (auto* owner = owner_of_sequence(r, op)) append(op, "Targets", owner);
    action_variables(op);
    call_handler(r, op);
}
void raise_output(Object* op, int32_t i) { raise(op, "OutputLinks", i); }

namespace {

// UIAction 0x00e6ceb0, SequenceOp 0x00e07f60
void action_over(Runtime& r, Object* op) {
    if (op->is_a(r.impl().types.action) && r.world.get_bool(op, "bAutoTargetOwner")) {
        const auto targets = apt::property(op, "Targets").array();
        if (targets.num == 1 && *static_cast<Object**>(targets.data) == owner_of_sequence(r, op)) remove_at(op, "Targets", 0);
    }
    if (r.world.get_bool(op, "bAutoActivateOutputLinks")) raise_all(op);
}

// SeqCond_CompareInt 0x00e198a0
void compare_int(Runtime&, Object* op) {
    const int32_t a = apt::property(op, "ValueA").as<int32_t>(PropKind::Int);
    const int32_t b = apt::property(op, "ValueB").as<int32_t>(PropKind::Int);
    const bool result[] = {a <= b, a > b, a == b, a < b, a >= b};
    for (int32_t i = 0; i < 5; ++i)
        if (result[i]) raise(op, "OutputLinks", i, true);
}

// UIAction_ActivateState 0x00e6cf90
void change_state(Runtime& r, Object* op) {
    r.world.set_bool(op, "bStateChangeFailed", false);
    action_activated(r, op);
    const int32_t player = apt::property(op, "PlayerIndex").as<int32_t>(PropKind::Int);
    auto* type = static_cast<Class*>(apt::property(op, "StateType").object());
    auto* state = apt::property(op, "TargetState").object();
    bool failed = false;
    if (!r.world.get_bool(op, "bCallHandler"))
        for (int32_t i = 0; i < apt::property(op, "Targets").array().num; ++i) {
            auto* target = static_cast<Object**>(apt::property(op, "Targets").array().data)[i];
            if (!target || !apt::find_property(target->cls, "StateStack")) continue;
            const bool done = state ? r.ops(target).activate_state(r, target, state, player) ||
                                          find_in(target, "StateStack", state) >= 0
                                    : activate_class(r, target, type, player) || active_state(target, type, player);
            failed |= !done;
        }
    r.world.set_bool(op, "bStateChangeFailed", failed);
    raise(op, "OutputLinks", failed ? 1 : 0);
}

// UIAction_SetFocus 0x00e6e4b0: widgets only, for the first player
void set_focus_action(Runtime& r, Object* op) {
    action_activated(r, op);
    for (int32_t i = 0; i < apt::property(op, "Targets").array().num; ++i) {
        auto* target = static_cast<Object**>(apt::property(op, "Targets").array().data)[i];
        if (is_widget(r, target)) r.ops(target).set_focus(r, target, nullptr, 0);
    }
}

// UIAction_ActivateLevelEvent 0x00e6e900
void activate_level_event(Runtime& r, Object* op) {
    action_activated(r, op);
    raise(op, "OutputLinks", level_event(r, r.world.get_name(op, "EventName")) ? 1 : 0);
}

Object* scene_of_action(Runtime& r, Object* op) {  // UIAction.GetOwner, then UIScreenObject 17C
    auto* o = owner_of_sequence(r, op);
    while (o && !apt::is_a(o, "UIScene")) o = r.world.get_object(o, "Owner");
    return o;
}
// UIAction_OpenScene 0x00e6d290
void open_scene_action(Runtime& r, Object* op) {
    action_activated(r, op);
    Object* opened = nullptr;
    const bool done = r.open(r.world.get_object(op, "Scene"), 0, &opened);
    r.world.set_object(op, "OpenedScene", opened);
    raise(op, "OutputLinks", done ? 0 : 1);  // also when the scene was open before
}
// UIAction_CloseScene 0x00e6d390
void close_scene_action(Runtime& r, Object* op) {
    action_activated(r, op);
    auto* scene = r.world.get_object(op, "Scene");
    if (!scene && r.world.get_bool(op, "bAutoTargetOwner")) scene = scene_of_action(r, op);
    raise(op, "OutputLinks", r.close(scene) ? 0 : 1);
}

// ---- running ----

// 0x00e6ca60: a sequence of a state runs in the one above it
Object* running_sequence(Runtime& r, Object* op) {
    auto* sequence = apt::property(op, "ParentSequence").object();
    auto* own = sequence;
    while (sequence && sequence->is_a(r.impl().types.state_sequence))
        sequence = apt::property(sequence, "ParentSequence").object();
    return sequence ? sequence : own;
}

// USequence.QueueSequenceOp 0x00e0e530
void queue(Object* sequence, Object* op, bool top) {
    if (!op || find_in(sequence, "ActiveSequenceOps", op) >= 0) return;
    append(sequence, "ActiveSequenceOps", op);
    if (top) return;
    const auto list = apt::property(sequence, "ActiveSequenceOps").array();
    auto** items = static_cast<Object**>(list.data);
    std::rotate(items, items + list.num - 1, items + list.num);
}

void receive(Runtime& r, Object* sequence, Object* from, const Link& link, bool top) {  // USequenceOp 168
    const auto input = entry(link.op, "InputLinks", link.input);
    if (!input.data || input.field("bDisabled").flag()) return;
    set_flag(input.field("bHasImpulse"), true);
    const int32_t player = apt::property(from, "PlayerIndex").as<int32_t>(PropKind::Int);
    if (const auto to = apt::property(link.op, "PlayerIndex"); to.data) std::memcpy(writable(to), &player, sizeof player);
    if (link.op->is_a(r.impl().types.action))  // 0x00e5e680: one pad, the one of the player
        if (const auto to = apt::property(link.op, "GamepadID"); to.data) std::memcpy(writable(to), &player, sizeof player);
    queue(sequence, link.op, top);
}

// USequence.ExecuteActiveOps 0x00e11ae0
void run(Runtime& r, Object* sequence, float dt) {
    auto& w = r.world;
    std::vector<Object*> latent;
    for (int step = 0; step < 999; ++step) {  // a sequence that turns on itself stops there
        const auto active = apt::property(sequence, "ActiveSequenceOps").array();
        if (!active.num) break;
        auto* op = static_cast<Object**>(active.data)[active.num - 1];
        remove_at(sequence, "ActiveSequenceOps", active.num - 1);
        if (!op) continue;
        read_variables(op);
        const auto& ops = action_ops(r, op);
        if (!w.get_bool(op, "bActive")) {
            w.set_bool(op, "bActive", true);
            const int32_t count = apt::property(op, "ActivateCount").as<int32_t>(PropKind::Int) + 1;
            std::memcpy(writable(apt::property(op, "ActivateCount")), &count, sizeof count);
            if (ops.activated) ops.activated(r, op);
            event_call(r, op, "Activated", {});
        }
        const bool over = !ops.update || ops.update(r, op, dt);
        w.set_bool(op, "bActive", !over);
        std::vector<std::pair<Link, float>> next;
        if (over) {
            if (!op->is_a(r.impl().types.event)) action_over(r, op);
            event_call(r, op, "Deactivated", {});
            write_variables(op);
        } else if (w.get_bool(op, "bLatentExecution")) {
            if (std::find(latent.begin(), latent.end(), op) == latent.end()) latent.push_back(op);  // once, 0x00e0c1d0
        }
        const auto outputs = apt::property(op, "OutputLinks");
        if (over || w.get_bool(op, "bLatentExecution"))
            for (int32_t i = 0; i < outputs.array().num; ++i) {
                const auto output = outputs.element(i);
                if (!output.field("bHasImpulse").flag()) continue;
                for (int32_t k = 0; k < output.field("Links").array().num; ++k) {
                    const auto to = output.field("Links").element(k);
                    const Link link{to.field("LinkedOp").object(), to.field("InputLinkIdx").as<int32_t>(PropKind::Int)};
                    if (!link.op) continue;
                    next.push_back({link, output.field("ActivateDelay").as<float>(PropKind::Float) +
                                              entry(link.op, "InputLinks", link.input).field("ActivateDelay")
                                                  .as<float>(PropKind::Float)});
                }
            }
        for (int32_t i = 0; i < apt::property(op, "InputLinks").array().num; ++i)
            set_flag(entry(op, "InputLinks", i).field("bHasImpulse"), false);
        for (int32_t i = 0; i < outputs.array().num; ++i) set_flag(outputs.element(i).field("bHasImpulse"), false);
        auto& delayed = r.impl().delayed;
        for (const auto& item : next)
            if (item.second > 0.f) {
                const auto same = std::find_if(delayed.begin(), delayed.end(), [&](const Delayed& d) {
                    return d.sequence == sequence && d.op == item.first.op && d.input == item.first.input;
                });
                if (same != delayed.end()) same->from = op, same->left = item.second;
                else delayed.push_back({sequence, op, item.first.op, item.first.input, item.second});
            }
        for (auto item = next.rbegin(); item != next.rend(); ++item)
            if (item->second <= 0.f) receive(r, sequence, op, item->first, true);
    }
    for (auto op = latent.rbegin(); op != latent.rend(); ++op)
        if (w.get_bool(*op, "bActive")) queue(sequence, *op, true);
}

// The events of a list of operations, without the ones of the sequences inside (USequence.FindSeqObjectsByClass).
void collect_events(Runtime& r, Object* container, const Class* type, std::vector<Object*>& out) {
    const auto list = apt::property(container, "SequenceObjects").array();
    for (int32_t i = 0; i < list.num; ++i)
        if (auto* o = static_cast<Object**>(list.data)[i]; o && o->is_a(r.impl().types.event) && o->is_a(type))
            out.push_back(o);
}

}  // namespace

// UIScreenObject.FindEventsOfClass 0x00c59e90
std::vector<Object*> events_of(Runtime& r, Object* o, const Class* type, Object* state) {
    std::vector<Object*> out;
    if (!state)
        if (auto* provider = apt::property(o, "EventProvider").object())
            if (auto* container = apt::property(provider, "EventContainer").object())
                collect_events(r, container, type, out);
    const auto stack = apt::property(o, "StateStack").array();
    for (int32_t i = 0; i < stack.num; ++i) {
        auto* active = static_cast<Object**>(stack.data)[i];
        if (state && state != active) continue;
        if (auto* sequence = apt::property(active, "StateSequence").object()) collect_events(r, sequence, type, out);
    }
    return out;
}

// UIRoot.InputEventParameters, and SubscribedInputEventParameters with the alias.
void write_input(const apt::Value& to, const InputEvent& event) {
    const auto put = [&](const char* name, const void* from, size_t size) {
        if (const auto field = to.field(name); field.data) std::memcpy(writable(field), from, size);
    };
    put("PlayerIndex", &event.player, 4);
    put("ControllerId", &event.controller, 4);
    put("InputKeyName", &event.key, sizeof event.key);
    put("EventType", &event.event, 1);
    put("InputDelta", &event.delta, 4);
    put("DeltaTime", &event.dt, 4);
    const char* const flags[] = {"bAltPressed", "bCtrlPressed", "bShiftPressed"};
    for (int i = 0; i < 3; ++i)
        if (const auto field = to.field(flags[i]); field.data) set_flag(field, event.modifiers >> i & 1);
    put("InputAliasName", &event.alias, sizeof event.alias);
}

void write_args(const Function* fn, uint8_t* parms, const std::vector<Arg>& args) {
    size_t i = 0;
    for (auto* field = fn->children; field && i < args.size(); field = field->next) {
        auto* p = dynamic_cast<Property*>(field);
        if (!p || !(p->prop_flags & CPF_Parm) || p == fn->return_prop) continue;
        const auto& arg = args[i++];
        auto* to = parms + p->offset;
        switch (p->pk) {
        case PropKind::Object: case PropKind::Component: case PropKind::Class:
            std::memcpy(to, &arg.object, sizeof arg.object); break;
        case PropKind::Int: std::memcpy(to, &arg.number, sizeof arg.number); break;
        case PropKind::Byte: *to = uint8_t(arg.number); break;
        case PropKind::Bool: bool_set(p, to, arg.number != 0); break;
        case PropKind::Name: std::memcpy(to, &arg.name, sizeof arg.name); break;
        case PropKind::Float: std::memcpy(to, &arg.real, sizeof arg.real); break;
        case PropKind::Struct: write_input(apt::Value{p, to}, arg.input); break;
        default: break;
        }
    }
}

bool event_call(Runtime& r, Object* o, const char* name, const std::vector<Arg>& args, bool* result) {
    if (result) *result = false;
    if (!o) return false;
    if (r.impl().probe) {
        std::string what = name;
        for (const auto& arg : args)
            if (arg.kind == Arg::Key) {
                char text[96];
                std::snprintf(text, sizeof text, " %d %.9g %.9g %u ", int(arg.input.event), arg.input.delta, arg.input.dt, arg.input.modifiers);
                what += " " + names().str(arg.input.key) + text + names().str(arg.input.alias);
            }
        r.impl().given = &args;
        if (r.impl().probe(o, what, result)) return true;
    }
    return r.world.event_parms(
        o, name, [&](Function* fn, uint8_t* parms) { write_args(fn, parms, args); },
        [&](Function* fn, const uint8_t* parms) {
            if (result && fn->return_prop && fn->return_prop->pk == PropKind::Bool)
                *result = bool_get(fn->return_prop, parms + fn->return_prop->offset);
        });
}

bool delegate_call(Runtime& r, Object* o, const char* name, const std::vector<Arg>& args, bool* result) {
    if (result) *result = false;
    const auto bound = property_named(o, std::string("__") + name + "__Delegate")
                           .as<ScriptDelegate>(PropKind::Delegate);
    if (bound.function.none()) return false;
    return event_call(r, bound.object ? bound.object : o, names().str(bound.function).c_str(), args, result);
}

Object* owner_of_sequence(Runtime& r, Object* op) {
    for (auto* outer = op ? op->outer : nullptr; outer; outer = outer->outer)
        if (is_widget(r, outer) || outer->is_a(r.impl().scene_type)) return outer;
    return nullptr;
}

void event_variables(Runtime& r, Object* event) {  // UIEvent 16C
    auto* activator = r.world.get_object(event, "EventActivator");
    const auto number = [&](const char* name) { return apt::property(event, name).as<int32_t>(PropKind::Int); };
    put_all(event, "Activator", PropKind::Object, activator);  // 0x00e5fee0
    for (const char* name : {"Player Index", "Gamepad Id"})  // one pad, the one of the player
        put_all(event, name, PropKind::Int, number("PlayerIndex"));
    if (activator && r.world.get_object(event, "EventOwner") && event->is_a(r.impl().types.state_event) &&
        apt::is_a(activator, "UIState"))  // 0x00e60090
        put_all(event, "State", PropKind::Object, activator);
    if (apt::is_a(event, "UIEvent_TdOptionChanged")) {  // 0x0126c520
        put_all(event, "Old Index", PropKind::Int, number("PreviousIndex"));
        put_all(event, "New Index", PropKind::Int, number("CurrentIndex"));
    }
}

// UIEvent 194: 0x00e61070 asks, 0x00e6ca60 runs.
bool queue_operation(Runtime& r, Object* op) {
    auto* sequence = running_sequence(r, op);
    if (!sequence || find_in(sequence, "ActiveSequenceOps", op) >= 0) return false;
    queue(sequence, op, false);
    return true;
}

bool activate_event(Runtime& r, Object* event, int32_t player, Object* owner, Object* activator, bool now_wanted) {
    auto& w = r.world;
    const int32_t count = apt::property(event, "TriggerCount").as<int32_t>(PropKind::Int);
    const int32_t most = apt::property(event, "MaxTriggerCount").as<int32_t>(PropKind::Int);
    const float now = float(w.time());
    const float delay = w.get_float(event, "ReTriggerDelay");
    if (!owner || (most && count >= most)) return false;
    if (count && delay != 0.f && now - w.get_float(event, "ActivationTime") <= delay) return false;
    bool allowed = true;
    if (delegate_call(r, event, "AllowEventActivation", {player, owner, activator, now_wanted}, &allowed) && !allowed) return false;
    w.set_object(event, "EventOwner", owner);
    w.set_object(event, "EventActivator", activator);
    std::memcpy(writable(apt::property(event, "PlayerIndex")), &player, sizeof player);
    const int32_t next = count + 1;
    std::memcpy(writable(apt::property(event, "TriggerCount")), &next, sizeof next);
    w.set_bool(event, "bActive", true);
    w.set_float(event, "ActivationTime", now);
    event_call(r, event, "Activated", {});
    event_variables(r, event);
    raise_all(event);

    auto* sequence = running_sequence(r, event);
    if (!sequence) return false;
    if (!now_wanted) {
        queue(sequence, event, false);
        return true;
    }
    // What was waiting in the sequence comes after this event.
    std::vector<Object*> waiting;
    while (const int32_t n = apt::property(sequence, "ActiveSequenceOps").array().num) {
        waiting.insert(waiting.begin(), static_cast<Object**>(apt::property(sequence, "ActiveSequenceOps").array().data)[n - 1]);
        remove_at(sequence, "ActiveSequenceOps", n - 1);
    }
    queue(sequence, event, false);
    run(r, sequence, 0.f);
    for (auto* op : waiting) append(sequence, "ActiveSequenceOps", op);
    return true;
}

void fire(Runtime& r, Object* o, int32_t player, const Class* event, Object* activator, bool now) {
    if (r.impl().probe && r.impl().probe(o, names().str(event->name), nullptr)) return;
    for (auto* found : events_of(r, o, event)) activate_event(r, found, player, o, activator, now);
    for (auto* parent = parent_of(r, o); parent; parent = parent_of(r, parent))  // 0x00c5ee40
        for (auto* found : events_of(r, parent, event))
            if (r.world.get_bool(found, "bPropagateEvent")) activate_event(r, found, player, o, activator, now);
}

bool Runtime::fire(Object* widget, const char* event_class, int32_t player, Object* activator) {
    const auto* type = vm.linker().find_class(event_class);
    if (!type) return false;
    ui::fire(*this, widget, player, type, activator);
    return true;
}

// The sequences of a widget hang on the ones of its owner, so that nothing is left without a sequence above.
void make_events(Runtime& r, Object* o) {
    auto* provider = apt::property(o, "EventProvider").object();
    auto* container = provider ? apt::property(provider, "EventContainer").object() : nullptr;
    if (!container) return;
    Object* above = nullptr;  // 0x00c99ab0
    for (auto* parent = parent_of(r, o); parent && !above; parent = parent_of(r, parent))
        if (auto* its = apt::property(parent, "EventProvider").object()) above = apt::property(its, "EventContainer").object();
    r.world.set_object(container, "ParentSequence", above);
    const auto states = apt::property(o, "InactiveStates").array();
    for (int32_t i = 0; i < states.num; ++i)
        if (auto* state = static_cast<Object**>(states.data)[i])
            if (auto* sequence = apt::property(state, "StateSequence").object())
                r.world.set_object(sequence, "ParentSequence", container);
}

// USequence 158, 0x00e12300
void tick_sequence(Runtime& r, Object* sequence, float dt) {
    for (auto* above = sequence; above; above = apt::property(above, "ParentSequence").object())  // 0x00e06730
        if (!r.world.get_bool(above, "bEnabled")) return;
    auto& delayed = r.impl().delayed;
    std::vector<Delayed> due;
    for (size_t i = 0; i < delayed.size();) {
        if (delayed[i].sequence == sequence && (delayed[i].left -= dt) <= 0.f) {
            due.push_back(delayed[i]);
            delayed.erase(delayed.begin() + ptrdiff_t(i));
        } else ++i;
    }
    for (const auto& item : due) receive(r, sequence, item.from, {item.op, item.input}, false);
    run(r, sequence, dt);
}

// 0x0129ed00
bool level_event(Runtime& r, Name event) {
    auto* kismet = r.world.kismet();
    if (!kismet || !r.impl().player) return false;
    bool found = false;
    for (auto* op : kismet->remote_events(names().str(event))) {
        if (!r.world.get_bool(op, "bEnabled")) continue;
        kismet->check_activate(op, r.world.world_info(), r.world.get_object(r.impl().player, "Actor"), nullptr, false);
        found = true;
    }
    return found;
}

void action_class(Runtime& r, const char* path, const ActionOps& ops) { r.impl().action_tables[path] = ops; }

// UIAction_TdMainMenuStickCaptionAnimation 0x012820b0
bool caption_over(Runtime& r, Object* op, float) {
    const bool over = r.world.get_bool(op, "bIsDone");
    if (over) raise(op, "OutputLinks", 0);
    return over;
}

// 0x00c54330: where the scene client has the cursor. Nothing moves it without a mouse.
bool cursor_position(Runtime& r, int32_t& x, int32_t& y) {
    if (!r.client) return false;
    const auto* place = reinterpret_cast<const int32_t*>(apt::property(r.client, "MousePosition").data);
    x = place[0], y = place[1];
    return true;
}

uint32_t level_action(Runtime& r, Object* op) {
    const auto& ops = action_ops(r, op);
    if (!ops.activated) return 0;
    ops.activated(r, op);
    uint32_t outputs = 0;
    const auto links = apt::property(op, "OutputLinks").array();
    for (int32_t i = 0; i < links.num && i < 32; ++i) {
        const auto impulse = entry(op, "OutputLinks", i).field("bHasImpulse");
        if (!impulse.flag()) continue;
        outputs |= 1u << i;
        set_flag(impulse, false);
    }
    return outputs;
}

void add_actions(Runtime& r) {
    action_class(r, "Engine.UIAction_OpenScene", {open_scene_action});
    action_class(r, "Engine.UIAction_CloseScene", {close_scene_action});
    action_class(r, "TdGame.UIAction_TdMainMenuStickCaptionAnimation", {nullptr, caption_over});
    action_class(r, "Engine.SequenceAction", {call_handler});
    action_class(r, "Engine.UIAction", {action_activated});
    action_class(r, "Engine.SeqCond_CompareInt", {compare_int});
    action_class(r, "Engine.UIAction_ActivateState", {change_state});
    action_class(r, "Engine.UIAction_SetFocus", {set_focus_action});
    action_class(r, "Engine.UIAction_ActivateLevelEvent", {activate_level_event});
    add_data_actions(r);
}

}  // namespace amr::ui
