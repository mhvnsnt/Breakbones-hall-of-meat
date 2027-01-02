#include "ui_bridge.h"

#include <algorithm>
#include <cctype>
#include <cstring>

#include "config.h"
#include "kismet.h"
#include "player.h"
#include "props.h"
#include "world.h"

namespace amr {
namespace {

const char* key_names[] = {
    "XboxTypeS_A", "XboxTypeS_B", "XboxTypeS_Start", "XboxTypeS_Back",
    "XboxTypeS_DPad_Left", "XboxTypeS_DPad_Right", "XboxTypeS_DPad_Up", "XboxTypeS_DPad_Down",
    "Gamepad_LeftStick_Left", "Gamepad_LeftStick_Right", "Gamepad_LeftStick_Up", "Gamepad_LeftStick_Down",
    "Gamepad_RightStick_Left", "Gamepad_RightStick_Right", "Gamepad_RightStick_Up", "Gamepad_RightStick_Down",
    "XboxTypeS_LeftShoulder", "XboxTypeS_RightShoulder", "XboxTypeS_LeftTrigger",
    "XboxTypeS_RightTrigger", "XboxTypeS_Y", "XboxTypeS_X"
};
static_assert(std::size(key_names) == unsigned(UiButton::Count));

int key_code(std::string name) {
    for (char& ch : name) ch = char(std::toupper(static_cast<unsigned char>(ch)));
    if (name.size() == 1) return static_cast<unsigned char>(name.front());
    constexpr std::pair<std::string_view, int> named[] = {
        {"ENTER", 13}, {"ESCAPE", 27}, {"BACKSPACE", 8}, {"HOME", 36},
        {"LEFT", 37}, {"UP", 38}, {"RIGHT", 39}, {"DOWN", 40},
        {"SPACEBAR", 32}, {"TAB", 9}
    };
    for (const auto& entry : named) if (name == entry.first) return entry.second;
    return 0;
}

UiValue read_value(const Property* p, const uint8_t* data) {
    data += p->offset;
    switch (p->pk) {
    case PropKind::Bool: return bool_get(p, data);
    case PropKind::Int: { int32_t n; std::memcpy(&n, data, sizeof n); return n; }
    case PropKind::Float: { float n; std::memcpy(&n, data, sizeof n); return n; }
    case PropKind::Byte: return int32_t(*data);
    case PropKind::Str: return str_get(*reinterpret_cast<const ScriptArray*>(data));
    default: return {};
    }
}

void write_value(Property* p, uint8_t* data, const UiValue& value) {
    data += p->offset;
    switch (p->pk) {
    case PropKind::Bool:
        if (const auto* b = std::get_if<bool>(&value)) bool_set(p, data, *b);
        break;
    case PropKind::Int:
        if (const auto* n = std::get_if<int32_t>(&value)) std::memcpy(data, n, sizeof *n);
        break;
    case PropKind::Float:
        if (const auto* n = std::get_if<float>(&value)) std::memcpy(data, n, sizeof *n);
        break;
    case PropKind::Str:
        if (const auto* s = std::get_if<std::string>(&value))
            str_set(*reinterpret_cast<ScriptArray*>(data), *s);
        break;
    default: break;
    }
}

} // namespace

UiValue ui_argument(const Property* property, const uint8_t* data, int index) {
    if (!property || property->pk != PropKind::Array || !data) return {};
    const auto& array = *reinterpret_cast<const ScriptArray*>(data);
    const Property* inner = prop_inner(property);
    Struct* s = inner ? prop_struct_type(inner) : nullptr;
    if (!s || !array.data || index < 0 || index >= array.num) return {};
    data = static_cast<const uint8_t*>(array.data) + index * prop_element_stride(inner);
    Property* type = s->find_prop(names().make("Type"));
    if (!type || type->pk != PropKind::Byte) return {};
    // ASValue's AS_Undefined, AS_Boolean, AS_Number, AS_String.
    const char* field = nullptr;
    switch (data[type->offset]) {
    case 1: field = "B"; break;
    case 2: field = "N"; break;
    case 3: field = "S"; break;
    default: return {};
    }
    Property* value = s->find_prop(names().make(field));
    return value ? read_value(value, data) : UiValue{};
}

bool ui_movie_player(World& world, Object* movie) {
    return movie && movie->cls && world.prop_of(movie, "MovieInfo");
}

UiAsset ui_movie_asset(World& world, Object* movie) {
    if (!movie) return UiAsset::Unknown;
    // A movie player names its SwfMovie in MovieInfo. Kismet's
    // GFxAction_OpenMovie names the SwfMovie itself, and its cooked UI package
    // can be an unresolved import; the base name identifies the movie.
    Object* info = ui_movie_player(world, movie) ? world.get_object(movie, "MovieInfo") : movie;
    if (!info) return UiAsset::Unknown;
    const auto exact = ui_asset(names().str(info->name));
    return exact != UiAsset::Unknown ? exact : ui_asset(names().str(Name{info->name.index, 0}));
}

UiBridge::UiBridge(World& world) : world_(world),
    runtime_([this](auto id, auto channel, auto name, auto args) {
        return dispatch(id, channel, name, args);
    }, [this](const char* text) { world_.note_once(text); }) {}

UiMovie UiBridge::find(Object* movie) const {
    auto it = ids_.find(movie);
    return it == ids_.end() ? 0 : it->second;
}

Object* UiBridge::movie(UiMovie id) const {
    return id < objects_.size() ? objects_[id] : nullptr;
}

bool UiBridge::open(Object* object, bool start_paused) {
    const UiAsset asset = ui_movie_asset(world_, object);
    if (asset == UiAsset::Unknown) return false;
    auto [it, inserted] = ids_.emplace(object, UiMovie(objects_.size()));
    if (inserted) objects_.push_back(object);
    const UiMovie id = it->second;
    if (!runtime_.open(id, asset, false, false, object->path())) return false;
    if (start_paused) runtime_.pause(id, true);
    return true;
}

bool UiBridge::close(Object* object) { return runtime_.close(find(object)); }

void UiBridge::focus(Object* object, bool focused, bool capture) {
    runtime_.focus(find(object), focused, capture);
}

void UiBridge::pause(Object* object, bool paused) { runtime_.pause(find(object), paused); }

bool UiBridge::movie_command(Object* movie, const char* command, std::string argument) {
    return runtime_.movie_command(find(movie), command, std::move(argument));
}

bool UiBridge::set_variable(Object* object, std::string_view name, int32_t value) {
    return runtime_.set_variable(find(object), name, value);
}

bool UiBridge::invoke(Object* object, std::string_view method, const UiValue& arg,
                      const UiValue& second) {
    const bool handled = runtime_.invoke(find(object), method, arg, second);
    if (handled && world_.kismet() && world_.kismet()->trace_enabled()) {
        const auto name = method.substr(0, 6) == "_root." ? method.substr(6) : method;
        if (name == "HysteriaReady" || name == "CancelHysteriaReady" || name == "HysteriaInto" ||
            name == "HysteriaOut" || name == "CancelHysteriaCount") {
            std::string text = "HUD " + std::string(name);
            if (const auto* value = std::get_if<int32_t>(&arg)) text += " " + std::to_string(*value);
            if (const auto* value = std::get_if<float>(&arg)) text += " " + std::to_string(*value);
            world_.kismet()->trace_line(text);
        }
    }
    return handled;
}

Object* UiBridge::focused() const { return movie(runtime_.focused()); }

void UiBridge::remove(const ObjectSet& removed) {
    // Visit registration order so a bulk unload has a deterministic trace.
    for (UiMovie id = 1; id < objects_.size(); ++id) {
        Object* object = movie(id);
        if (!object || (!removed.count(object) &&
                        !removed.count(world_.get_object(object, "MovieInfo")))) continue;
        runtime_.close(id);
        ids_.erase(object);
        objects_[id] = nullptr;
    }
}

void UiBridge::configure(const ConfigDb& config) {
    if (const auto* input = config.file_for_config("Input"))
        if (const auto* map = input->section("GFxUI.KeyMap"))
            for (size_t i = 0; i < keymap_.size(); ++i)
                if (const auto* value = map->find(key_names[i])) keymap_[i] = key_code(value->value);
    for (const auto& file : config.files) {
        const auto day = file.name.find_last_of('.');
        if (day == std::string::npos) continue;
        std::string language = file.name.substr(day + 1);
        for (char& ch : language) ch = char(std::toupper(static_cast<unsigned char>(ch)));
        if (language == "INT" || language == "DEU" || language == "FRA" ||
            language == "ESN" || language == "ITA") {
            language_ = std::move(language);
            break;
        }
    }
}

bool UiBridge::has_journal() const {
    Object* game = world_.get_object(world_.world_info(), "Game");
    return find(world_.get_object(game, "inGameMenu")) != 0;
}

void UiBridge::set_timed_kismet_text(uint8_t kind, std::string text, float duration) {
    auto& label = kind == 3 ? kismet_chapter_card_ : kismet_tutorial_;
    auto& expiry = kind == 3 ? chapter_card_expiry_ : tutorial_expiry_;
    label = std::move(text);
    expiry = !label.empty() && duration > 0 ? world_.time() + duration : 0;
}

void UiBridge::tick() {
    if (tutorial_expiry_ > 0 && world_.time() >= tutorial_expiry_) {
        kismet_tutorial_.clear();
        tutorial_expiry_ = 0;
    }
    if (chapter_card_expiry_ > 0 && world_.time() >= chapter_card_expiry_) {
        kismet_chapter_card_.clear();
        chapter_card_expiry_ = 0;
    }
    runtime_.tick();
    const uint32_t changes = previous_buttons_ ^ buttons_;
    previous_buttons_ = buttons_;
    if (!changes) return;
    const auto start = ui_button(UiButton::Start);
    if ((changes & buttons_ & start) && !runtime_.captures() && has_journal()) {
        Object* game = world_.get_object(world_.world_info(), "Game");
        Object* active = focused();
        if (!active || active == world_.get_object(game, "inGameMenu") ||
            ui_movie_asset(world_, active) == UiAsset::Hud) {
            // The cooked controller owns the ordered gates, subtitle, focus,
            // HUD and Bink operations.
            if (auto* player = world_.local_player())
                world_.event(player->controller(), "ShowJournalMenu");
            return;
        }
    }
    if (!runtime_.focused()) return;
    for (unsigned i = 0; i < keymap_.size(); ++i) {
        const uint32_t bit = 1u << i;
        if ((changes & bit) && keymap_[i])
            runtime_.key((buttons_ & bit) ? UiEdge::Down : UiEdge::Up, keymap_[i]);
    }
}

UiValue UiBridge::dispatch(UiMovie id, UiChannel channel, const char* name,
                           std::initializer_list<UiValue> args) {
    Object* source = movie(id);
    if (!source) return {};
    if (channel == UiChannel::Command) {
        if (args.size() != 1) return false;
        const auto* arg = std::get_if<std::string>(args.begin());
        if (!arg) return false;
        Object* handler = world_.get_object(source, "FSCmdHandler");
        if (handler && (!handler->cls || handler->cls->path() != "GFxUI.GFxFSCmdHandler_Kismet")) {
            bool accepted = false;
            world_.event_parms(handler, "FSCommand", [&](Function* fn, uint8_t* data) {
                unsigned i = 0;
                for (Property* p : fn->own_props) {
                    if (!(p->prop_flags & CPF_Parm) || (p->prop_flags & CPF_ReturnParm)) continue;
                    if (i == 0 && p->pk == PropKind::Object)
                        std::memcpy(data + p->offset, &source, sizeof source);
                    if (i == 1) write_value(p, data, std::string(name));
                    if (i == 2) write_value(p, data, *arg);
                    ++i;
                }
            }, [&](Function* fn, const uint8_t* data) {
                if (fn->return_prop) accepted = bool_get(fn->return_prop, data + fn->return_prop->offset);
            }, true);
            if (accepted) return true;
        }
        return world_.kismet() && world_.kismet()->ui_command(source, name, *arg);
    }
    Object* target = world_.get_object(source, "ExternalInterface");
    if (!target || std::string_view(name) == "close") target = source;
    if (ui_movie_asset(world_, source) == UiAsset::Title &&
        std::string_view(name) == "HaveLastCheckpointFile") {
        if (!world_.checkpoint_available)
            world_.note_once("Title Continue is disabled until persistent checkpoint storage is available");
        return world_.checkpoint_available;
    }
    UiValue result;
    world_.event_parms(target, name, [&](Function* fn, uint8_t* data) {
        auto arg = args.begin();
        for (Property* p : fn->own_props) {
            if (arg == args.end()) break;
            if (!(p->prop_flags & CPF_Parm) || (p->prop_flags & CPF_ReturnParm)) continue;
            write_value(p, data, *arg++);
        }
    }, [&](Function* fn, const uint8_t* data) {
        if (fn->return_prop) result = read_value(fn->return_prop, data);
    }, true);
    return result;
}

} // namespace amr
