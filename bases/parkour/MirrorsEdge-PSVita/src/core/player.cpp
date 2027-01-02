// Local player creation and PlayerTick (player.h).
#include "player.h"

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <variant>

#include "linker.h"
#include "kismet.h"
#include "matinee.h"
#include "me_world.h"
#include "props.h"
#include "world.h"
#include "detmath.h"
#include "movement.h"

namespace amr {

bool LocalPlayer::forget_unloaded_objects(const ObjectSet& removed) {
    bool lost = false;
    for (Object** held : {&object_, &controller_, &input_}) {
        if (*held && removed.count(*held)) { *held = nullptr; lost = true; }
    }
    if (lost) {
        if (input_ && input_->props) {
            for (Name key : pressed_keys_)
                update_input_key_level(input_, key, InputKeyEvent::Released);
        }
        pressed_keys_.clear();
        left_click_ = false;
        context_down_ = false;
        // Physical keys still down must be pressed again on the next world or
        // replacement LocalPlayer.
        live_held_mask_ = 0;
        live_blocked_mask_ = kLivePadAllButtons;
        world_.require_live_key_rearm(kLivePadAllButtons);
    }
    if (camera_ && removed.count(camera_)) camera_ = nullptr;
    return lost;
}

namespace {

// The axes the input device writes on the script PlayerInput object. The order
// matches the P_GET family of PlayerInput, and the names are the ones
// Engine.PlayerInput.PlayerInput and AlicePlayerInput.PlayerInput read.
const char* const kAxes[] = {"aBaseY", "aStrafe", "aTurn", "aLookUp",
                             "aUp",   "aMouseX", "aMouseY"};
// The accumulators UPlayerInput clears before it runs the script event: the
// cooked PlayerInput adds into aForward/aStrafe (AlicePlayerInput.PlayerInput
// uses +=) and multiplies the raw axes into aTurn/aLookUp.
const char* const kFrameAxes[] = {"aBaseX", "aBaseY", "aBaseZ", "aForward", "aStrafe",
                                  "aTurn",  "aLookUp", "aUp",     "aMouseX",  "aMouseY"};

Property* prop_on(Object* o, const char* name) {
    return o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
}

float get_float_on(Object* o, const char* name) {
    Property* p = prop_on(o, name);
    float v = 0.f;
    if (p && p->pk == PropKind::Float && o->props) std::memcpy(&v, o->props + p->offset, 4);
    return v;
}

void set_float_on(Object* o, const char* name, float v) {
    Property* p = prop_on(o, name);
    if (p && p->pk == PropKind::Float && o->props) std::memcpy(o->props + p->offset, &v, 4);
}

int32_t get_int_on(Object* o, const char* name) {
    Property* p = prop_on(o, name);
    int32_t v = 0;
    if (p && p->pk == PropKind::Int && o->props) std::memcpy(&v, o->props + p->offset, 4);
    return v;
}

void set_object_on(Object* o, const char* name, Object* v) {
    Property* p = prop_on(o, name);
    if (p && (p->pk == PropKind::Object || p->pk == PropKind::Component) && o->props)
        store_reference(o, p->offset, v);
}

Object* get_object_on(Object* o, const char* name) {
    Property* p = prop_on(o, name);
    Object* v = nullptr;
    if (p && (p->pk == PropKind::Object || p->pk == PropKind::Component) && o->props)
        std::memcpy(&v, o->props + p->offset, sizeof v);
    return v;
}

void fill_dt(Function* fn, uint8_t* parms, const void* arg) {
    for (Property* p : fn->own_props)
        if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Float) {
            std::memcpy(parms + p->offset, arg, 4);
            return;
        }
}

}  // namespace

namespace {
bool script_console_exec(World& world, Object* receiver, std::string_view command, bool* ok = nullptr) {
    if (!receiver || !receiver->props) return false;
    if (receiver->is_a(world.actor_class()) && !world.is_live(receiver)) return false;
    std::istringstream input{std::string(command)};
    std::string token;
    if (!(input >> token)) return false;
    const auto* function = world.vm().find_function(receiver, names().make(token));
    if (!function || !(function->func_flags & FUNC_Exec)) return false;
    using Arg = std::pair<const Property*, std::variant<int32_t, float, bool>>;
    std::vector<Arg> args;
    for (auto* property : function->own_props) {
        if (!(property->prop_flags & CPF_Parm) || (property->prop_flags & CPF_ReturnParm)) continue;
        if (!(input >> token)) {
            if (property->prop_flags & CPF_OptionalParm) break;
            return false;
        }
        if (property->pk == PropKind::Int) {
            int32_t n = 0;
            const auto v = std::from_chars(token.data(), token.data() + token.size(), n);
            if (v.ec != std::errc{} || v.ptr != token.data() + token.size()) return false;
            args.emplace_back(property, n);
        } else if (property->pk == PropKind::Float) {
            char* end = nullptr;
            errno = 0;
            const float n = std::strtof(token.c_str(), &end);
            if (errno || end != token.c_str() + token.size() || !std::isfinite(n)) return false;
            args.emplace_back(property, n);
        } else if (property->pk == PropKind::Bool) {
            const auto v = names().make(token);
            if (v == names().make("true") || token == "1") args.emplace_back(property, true);
            else if (v == names().make("false") || token == "0") args.emplace_back(property, false);
            else return false;
        } else {
            // Additional reflected console types can be qualified separately.
            return false;
        }
    }
    const bool dispatched = world.event_parms(receiver, names().str(function->name).c_str(),
        [&](Function*, uint8_t* parms) {
            for (const auto& [p, value] : args) {
                if (auto* n = std::get_if<int32_t>(&value)) put_int(parms + p->offset, *n);
                else if (auto* f = std::get_if<float>(&value)) put_float(parms + p->offset, *f);
                else bool_set(p, parms + p->offset, std::get<bool>(value));
            }
        });
    if (ok) *ok = dispatched;
    if (dispatched && world.kismet() && world.kismet()->trace_enabled())
        world.kismet()->trace_line("f" + std::to_string(world.frame()) + " exec " +
                                   std::string(command) + " -> " + function->path());
    // A selected exec handler does not fall through to a second object.
    return true;
}

std::string_view trim_binding(std::string_view s) {
    const auto first = s.find_first_not_of(" \t");
    if (first == std::string_view::npos) return {};
    return s.substr(first, s.find_last_not_of(" \t") - first + 1);
}

// Keep linker object order. Do not select by active-action order, export
// number, or the cheat manager's separate CurrentMatinee reference.
std::vector<Object*> playing_matinees(World& world, Object* controller, bool require_ui) {
    std::vector<Object*> selected;
    if (!world.get_bool(controller, "bCinematicMode")) return selected;
    const auto* cls = world.linker().find_class("Engine.SeqAct_Interp");
    if (!cls) return selected;
    for (auto* object : world.linker().objects()) {
        if (!object || object->kind != ObjKind::Object || !object->props || !object->is_a(cls) ||
            (object->flags & (RF_ClassDefaultObject | RF_ArchetypeObject))) continue;
        if (!world.get_bool(object, "bIsPlaying") || !world.get_bool(object, "bIsSkippable") ||
            (require_ui && !world.get_bool(object, "bShowSkipUI"))) continue;
        selected.push_back(object);
        if (require_ui) break;
    }
    return selected;
}

bool local_player_exec(World& world, Object* controller, std::string_view command) {
    if (!world.local_player() || world.local_player()->controller() != controller) return false;
    command = trim_binding(command);
    const auto split = command.find_first_of(" \t");
    if (names().make(std::string(command.substr(0, split))) != names().make("CANCELALICEGAMEMATINEE"))
        return false;
    const std::string threshold_arg(split == command.npos ? std::string_view{} : command.substr(split + 1));
    const float threshold = std::strtof(threshold_arg.c_str(), nullptr);
    auto* kismet = world.kismet();
    if (kismet && kismet->matinee())
        for (auto* op : playing_matinees(world, controller, false)) {
            kismet->matinee()->advance_for_skip(op, threshold);
        }
    return true;
}

// `gameplay_only` (live pad clauses) never reaches the CheatManager: a cooked
// gameplay verb must not resolve to a cheat of the same name.
bool player_script_exec_except(World& world, Object* controller, std::string_view command,
                               const Object* already_tried, bool gameplay_only = false,
                               bool* ok = nullptr) {
    if (!world.get_object(controller, "Player")) return false;
    if (local_player_exec(world, controller, command)) {
        if (ok) *ok = true;
        return true;
    }
    auto* pawn = world.get_object(controller, "Pawn");
    auto* cheats = gameplay_only ? nullptr : world.get_object(controller, "CheatManager");
    for (auto* receiver : {world.get_object(controller, "PlayerInput"), controller, pawn,
                           world.get_object(pawn, "InvManager"), world.get_object(pawn, "Weapon"),
                           world.get_object(controller, "myHUD"), world.get_object(world.world_info(), "Game"),
                           cheats})
        if (receiver != already_tried &&
            script_console_exec(world, receiver, command, ok)) return true;
    return false;
}
}  // namespace

bool player_script_exec(World& world, Object* controller, std::string_view command) {
    return player_script_exec_except(world, controller, command, nullptr);
}

void native_should_show_skip_ui(Vm& vm, Frame& frame, Object* controller, uint8_t* result) {
    Object* scratch = nullptr;
    auto* out = vm.get_ref(frame, reinterpret_cast<uint8_t*>(&scratch));
    vm.finish(frame);
    const auto selected = vm.world ? playing_matinees(*vm.world, controller, true) : std::vector<Object*>{};
    if (!selected.empty()) put_object(out, selected.front());
    if (result) put_bool(result, !selected.empty());
}

bool LocalPlayer::input_key(Name key, InputKeyPhase phase) {
    return run_binding(key, phase, nullptr);
}

bool LocalPlayer::run_binding(Name key, InputKeyPhase phase, BindingRun* run) {
    if (!input_ || !input_->props || phase == InputKeyPhase::Repeat) return false;
    // The device supplies edges. Track held keys without requiring an
    // observed press for an explicit release (e.g. TV-0055's single events).
    if (phase == InputKeyPhase::Pressed) {
        if (std::find(pressed_keys_.begin(), pressed_keys_.end(), key) == pressed_keys_.end())
            pressed_keys_.push_back(key);
    } else {
        pressed_keys_.erase(std::remove(pressed_keys_.begin(), pressed_keys_.end(), key), pressed_keys_.end());
    }
    auto* prop = prop_on(input_, "Bindings");
    auto* inner = prop_inner(prop);
    auto* type = prop_struct_type(inner);
    std::string commands;
    if (prop && prop->pk == PropKind::Array && type) {
        auto* name = type->find_prop(names().make("Name"));
        auto* command = type->find_prop(names().make("Command"));
        auto* control = type->find_prop(names().make("Control"));
        auto* shift = type->find_prop(names().make("Shift"));
        auto* alt = type->find_prop(names().make("Alt"));
        const auto& bindings = *reinterpret_cast<const ScriptArray*>(input_->props + prop->offset);
        const auto stride = prop_element_stride(inner);
        for (int i = bindings.num; bindings.data && stride > 0 && name && command && i-- > 0;) {
            const auto* data = static_cast<const uint8_t*>(bindings.data) + size_t(i) * stride;
            Name bound;
            std::memcpy(&bound, data + name->offset, sizeof bound);
            // These are unmodified key samples. Modified bindings don't match.
            if (bound != key || (control && bool_get(control, data + control->offset)) ||
                (shift && bool_get(shift, data + shift->offset)) ||
                (alt && bool_get(alt, data + alt->offset))) continue;
            commands = str_get(*reinterpret_cast<const ScriptArray*>(data + command->offset));
            break;
        }
    }
    // A skip hint responds to a fresh press. The legacy input_key path also
    // checks CheatManager.CurrentMatinee; the live filtered path never touches
    // CheatManager and suppresses notifyInputKey when every pressed clause on
    // the binding is rejected.
    bool allow_notify = phase == InputKeyPhase::Pressed;
    if (allow_notify && run) {
        bool saw_pressed_clause = false;
        bool saw_allowed_clause = false;
        std::string_view scan(commands);
        while (!scan.empty()) {
            const auto bar = scan.find('|');
            auto clause = trim_binding(scan.substr(0, bar));
            scan = bar == scan.npos ? std::string_view{} : scan.substr(bar + 1);
            const auto split = clause.find_first_of(" \t");
            const bool on_release = names().make(std::string(clause.substr(0, split))) == names().make("OnRelease");
            if (on_release) continue;
            if (clause.empty()) continue;
            saw_pressed_clause = true;
            if (live_pad_clause_allowed(clause)) { saw_allowed_clause = true; break; }
        }
        allow_notify = (!saw_pressed_clause || saw_allowed_clause) &&
                       world_.get_bool(controller_, "bCinematicMode");
    } else if (allow_notify) {
        allow_notify = world_.get_bool(controller_, "bCinematicMode") ||
                       get_object_on(get_object_on(controller_, "CheatManager"), "CurrentMatinee") != nullptr;
    }
    if (allow_notify)
        world_.event_parms(controller_, "notifyInputKey", [&](Function* fn, uint8_t* parms) {
            for (auto* p : fn->own_props) {
                if (!(p->prop_flags & CPF_Parm)) continue;
                auto* out = parms + p->offset;
                if (p->name == names().make("Key")) put_name(out, key);
                else if (p->name == names().make("Event"))
                    put_byte(out, 0);
                else if (p->name == names().make("AmountDepressed"))
                    put_float(out, 1.f);
                else if (p->name == names().make("bGamepad"))
                    bool_set(p, out, names().str(key).rfind("XboxTypeS_", 0) == 0);
            }
        });
    bool handled = false;
    std::string_view rest(commands);
    while (!rest.empty()) {
        auto bar = rest.find('|');
        auto clause = trim_binding(rest.substr(0, bar));
        rest = bar == rest.npos ? std::string_view{} : rest.substr(bar + 1);
        const auto split = clause.find_first_of(" \t");
        const bool on_release = names().make(std::string(clause.substr(0, split))) == names().make("OnRelease");
        if (on_release) clause = split == clause.npos ? std::string_view{} : trim_binding(clause.substr(split));
        if (clause.empty() || on_release != (phase == InputKeyPhase::Released)) continue;
        if (!run) {
            handled |= script_console_exec(world_, input_, clause) ||
                       player_script_exec_except(world_, controller_, clause, input_);
            continue;
        }
        if (!live_pad_clause_allowed(clause)) {
            ++run->rejected;
            continue;
        }
        bool ok = false;
        const bool selected = script_console_exec(world_, input_, clause, &ok) ||
                              player_script_exec_except(world_, controller_, clause, input_, true, &ok);
        handled |= selected;
        const auto verb_end = clause.find_first_of(" \t");
        if (!run->observe.none() && names().make(std::string(clause.substr(0, verb_end))) == run->observe) {
            run->observed |= selected;
            run->observed_ok |= selected && ok;
        }
    }
    if (run) run->handled = handled;
    return handled;
}

LocalPlayer::LocalPlayer(World& world, Vm& vm) : world_(world), vm_(vm) {}

LocalPlayer::~LocalPlayer() {
    if (live_pad_) set_pawn_native_braking(get_object_on(controller_, "Pawn"), false);
    world_.detach_local_player(this);
}

Object* LocalPlayer::make_object(std::string* why) {
    auto fail = [&](const char* m) {
        if (why) *why = m;
        return nullptr;
    };
    if (object_) return object_;
    Class* cls = vm_.linker().find_class("Engine.LocalPlayer");
    if (!cls || cls->intrinsic || !cls->cdo) return fail("Engine.LocalPlayer is not a usable class");
    object_ = vm_.new_object(cls, world_.game_engine(), names().make("LocalPlayer_0"));
    if (!object_) return fail("could not create Engine.LocalPlayer");
    set_object_on(object_, "Outer", world_.game_engine());
    return object_;
}

bool LocalPlayer::create(Object* controller, std::string* why) {
    auto fail = [&](const char* m) {
        if (why) *why = m;
        return false;
    };
    if (!controller) return fail("no PlayerController");
    if (controller_) return fail("the local player already exists");
    if (!make_object(why)) return false;
    const auto* cls = object_->cls;

    // ULocalPlayer defaults: the controller link, the network speed the login
    // path reads (GameInfo.PostLogin asks Player.CurrentNetSpeed) and the
    // controller id the input system uses for player 0.
    set_object_on(object_, "Actor", controller);
    int32_t net_speed = get_int_on(object_, "ConfiguredLanSpeed");
    if (net_speed <= 0) net_speed = get_int_on(cls->cdo, "ConfiguredLanSpeed");
    if (net_speed <= 0) net_speed = 1000000;
    Property* cs = prop_on(object_, "CurrentNetSpeed");
    if (cs && cs->pk == PropKind::Int)
        std::memcpy(object_->props + cs->offset, &net_speed, 4);
    Property* cid = prop_on(object_, "ControllerId");
    if (cid && cid->pk == PropKind::Int) {
        int32_t zero = 0;
        std::memcpy(object_->props + cid->offset, &zero, 4);
    }
    if (vm_.me_state) me_give_screen_effects(world_, vm_, object_);
    set_object_on(controller, "Player", object_);
    controller_ = controller;

    // The two events the engine's local-player spawn calls on the controller.
    // InitInputSystem asserts PlayerInput == None and creates it; the camera is
    // spawned separately from it in this build (Engine.PlayerController.
    // SpawnPlayerCamera), and RestartPlayer needs it before SpawnDefaultPawnFor.
    if (!world_.event(controller_, "InitInputSystem"))
        return fail("PlayerController.InitInputSystem is missing");
    input_ = get_object_on(controller_, "PlayerInput");
    if (!input_) return fail("InitInputSystem did not create a PlayerInput");
    if (input_->name.none()) input_->name = names().make("PlayerInput");
    // The local input methods read the controller through reflected Outer.
    set_object_on(input_, "Outer", controller_);
    if (!world_.event(controller_, "SpawnPlayerCamera"))
        return fail("PlayerController.SpawnPlayerCamera is missing");
    camera_ = get_object_on(controller_, "PlayerCamera");
    if (!camera_) return fail("SpawnPlayerCamera did not create a PlayerCamera");

    world_.set_local_player(this);
    live_blocked_mask_ |= world_.take_live_key_rearm() & kLivePadAllButtons;
    // 00b93616: the last thing that SetPlayer does. Its script makes the stores of the player, which reads the profile,
    // and OnProfileReadComplete then gives every option to the game. Without the services there is no profile to read.
    if (world_.get_object(world_.game_engine(), "OnlineSubsystem")) {
        world_.event(controller_, "ReceivedPlayer");
        // The profile comes before the store of the buttons is there, and that store is what tells of new bindings.
        if (auto* state = vm_.me_state; state && state->input) {
            state->input->bind(input_);
            if (state->hud) state->hud->set_shoulders_swapped(state->input->shoulders_swapped());
        }
    }
    return true;
}

namespace {

ScriptArray* pressed_keys(Object* input) {
    auto* p = prop_on(input, "PressedKeys");
    const auto* inner = p && p->pk == PropKind::Array ? prop_inner(p) : nullptr;
    return inner && inner->pk == PropKind::Name && input->props
        ? reinterpret_cast<ScriptArray*>(input->props + p->offset) : nullptr;
}

int32_t pressed_key_index(const ScriptArray& keys, Name key) {
    const auto* values = static_cast<const Name*>(keys.data);
    for (int32_t i = 0; i < keys.num; ++i)
        if (values[i] == key) return i;
    return -1;
}

}  // namespace

bool input_key_is_down(Object* input, Name key) {
    const auto* keys = pressed_keys(input);
    return keys && pressed_key_index(*keys, key) >= 0;
}

bool update_input_key_level(Object* input, Name key, InputKeyEvent event) {
    auto* keys = pressed_keys(input);
    if (!keys || event == InputKeyEvent::Repeat) return true;
    const auto index = pressed_key_index(*keys, key);
    if (event == InputKeyEvent::Pressed) {
        if (index >= 0) return false;
        array_resize(*keys, keys->num + 1, sizeof(Name));
        static_cast<Name*>(keys->data)[keys->num - 1] = key;
    } else if (index >= 0) {
        auto* values = static_cast<Name*>(keys->data);
        std::memmove(values + index, values + index + 1, size_t(keys->num - index - 1) * sizeof(Name));
        array_resize(*keys, keys->num - 1, sizeof(Name));
    }
    return true;
}

void LocalPlayer::set_axis(const char* axis, float value) {
    if (!input_ || !axis) return;
    for (const char* name : kAxes)
        if (!std::strcmp(axis, name)) {
            set_float_on(input_, name, value);
            return;
        }
}

void LocalPlayer::set_axis(const char* axis, PadBindingAxis binding) {
    if (!input_ || !axis) return;
    if (vm_.me_state) {
        auto& raw = vm_.me_state->stick_axes;
        // kAxes pairs forward/strafe and turn/look. Recompute the pair
        // from raw samples so the result is independent of write order.
        for (size_t i = 0; i < raw.size(); ++i) {
            if (std::strcmp(axis, kAxes[i])) continue;
            raw[i] = binding.raw;
            const size_t base = i & ~size_t(1);
            const auto stick = base ? me_stick(raw[base], raw[base + 1]) : me_walk_stick(raw[0], raw[1]);
            set_float_on(input_, kAxes[base], stick[0]);
            set_float_on(input_, kAxes[base + 1], stick[1]);
            return;
        }
    }
    set_axis(axis, float(binding));
}

float LocalPlayer::axis(const char* axis) const {
    if (!input_ || !axis) return 0.f;
    for (const char* name : kAxes)
        if (!std::strcmp(axis, name)) return get_float_on(input_, name);
    return 0.f;
}

LocalInputSample LocalPlayer::sample_input() const {
    LocalInputSample sample;
    for (size_t i = 0; i < sample.axes.size(); ++i) sample.axes[i] = axis(kAxes[i]);
    sample.context_down = context_down_;
    return sample;
}

ContextActionResult LocalPlayer::apply_input(const LocalInputSample& sample) {
    for (size_t i = 0; i < sample.axes.size(); ++i) set_axis(kAxes[i], sample.axes[i]);
    return set_context_button(sample.context_down);
}

void LocalPlayer::begin_frame() {
    if (!input_) return;
    if (vm_.me_state) vm_.me_state->stick_axes = {};
    for (const char* name : kFrameAxes) set_float_on(input_, name, 0.f);
}

ContextActionResult LocalPlayer::set_context_button(bool down) {
    ContextActionResult result;
    result.pressed = down;
    if (!world_.is_live(controller_)) return result;
    result.accepted = true;
    result.changed = down != context_down_;
    context_down_ = down;
    if (!result.changed || !down || world_.ui().runtime().captures()) return result;
    // World::event resolves the active PlayerController state. A successful
    // call can return early at a cooked property gate; never rescue it with Use
    // or direct Kismet activation.
    result.dispatched = true;
    result.script_ok = world_.event(controller_, "StartContextAction");
    Object* pawn = get_object_on(controller_, "Pawn");
    Object* context = get_object_on(pawn, "CurrentContextActor");
    Property* started = prop_on(context, "bContextActionStarted");
    result.context_started = started && started->pk == PropKind::Bool && context->props &&
                             bool_get(started, context->props + started->offset);
    return result;
}

void LocalPlayer::sync_camera() {
    if (!camera_ || !camera_->props || !controller_) return;
    Property* cc = prop_on(camera_, "CameraCache");
    if (!cc || cc->pk != PropKind::Struct || !cc->ref) return;
    Struct* cache = static_cast<Struct*>(cc->ref);
    Property* povp = cache->find_prop(names().make("POV"));
    if (!povp || povp->pk != PropKind::Struct || !povp->ref) return;
    Struct* pov = static_cast<Struct*>(povp->ref);
    uint8_t* base = camera_->props + cc->offset + povp->offset;
    Object* pawn = get_object_on(controller_, "Pawn");
    if (pawn) {
        Vec3 loc = world_.get_vec(pawn, "Location");
        loc.z += world_.get_float(pawn, "EyeHeight");
        if (Property* p = pov->find_prop(names().make("Location")))
            if (p->pk == PropKind::Struct) std::memcpy(base + p->offset, &loc, sizeof loc);
    }
    // The view rotates with the controller's control rotation (the engine's
    // camera modifiers would add the third-person offsets). ProjectInputToCamera-
    // Space zeroes pitch and roll, so only the yaw matters for movement.
    {
        Rot3 rot = world_.get_rot(controller_, "Rotation");
        if (!is_first_person_view(vm_, controller_)) rot.pitch = 0;
        rot.roll = 0;
        if (Property* p = pov->find_prop(names().make("Rotation")))
            if (p->pk == PropKind::Struct) std::memcpy(base + p->offset, &rot, sizeof rot);
    }
    if (Property* p = pov->find_prop(names().make("FOV"))) {
        if (p->pk == PropKind::Float) {
            float fov = get_float_on(camera_, "DefaultFOV");
            // Headless W1 keeps the camera's authored pawn lens when the
            // native Camera initialization supplied no default FOV.
            if (world_.sphinx_service() && !(fov > 1.f && fov < 179.f)) {
                fov = get_float_on(pawn, "AliceCameraFOV");
                if (!(fov > 1.f && fov < 179.f)) fov = get_float_on(controller_, "FOVAngle");
            }
            std::memcpy(base + p->offset, &fov, 4);
        }
    }
}

namespace {
// UpdateAccel deliberately cancels translation for a stationary fast turn.
// The native turn/root-rotation pass is not otherwise simulated, and
// UpdateDeltaRotation cannot turn either, since it receives zero accel. The
// original's stopped turn commits the input yaw in one game update (CR guest
// snapshots) rather than using RotationRate. This is the same game rule for a
// live pad and for headless input ranges: without it an input tape could only
// move Alice along her current facing. The controller/view rotation and the
// cancelled acceleration stay; the next cooked UpdateAccel releases
// translation on its own.
void commit_stopped_fast_turn(World& world, Object* controller, Object* input, Object* pawn) {
    if (!controller || !input || !pawn || !pawn->props || !world.is_live(pawn)) return;
    if (world.get_byte(pawn, "Physics") != 1) return;
    for (const char* flag : {"bTargetingModeActive", "bIsHoldingPOIButton", "bCinematicMode"})
        if (world.get_bool(controller, flag)) return;
    for (const char* flag : {"bIsTurning", "bIsBraking", "bAutoSnappingToLedge"})
        if (world.get_bool(pawn, flag)) return;
    const Vec3 velocity = world.get_vec(pawn, "Velocity");
    const Vec3 accel = world.get_vec(pawn, "Acceleration");
    if (velocity.x != 0.f || velocity.y != 0.f || accel.x != 0.f || accel.y != 0.f) return;
    const Vec3 vector = world.get_vec(input, "InputVector");
    const float angle = get_float_on(controller, "AngleBetweenInputAndPlayer");
    const float threshold = get_float_on(pawn, "AngleToFastTurn");
    if (vector.x * vector.x + vector.y * vector.y <= 1.f || !(threshold > 0.f) || !(std::fabs(angle) > threshold))
        return;
    Rot3 rot = world.get_rot(pawn, "Rotation");
    rot.yaw = int(detmath::atan2(vector.y, vector.x) * (65536.f / 6.283185307179586f));
    world.set_rot(pawn, "Rotation", rot);
}
}  // namespace

void LocalPlayer::tick(float dt) {
    if (!controller_) return;
    // The PC camera owns its cache, including pitch and the animated eye.
    // The headless fallback would replace it with last tick's control yaw.
    if (!live_pad_ && !vm_.me_state) sync_camera();
    ++ticks_;
    world_.event(controller_, "PlayerTick", fill_dt, &dt);
    commit_stopped_fast_turn(world_, controller_, input_, get_object_on(controller_, "Pawn"));
    if (!vm_.me_state) update_camera(dt);
}

void LocalPlayer::update_camera(float dt) {
    if (!controller_) return;
    if (live_pad_ || vm_.me_state) {
        if (!world_.event(camera_, "UpdateCamera", fill_dt, &dt) && vm_.me_state && world_.event_errors().empty())
            throw VmError{"missing PC camera update"};
    } else if (is_first_person_view(vm_, controller_)) sync_camera();
}

PadBindingAxis pad_binding_axis(int value, bool invert, float deadzone, float speed) {
    // Normalize the two halves separately: 0 and 255 both reach full travel.
    float v = float(value - 128) / (value < 128 ? 128.f : 127.f);
    return {invert ? -v : v, deadzone, speed};
}

void shape_look_stick(int& rx, int& ry, float sensitivity, bool invert_y) {
    // Default settings already reach me_stick unchanged. Avoid quantizing
    // diagonals twice and doing extra square roots in the frame loop.
    if (sensitivity == 1.f && !invert_y) return;
    // Match me_stick's 15% radial deadzone, scale the active deflection by
    // sensitivity, and encode back into bytes so me_stick recovers the scaled
    // radial pair without clipping diagonals or jumping past a 30% band.
    constexpr float deadzone = .15f;
    const float x = pad_binding_axis(rx, false, 0).raw;
    const float y = pad_binding_axis(ry, invert_y, 0).raw;
    const auto stick = me_stick(x, y);
    const float sx = stick[0] * sensitivity;
    const float sy = stick[1] * sensitivity;
    const float mag = std::sqrt(sx * sx + sy * sy);
    if (mag <= 1e-6f) {
        rx = ry = 128;
        return;
    }
    const float clamped = std::min(mag, 1.f);
    const float encoded = deadzone + (1.f - deadzone) * clamped;
    const float scale = encoded / mag;
    const float ex = std::clamp(sx * scale, -1.f, 1.f);
    const float ey = std::clamp(sy * scale, -1.f, 1.f);
    rx = std::clamp(128 + int(std::lround((ex < 0.f ? 128.f : 127.f) * ex)), 0, 255);
    ry = std::clamp(128 + int(std::lround((ey < 0.f ? 128.f : 127.f) * ey)), 0, 255);
}

PadBindingAxis::operator float() const {
    if (std::fabs(raw) <= deadzone) return 0.f;
    return std::copysign((std::fabs(raw) - deadzone) / (1.f - deadzone), raw) * speed;
}

bool parse_pad_script(const std::string& text, std::vector<PadSample>* out, std::string* why) {
    std::vector<PadSample> rows;
    std::istringstream file(text);
    std::string line;
    int n = 0;
    while (std::getline(file, line)) {
        ++n;
        line = line.substr(0, line.find('#'));
        std::istringstream in(line);
        in >> std::ws;
        if (in.eof()) continue;
        PadSample row;
        int context;
        std::string mask, extra;
        bool ok = bool(in >> row.dt >> row.lx >> row.ly >> row.rx >> row.ry >> context);
        if (ok && (in >> mask)) {
            // Optional 7th column: a LivePadButton mask, decimal or 0x hex.
            const bool hex = mask.size() > 2 && mask[0] == '0' && (mask[1] == 'x' || mask[1] == 'X');
            const char* first = mask.data() + (hex ? 2 : 0);
            const char* last = mask.data() + mask.size();
            const auto parsed = std::from_chars(first, last, row.buttons, hex ? 16 : 10);
            ok = parsed.ec == std::errc{} && parsed.ptr == last && !(row.buttons & ~kLivePadAllButtons) &&
                 !(in >> extra);
        }
        if (!ok || !std::isfinite(row.dt) || row.dt < 1.f/240.f ||
            row.dt > .1f || row.lx < 0 || row.lx > 255 || row.ly < 0 || row.ly > 255 ||
            row.rx < 0 || row.rx > 255 || row.ry < 0 || row.ry > 255 ||
            (context != 0 && context != 1)) {
            if (why) *why = "line " + std::to_string(n) +
                ": expected dt[1/240..0.1] lx ly rx ry[0..255] context[0|1] [buttons mask]";
            return false;
        }
        row.context_down = context != 0;
        rows.push_back(row);
    }
    if (rows.empty()) { if (why) *why = "empty pad script"; return false; }
    *out = std::move(rows);
    return true;
}

ContextActionResult LocalPlayer::apply_pad(const PadSample& sample) {
    if (!live_pad_) {
        live_pad_ = true;
        Object* pawn = get_object_on(controller_, "Pawn");
        set_pawn_native_braking(pawn, true);
        // Checkpoint restoration selects London's mesh but the native
        // SwitchAliceArcheTypePointer pass is absent. Restore its authored
        // locomotion caps for live input too (original guest: run 400, walk150).
        if (world_.get_bool(pawn, "bInLondon")) {
            Object* archetype = world_.linker().find("CHAR_ArcheTypes.Archetype_AliceLondon");
            if (archetype && archetype->props) {
                pawn->archetype = archetype;
                vm_.note_lifetime(pawn);
            }
            for (const char* field : {"MaxRunningSpeed", "MaxWalkingSpeed"}) {
                const float value = get_float_on(archetype, field);
                if (value > 0.f) set_float_on(pawn, field, value);
            }
        }
        Property* vt = prop_on(camera_, "ViewTarget");
        if (vt && vt->ref) {
            Property* target = static_cast<Struct*>(vt->ref)->find_prop(names().make("Target"));
            if (target) store_reference(camera_, vt->offset + target->offset, pawn);
        }
        world_.set_name(camera_, "CameraStyle", names().make("ThirdPerson"));
        world_.event(pawn, "ResetAliceCameraProperties");
        if (world_.get_bool(pawn, "bInLondon")) {
            // Original L1 checkpoint/profile observation (CR): style 1, HFOV70.
            // Apply after the reset, which reinstates the spawn camera settings.
            world_.set_byte(pawn, "CamBehaviorStyle", 1);
            set_float_on(pawn, "AliceCameraFOV", 70.f);
        }
        set_float_on(camera_, "DefaultFOV", get_float_on(pawn, "AliceCameraFOV"));
        sync_camera();
        // Build the initial POV before the first camera-relative PlayerMove.
        float zero = 0.f;
        world_.event(camera_, "UpdateCamera", fill_dt, &zero);
    }
    // Xe-AliceInput.ini's XboxTypeS bindings feed these axes. The cooked
    // AlicePlayerInput copies them into RawJoy*; writing RawJoy* is discarded.
    set_axis("aBaseY", pad_binding_axis(sample.ly, true, .3f));
    set_axis("aStrafe", pad_binding_axis(sample.lx, false, .3f));
    set_axis("aTurn", pad_binding_axis(sample.rx, false, .2f));
    // Device Y is down-positive; cooked LookUpScale=-250 supplies the inversion.
    set_axis("aLookUp", pad_binding_axis(sample.ry, false, .2f, .8f));
    // One edge tracker for every button: Square is the context press and L3
    // the Select key, so neither legacy adapter fires alongside it.
    uint32_t held = sample.buttons & kLivePadAllButtons;
    if (sample.context_down) held |= kLivePadSquare;
    if (sample.left_click) held |= kLivePadSelect;
    // A physical release re-arms a blocked key on either path.
    live_blocked_mask_ &= held;
    if (use_live_buttons_ || sample.buttons || live_held_mask_) {
        // A press the legacy adapters already delivered is not delivered again.
        if (context_down_ && !(live_held_mask_ & kLivePadSquare)) live_blocked_mask_ |= kLivePadSquare;
        if (left_click_) {
            live_held_mask_ |= kLivePadSelect;
            left_click_ = false;
        }
        return apply_live_keys(held, true).context;
    }
    if (left_click_ != sample.left_click) {
        left_click_ = sample.left_click;
        const auto key = names().make("XboxTypeS_LeftThumbstick");
        if (!world_.ui().runtime().captures())
            input_key(key, left_click_ ? InputKeyPhase::Pressed : InputKeyPhase::Released);
        else if (!left_click_)
            pressed_keys_.erase(std::remove(pressed_keys_.begin(), pressed_keys_.end(), key), pressed_keys_.end());
    }
    return set_context_button(sample.context_down);
}

namespace {
struct LiveKeyBinding {
    uint32_t button;
    const char* key;
};
// Council mapping of the Vita buttons onto the cooked Xbox bindings.
constexpr LiveKeyBinding kLiveKeys[] = {
    {kLivePadCross, "XboxTypeS_A"},
    {kLivePadSquare, "XboxTypeS_X"},
    {kLivePadCircle, "XboxTypeS_RightShoulder"},
    {kLivePadTriangle, "XboxTypeS_LeftShoulder"},
    {kLivePadL, "XboxTypeS_LeftTrigger"},
    {kLivePadR, "XboxTypeS_RightTrigger"},
    {kLivePadDpadDown, "XboxTypeS_B"},
    {kLivePadDpadLeft, "XboxTypeS_RightThumbstick"},
    {kLivePadDpadRight, "XboxTypeS_Y"},
    {kLivePadDpadUp, "XboxTypeS_DPad_Up"},
    {kLivePadSelect, "XboxTypeS_LeftThumbstick"},
};

// Every verb the shipped Xe-AliceInput.ini binds on the mapped keys' winning
// (last) entries, minus debug ones. Not here, so refused: XboxTypeS_Back's
// togglephysicsmode, the RightThumbstick `On <button>` debug chords (Bugit,
// togglephysicsmode, ToggleGhost, StatUnitAndStatFPS), and every console,
// cheat or quit command (ghost, fly, walk, slomo, exit, quit, obj, mem, set,
// viewmode, shot, quicksave, open, disconnect, ...).
constexpr const char* kLiveClauseVerbs[] = {
    // XboxTypeS_A
    "Jump", "JumpButtonReleased", "CycleFloatInputA", "TriggerBlock", "TurretCannonFire",
    "EjectAliceFromCannon", "DropCarried", "use", "push", "LaunchFromJumpPad", "QuitFPS",
    "ToggleSonar", "MoveBlockPieceA", "DiscardWatch", "FireGiantWeapon",
    // XboxTypeS_X
    "ShootPinball", "ChargePinballCannon", "SwimTurnBack180", "BoostRoll", "PickUpActor", "Pickup",
    "VorpalBladeFirePress", "VorpalBladeFireRelease", "StartContextAction", "interactInLondonX",
    "InteractBlockPiece",
    // XboxTypeS_RightShoulder
    "SwitchEmotion", "TriggerDodge", "CycleFloatInputRB",
    // XboxTypeS_LeftShoulder
    "ChangeShrinkingMode", "UnShrinking", "TiggerSprint",
    // XboxTypeS_LeftTrigger
    "TogglePOI", "ChangeCameraMode",
    // XboxTypeS_RightTrigger
    "SwimAttack", "RangeWeaponFirePress", "RangeWeaponFireRelease", "Button",
    // XboxTypeS_B
    "StartClockBombContextAction", "TurretMineFire", "CloneButtonPressed", "CloneButtonReleased",
    "GiantStompOnButtonB", "ExitFromCannon", "OnEndUpgradeUI", "HeadSwitchEject", "MoveBlockPieceB",
    // XboxTypeS_RightThumbstick (its `On <button>` clauses are debug chords)
    "EnterFPSByRS",
    // XboxTypeS_Y
    "GiantStomp", "HobbyHorseFirePress", "HobbyHorseFireRelease",
    // XboxTypeS_DPad_Up
    "TryToSwitchRangeWeapon",
    // XboxTypeS_LeftThumbstick
    "ToggleCloseFollowCamera", "TriggerHysteria",
};

bool same_ascii_nocase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c; };
        if (lower(a[i]) != lower(b[i])) return false;
    }
    return true;
}
}  // namespace

const char* live_pad_button_key(uint32_t button) {
    for (const auto& entry : kLiveKeys)
        if (entry.button == button) return entry.key;
    return nullptr;
}

bool live_pad_clause_allowed(std::string_view clause) {
    clause = trim_binding(clause);
    auto split = clause.find_first_of(" \t");
    if (same_ascii_nocase(clause.substr(0, split), "OnRelease")) {
        clause = split == clause.npos ? std::string_view{} : trim_binding(clause.substr(split));
        split = clause.find_first_of(" \t");
    }
    const auto verb = clause.substr(0, split);
    if (verb.empty()) return false;
    for (const char* allowed : kLiveClauseVerbs)
        if (same_ascii_nocase(verb, allowed)) return true;
    return false;
}

void LocalPlayer::live_key_edge(uint32_t button, bool down, LiveKeysResult* result) {
    const Name key = names().make(live_pad_button_key(button));
    const auto phase = down ? InputKeyPhase::Pressed : InputKeyPhase::Released;
    // PressedKeys first: the cooked handlers (held Float, Shrink) read the level.
    update_input_key_level(input_, key, down ? InputKeyEvent::Pressed : InputKeyEvent::Released);
    BindingRun run;
    if (button == kLivePadSquare) run.observe = names().make("StartContextAction");
    run_binding(key, phase, &run);
    if (down) {
        live_held_mask_ |= button;
        result->pressed |= button;
    } else {
        live_held_mask_ &= ~button;
        result->released |= button;
    }
    if (run.handled) result->handled |= button;
    result->rejected_clauses += run.rejected;
    if (button != kLivePadSquare) return;
    auto& context = result->context;
    context.changed = true;
    context.pressed = down;
    if (!down || !run.observed) return;
    context.dispatched = true;
    context.script_ok = run.observed_ok;
    Object* pawn = get_object_on(controller_, "Pawn");
    Object* actor = get_object_on(pawn, "CurrentContextActor");
    Property* started = prop_on(actor, "bContextActionStarted");
    context.context_started = started && started->pk == PropKind::Bool && actor->props &&
                              bool_get(started, actor->props + started->offset);
}

LiveKeysResult LocalPlayer::apply_live_keys(uint32_t held, bool gameplay_active) {
    LiveKeysResult result;
    held &= kLivePadAllButtons;
    result.context.pressed = (held & kLivePadSquare) != 0;
    if (!world_.is_live(controller_) || !input_ || !input_->props) {
        release_live_keys();
        live_blocked_mask_ &= held;
        result.blocked = live_blocked_mask_;
        context_down_ = result.context.pressed;
        return result;
    }
    result.accepted = result.context.accepted = true;
    const auto& ui = world_.ui().runtime();
    result.active = gameplay_active && !ui.captures() && !ui.gameplay_paused();
    // A physical release re-arms a key; anything down while inactive must be
    // released before it can press again (no ghost press after a menu).
    live_blocked_mask_ &= held;
    if (!result.active) live_blocked_mask_ |= held;
    const uint32_t want = result.active ? held & ~live_blocked_mask_ : 0;
    const uint32_t released = live_held_mask_ & ~want;
    const uint32_t pressed = want & ~live_held_mask_;
    for (const auto& entry : kLiveKeys)
        if (released & entry.button) live_key_edge(entry.button, false, &result);
    for (const auto& entry : kLiveKeys)
        if (pressed & entry.button) live_key_edge(entry.button, true, &result);
    result.held = live_held_mask_;
    result.blocked = live_blocked_mask_;
    // Keep the legacy context adapter level in step with the physical key.
    context_down_ = result.context.pressed;
    return result;
}

void LocalPlayer::release_live_keys() {
    const bool live = world_.is_live(controller_) && input_ && input_->props;
    LiveKeysResult scratch;
    for (const auto& entry : kLiveKeys) {
        if (!(live_held_mask_ & entry.button)) continue;
        if (live) {
            live_key_edge(entry.button, false, &scratch);
            continue;
        }
        const Name key = names().make(entry.key);
        if (input_ && input_->props) update_input_key_level(input_, key, InputKeyEvent::Released);
        pressed_keys_.erase(std::remove(pressed_keys_.begin(), pressed_keys_.end(), key), pressed_keys_.end());
    }
    live_held_mask_ = 0;
    // Pruned to the physically held set by the next sample.
    live_blocked_mask_ = kLivePadAllButtons;
}

bool is_first_person_view(Vm& vm, Object* controller) {
    if (!controller || !controller->is_a(vm.linker().find_class("AliceGame.AlicePlayerController")))
        return false;
    const auto* state = vm.current_state_frame(controller);
    const Name first_person{names().find("FirstPersonView")};
    return !first_person.none() && state && state->state && state->state->name == first_person;
}

static bool read_pov(Object* camera, const char* holder, PlayerCameraPOV* out) {
    if (!out) return false;
    *out = {};
    if (!camera) return false;
    out->usual_fov = get_float_on(camera, "DefaultFOV");
    Property* cc = prop_on(camera, holder);
    if (!cc || !cc->ref || !camera->props) return false;
    Property* pp = static_cast<Struct*>(cc->ref)->find_prop(names().make("POV"));
    if (!pp || !pp->ref) return false;
    Struct* st = static_cast<Struct*>(pp->ref);
    const uint8_t* data = camera->props + cc->offset + pp->offset;
    auto copy = [&](const char* name, void* dest, size_t size) {
        Property* p = st->find_prop(names().make(name));
        if (!p || size_t(p->size()) < size) return false;
        std::memcpy(dest, data + p->offset, size);
        return true;
    };
    copy("FOV", &out->fov, sizeof out->fov);
    return copy("Location", &out->location, sizeof out->location) &&
           copy("Rotation", &out->rotation, sizeof out->rotation);
}

bool read_camera_cache(Object* camera, PlayerCameraPOV* out) { return read_pov(camera, "CameraCache", out); }
bool read_view_target(Object* camera, PlayerCameraPOV* out) { return read_pov(camera, "ViewTarget", out); }

bool LocalPlayer::camera_pov(PlayerCameraPOV* out) const {
    return read_camera_cache(camera_, out) && out->fov > 1.f && out->fov < 179.f && std::isfinite(out->location.x) &&
        std::isfinite(out->location.y) && std::isfinite(out->location.z);
}

std::string LocalPlayer::pad_diagnostic(int frame, const PadSample& s) const {
    char line[768];
    PlayerCameraPOV pov;
    camera_pov(&pov);
    std::snprintf(line, sizeof line,
        "pad f%d %.9g %d %d %d %d %d axes forward/strafe/turn/look %.6g %.6g %.6g %.6g raw %.6g %.6g %.6g %.6g camera (%.3f %.3f %.3f) rot (%d %d %d) fov %.3f",
        frame, double(s.dt), s.lx,s.ly,s.rx,s.ry,int(s.context_down),
        double(get_float_on(input_, "aForward")),double(axis("aStrafe")),double(axis("aTurn")),double(axis("aLookUp")),
        double(get_float_on(input_, "RawJoyUp")),double(get_float_on(input_, "RawJoyRight")),
        double(get_float_on(input_, "RawJoyLookRight")),double(get_float_on(input_, "RawJoyLookUp")),
        double(pov.location.x),double(pov.location.y),double(pov.location.z),
        pov.rotation.pitch,pov.rotation.yaw,pov.rotation.roll,double(pov.fov));
    std::string result = line;
    Object* pawn = get_object_on(controller_, "Pawn");
    for (auto* o : {controller_, pawn}) {
        for (const char* name : {"bIsHoldingPOIButton", "AngleToFastTurn", "bIsTurning", "bIsBraking", "bTurningWhileRunning", "bAutoSnappingToLedge", "AngleBetweenInputAndPlayer", "AngleThresholdToCancelAccel"}) {
            Property* p = prop_on(o, name);
            if (!p) continue;
            result += " " + std::string(name) + "=" + (p->pk == PropKind::Bool ?
                std::to_string(bool_get(p, o->props + p->offset)) : std::to_string(get_float_on(o, name)));
        }
    }
    Vec3 input = world_.get_vec(input_, "InputVector");
    char extra[160];
    std::snprintf(extra, sizeof extra, " input=(%.3f %.3f %.3f)", double(input.x), double(input.y), double(input.z));
    result += extra;
    if (Object* p = get_object_on(controller_, "Pawn")) {
        const PawnMovementInfo& m = pawn_movement_info(p);
        char contact[512];
        std::snprintf(contact, sizeof contact, " wall %s tri %d at %.3f normal (%.3f %.3f %.3f) actor %s comp %s",
                      collision_source_name(m.last_wall_source), int(m.last_wall_triangle),
                      double(m.last_wall_time), double(m.last_wall_normal.x),
                      double(m.last_wall_normal.y), double(m.last_wall_normal.z),
                      m.last_wall_actor ? m.last_wall_actor->path().c_str() : "-",
                      m.last_wall_component ? m.last_wall_component->path().c_str() : "-");
        result += contact;
    }
    return result;
}

}  // namespace amr
