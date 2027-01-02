// The native functions of the scripts that belong to scenes, states, focus, events and positions.
#include <algorithm>

#include "core/config.h"
#include "core/me_world.h"
#include "core/player.h"
#include "core/ui/base.h"
#include "core/ui/loading_words.h"

namespace amr::ui {

const ConfigKey* engine_setting(Runtime& r, const char* section, const char* key) {
    const auto* config = r.world.game_config();
    const auto* file = config ? config->file_for_config("Engine") : nullptr;
    const auto* list = file ? file->section(section) : nullptr;
    return list ? list->find(key) : nullptr;
}

namespace {

Runtime* running = nullptr;


int32_t player_or_best(Vm& vm, Frame& f, Object* self) {
    const int32_t player = vm.get_int(f);
    return vm.last_parm_given() ? player : best_player(*running, self);
}
bool flag_or(Vm& vm, Frame& f, bool otherwise) {
    const bool on = vm.get_bool(f);
    return vm.last_parm_given() ? on : otherwise;
}
Object** object_out(Vm& vm, Frame& f, Object** spare) {
    auto* at = vm.get_ref(f, reinterpret_cast<uint8_t*>(spare));
    return at ? reinterpret_cast<Object**>(at) : spare;
}

// ---- Engine.UIScreenObject ----

// 0x00adccf0
void ActivateState(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    auto* state = vm.get_object(f);
    const int32_t player = vm.get_int(f);
    vm.finish(f);
    const bool done = running->ops(self).activate_state(*running, self, state, player);
    if (out) put_bool(out, done);
}
// 0x00adcd90
void DeactivateState(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    auto* state = vm.get_object(f);
    const int32_t player = vm.get_int(f);
    vm.finish(f);
    const bool done = running->ops(self).deactivate_state(*running, self, state, player);
    if (out) put_bool(out, done);
}
using StateChange = bool (*)(Runtime&, Object*, const Class*, int32_t, Object**);
// 0x00c59bc0, 0x00c59da0
template<StateChange Change> void ChangeStateByClass(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    auto* type = static_cast<Class*>(vm.get_object(f));
    const int32_t player = vm.get_int(f);
    Object* spare = nullptr;
    auto** which = object_out(vm, f, &spare);
    vm.finish(f);
    Object* found = nullptr;
    const bool done = Change(*running, self, type, player, &found);
    if (done) *which = found;
    if (out) put_bool(out, done);
}
// The end of three functions: the state, and its place in the stack for the script (0x00c59870).
void answer_state(Vm& vm, Frame& f, Object* self, uint8_t* out, const Class* type, int32_t player, bool owners) {
    int32_t spare = 0;
    auto* index = reinterpret_cast<int32_t*>(vm.get_ref(f, reinterpret_cast<uint8_t*>(&spare)));
    vm.finish(f);
    auto* state = active_state(self, type, player);
    if (state && index) {
        const auto stack = apt::property(self, "StateStack").array();
        for (int32_t i = 0; i < stack.num; ++i)
            if (static_cast<Object**>(stack.data)[i] == state) *index = i;
    }
    if (out) put_bool(out, state && (!owners || enabled(*running, self, player, true)));
}
// 0x00c598f0
void HasActiveStateOfClass(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    const auto* type = static_cast<Class*>(vm.get_object(f));
    const int32_t player = vm.get_int(f);
    answer_state(vm, f, self, out, type, player, false);
}
// 0x00c63650: no widget is enabled below one that is not (0x00c5a050, asked with 1)
void IsEnabled(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    const int32_t player = player_or_best(vm, f, self);
    answer_state(vm, f, self, out, running->impl().types.enabled, player, true);
}
// 0x00c63770
void IsFocused(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    const int32_t player = player_or_best(vm, f, self);
    answer_state(vm, f, self, out, running->impl().types.focused, player, false);
}
// 0x00adcbd0
void SetEnabled(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    const bool on = vm.get_bool(f);
    const int32_t player = player_or_best(vm, f, self);
    vm.finish(f);
    const bool done = running->ops(self).set_enabled(*running, self, on, player);
    if (out) put_bool(out, done);
}
// 0x00c5f4b0, 0x00c5fe00, 0x012685c0, 0x012686e0
void CanAcceptFocus(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    const int32_t player = player_or_best(vm, f, self);
    vm.finish(f);
    if (out) put_bool(out, running->ops(self).can_accept_focus(*running, self, player));
}
// 0x00add4e0
void SetFocus(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    auto* sender = vm.get_object(f);
    const int32_t player = player_or_best(vm, f, self);
    vm.finish(f);
    const bool done = running->ops(self).set_focus(*running, self, sender, player);
    if (out) put_bool(out, done);
}
// 0x00add580
void SetFocusToChild(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    auto* child = vm.get_object(f);
    const int32_t player = player_or_best(vm, f, self);
    vm.finish(f);
    const bool done = running->ops(self).set_focus_to_child(*running, self, child, player);
    if (out) put_bool(out, done);
}
// 0x00add630
void KillFocus(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    auto* sender = vm.get_object(f);
    const int32_t player = player_or_best(vm, f, self);
    vm.finish(f);
    const bool done = running->ops(self).kill_focus(*running, self, sender, player);
    if (out) put_bool(out, done);
}
// 0x00c5a2d0
void GetFocusedControl(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    const bool deep = vm.get_bool(f);
    const int32_t player = player_or_best(vm, f, self);
    vm.finish(f);
    if (out) put_object(out, focused_control(self, deep, player));
}
// 0x00c59160
void FindChild(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    const Name tag = vm.get_name(f);
    const bool deep = vm.get_bool(f);
    vm.finish(f);
    if (out) put_object(out, find_child(*running, self, tag, deep));
}
bool child_of_class(Object* o, const Class* type, bool deep) {  // UIScreenObject.ContainsChildOfClass
    for (int32_t i = 0; i < children_of(*running, o).num; ++i) {
        auto* child = child_of(*running, o, i);
        if (child && (child->is_a(type) || (deep && child_of_class(child, type, true)))) return true;
    }
    return false;
}
// 0x00c593b0
void ContainsChildOfClass(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    auto* type = static_cast<Class*>(vm.get_object(f));
    const bool deep = flag_or(vm, f, true);
    vm.finish(f);
    if (out) put_bool(out, type && child_of_class(self, type, deep));
}
// 0x00c59e90
void FindEventsOfClass(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    auto* type = static_cast<Class*>(vm.get_object(f));
    ScriptArray spare{};
    auto* list = reinterpret_cast<ScriptArray*>(vm.get_ref(f, reinterpret_cast<uint8_t*>(&spare)));
    auto* state = vm.get_object(f);
    const bool exact = vm.get_bool(f);
    vm.finish(f);
    if (!type || !list) return;
    for (auto* event : events_of(*running, self, type, state)) {
        if (exact && event->cls != type) continue;
        array_resize(*list, list->num + 1, sizeof(Object*));
        static_cast<Object**>(list->data)[list->num - 1] = event;
    }
    if (list == &spare) array_resize(spare, 0, sizeof(Object*));
}
// 0x00c6c750
void ActivateEventByClass(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    const int32_t player = vm.get_int(f);
    auto* type = static_cast<Class*>(vm.get_object(f));
    auto* activator = vm.get_object(f);
    const bool now = vm.get_bool(f);
    ScriptArray outputs{}, events{};
    vm.get_ref(f, reinterpret_cast<uint8_t*>(&outputs));
    vm.get_ref(f, reinterpret_cast<uint8_t*>(&events));
    vm.finish(f);
    if (type) fire(*running, self, player, type, activator, now);
}
// 0x00c54a60
void GetActivePlayerCount(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.finish(f);
    if (out) put_int(out, player_count(*running));
}
// 0x00c5f0b0
void GetBestPlayerIndex(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.finish(f);
    if (out) put_int(out, best_player(*running, self));
}
// 0x00c58f90
void GetPlayerOwner(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    const int32_t player = vm.get_int(f);
    vm.finish(f);
    auto* owner = running->impl().player;
    if (player > 0) owner = nullptr;
    if (out) put_object(out, owner);
}
// 0x00c73db0
void GetPosition(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    const auto face = Face(vm.get_byte(f));
    auto scale = Scale(vm.get_byte(f));
    if (!vm.last_parm_given()) scale = Scale::None;
    const bool zero_origin = vm.get_bool(f);
    const bool no_padding = vm.get_bool(f);
    vm.finish(f);
    if (out) put_float(out, face < FaceCount ? get_position(*running, self, face, scale, zero_origin, no_padding) : 0.f);
}
// 0x00adc310
void InitializeObject(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    auto* scene = vm.get_object(f);
    auto* owner = vm.get_object(f);
    vm.finish(f);
    running->ops(self).initialize(*running, self, scene, owner);
}
// 0x00c30bd0, 0x00c55410
void PlaySceneSound(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    const Name cue = vm.get_name(f);
    const int32_t player = vm.get_int(f);
    vm.finish(f);
    const bool known = running->sound(cue, player);
    if (out) put_bool(out, known);
}
// 0x00c54850
void RequestSceneUpdate(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    uint32_t what = 0;
    for (const uint32_t flag : {uint32_t(Runtime::Docking), uint32_t(Runtime::Positions), uint32_t(Runtime::Navigation),
                                uint32_t(Runtime::Styles)})
        if (vm.get_bool(f)) what |= flag;
    vm.finish(f);
    running->request(self, what);
}

// ---- scenes and their client ----

void IsSceneActive(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    const bool top = vm.get_bool(f);
    vm.finish(f);
    const auto list = apt::property(running->client, "ActiveScenes").array();
    const bool on = top ? list.num && static_cast<Object**>(list.data)[list.num - 1] == self : scene_active(*running, self);
    if (out) put_bool(out, on);
}
// 0x00c5f630
void GetPreviousScene(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    const bool same_player = flag_or(vm, f, true);
    vm.finish(f);
    const auto list = apt::property(running->client, "ActiveScenes").array();
    auto** scenes = static_cast<Object**>(list.data);
    int32_t at = 0;
    while (at < list.num && scenes[at] != self) ++at;
    Object* found = nullptr;
    while (!found && --at >= 0)
        if (scenes[at] && (!same_player || running->world.get_object(scenes[at], "PlayerOwner") ==
                                               running->world.get_object(self, "PlayerOwner"))) found = scenes[at];
    if (out) put_object(out, found);
}
// 0x0129d1b0
void WorldOfInterface(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.finish(f);
    if (out) put_object(out, running->world.world_info());
}
// 0x00c1e710
void OpenScene(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    auto* scene = vm.get_object(f);
    vm.get_object(f);  // the player: there is one
    Object* spare = nullptr;
    auto** opened = object_out(vm, f, &spare);
    vm.finish(f);
    Object* made = nullptr;
    const bool done = running->open(scene, 0, &made);
    *opened = made;
    if (out) put_bool(out, done);
}
void InitializeScene(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    auto* scene = vm.get_object(f);
    auto* player = vm.get_object(f);
    Object* spare = nullptr;
    auto** opened = object_out(vm, f, &spare);
    vm.finish(f);
    auto* made = initialize_scene(*running, scene, player);
    if (made) *opened = made;
    if (out) put_bool(out, made != nullptr);
}
void CloseScene(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    auto* scene = vm.get_object(f);
    vm.finish(f);
    const bool done = running->close(scene);
    if (out) put_bool(out, done);
}
void OpenDiskAccessScene(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    auto* scene = vm.get_object(f);
    Object* spare = nullptr;
    auto** opened = object_out(vm, f, &spare);
    vm.finish(f);
    const bool done = open_disk_scene(*running, scene, opened);
    if (out) put_bool(out, done);
}
void CloseDiskAccessScene(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.finish(f);
    const bool done = close_disk_scene(*running);
    if (out) put_bool(out, done);
}
void FindSceneByTag(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    const Name tag = vm.get_name(f);
    auto* player = vm.get_object(f);
    vm.finish(f);
    if (out) put_object(out, scene_by_tag(*running, tag, player));
}

// 0x00c1e880
void IsUIActive(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    const int32_t flags = vm.get_int(f);  // none given: 0, and the answer is no
    vm.finish(f);
    if (out) put_bool(out, interface_active(*running, uint32_t(flags)));
}
// 0x00c1edb0
void CanUnpauseInternalUI(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.finish(f);
    if (out) put_bool(out, !interface_active(*running, 4));
}
// 0x00adb4c0, 0x01198740, 0x011988b0
void Nothing(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.finish(f);  // the mouse cursor of the PC
}
// 0x00adb3e0
void RequestInputProcessingUpdate(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.finish(f);
    running->impl().input_due = true;
}

// 0x00c54580. Its scene is only asked when there is no scene client.
void GetCursorPosition(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    int32_t spare[2] = {};
    auto* x = reinterpret_cast<int32_t*>(vm.get_ref(f, reinterpret_cast<uint8_t*>(&spare[0])));
    auto* y = reinterpret_cast<int32_t*>(vm.get_ref(f, reinterpret_cast<uint8_t*>(&spare[1])));
    vm.get_object(f);
    vm.finish(f);
    const bool known = cursor_position(*running, *x, *y);
    if (out) put_bool(out, known);
}

void GetSceneClient(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.finish(f);
    if (out) put_object(out, running->client);
}
void GetCurrentUIController(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.finish(f);
    if (out) put_object(out, running->interaction);
}
// 0x00c30a90, and 0x00c30b30 the other way: one player with the first pad
void PlayerIndexOfPad(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    const int32_t value = vm.get_int(f);
    vm.finish(f);
    if (out) put_int(out, value == 0 && running->impl().player ? 0 : -1);
}

// ---- events ----

// 0x00e6ca40
void GetOwnerScene(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.finish(f);
    auto* owner = owner_of_sequence(*running, self);
    if (out) put_object(out, owner ? scene_of(*running, owner) : nullptr);
}
// 0x00e60c90
void ConditionalActivateUIEvent(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    const int32_t player = vm.get_int(f);
    auto* owner = vm.get_object(f);
    auto* activator = vm.get_object(f);
    const bool now = vm.get_bool(f);
    ScriptArray outputs{};
    vm.get_ref(f, reinterpret_cast<uint8_t*>(&outputs));
    vm.finish(f);
    const bool done = activate_event(*running, self, player, owner, activator, now);
    if (out) put_bool(out, done);
}

// ---- TdGame ----

// 0x0129d590, 0x0129ee40
void GetTdPlayerController(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    const int32_t player = vm.get_int(f);
    const bool given = vm.last_parm_given();
    vm.finish(f);
    auto* owner = !given || player <= 0 ? running->impl().player : nullptr;
    if (out) put_object(out, owner ? running->world.get_object(owner, "Actor") : nullptr);
}
// 0x0129dff0
void IsGame(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.finish(f);
    if (out) put_bool(out, true);
}
// 0x0129e1a0
void IsPlayingMovie(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.finish(f);
    if (out) put_bool(out, running->world.get_bool(self, "bCurrentlyPlayingMovie"));
}
const ConfigKey* engine_setting(const char* section, const char* key) { return engine_setting(*running, section, key); }
// 0x0129ee90
void GetCurrentAudioDevice(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.finish(f);
    const auto* device = engine_setting("ALAudio.ALAudioDevice", "DeviceName");
    if (out) put_str(out, device ? device->value : "");
}
// 0x0129e660 keeps a name for the next start. This machine has one device.
void SetAudioDeviceToUse(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.get_str(f);
    vm.finish(f);
}
// 0x011b8000 reads the key that the installer of the PC left in the registry: an empty text without one.
void GetCDKey(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.finish(f);
    if (out) put_str(out, "");
}
// 0x011aac30: is the download program of the publisher here? 0x012a87a0 answers no without its library.
void IsEADMInstalled(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.finish(f);
    if (out) put_bool(out, false);
}
// 0x011a7010: the kind of copy that the question about a newer version names.
void GetParamSuffix(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.finish(f);
    if (out) put_int(out, 32);
}
// 0x0129e780
void IsStreamingLevels(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.finish(f);
    if (out) put_bool(out, me_loading_level(running->world));
}
// 0x00c31e10: the map of the menus is the one that the settings of the game start without a server.
// 0x00c32010
void IsMenuLevel(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    std::string map = vm.get_str(f);
    const bool given = vm.last_parm_given();
    vm.finish(f);
    const auto* info = running->world.world_info();
    if ((!given || map.empty()) && info) {
        const Object* top = info;
        while (top->outer) top = top->outer;
        map = names().str(top->name);
    }
    const auto* menu = engine_setting("URL", "LocalMap");
    if (out) put_bool(out, menu && same_map(map, menu->value));
}
// 0x011b5e00
void StartMovie(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    const std::string name = vm.get_str(f);
    const bool may_skip = vm.get_bool(f);
    const bool block = vm.get_bool(f);
    vm.finish(f);
    start_film(*running, self, name, block, may_skip);
}
// 0x0129efe0, 0x0129f200
void StopMovie(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.finish(f);
    stop_film(*running, self);
}
// 0x011b9350
void FormatFloatTime(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    const float seconds = vm.get_float(f);
    vm.finish(f);
    if (out) put_str(out, time_text(seconds));
}
// 0x011b9230, 0x012d9e80
void FormatTime(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    const std::string seconds = vm.get_str(f);
    vm.finish(f);
    if (out) put_str(out, time_text(float(std::strtod(seconds.c_str(), nullptr))));
}
// 0x0129e1b0: a picture of the menus is read whole before it is shown.
// 0x0129e1b0
void TextureFullyStreamed(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    auto* texture = vm.get_object(f);
    vm.finish(f);
    if (out) put_bool(out, apt::is_a(texture, "Texture2D"));
}
// 0x00c62650, 0x00c55ee0, 0x00c7c340
void RequestFormattingUpdate(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.finish(f);
    running->request(self, Runtime::Formatting);
}
// Every widget below takes the state of this one: always when it is wanted, else for a widget that says so.
// 0x00adce30, 0x00c63370, 0x00c65340
void ConditionalPropagateEnabledState(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    const int32_t player = vm.get_int(f);
    bool force = vm.get_bool(f);
    if (!vm.last_parm_given()) force = false;
    vm.finish(f);
    auto& r = *running;
    bool any = false;
    constexpr uint32_t kPropagate = 0x400;  // PrivateFlags
    if (force || (is_widget(r, self) && (uint32_t(apt::property(self, "PrivateFlags").as<int32_t>(PropKind::Int)) & kPropagate))) {
        const auto widgets = all_children(r, self);
        any = widgets.empty();
        const bool on = active_state(self, r.impl().types.enabled, player) != nullptr;
        for (auto* widget : widgets)
            if (r.world.get_bool(widget, "bInitialized") && r.ops(widget).set_enabled(r, widget, on, player)) any = true;
    }
    if (out) put_bool(out, any);
}
// Ts.TsSystem.GetLastError 0x0119a550: nothing here fails behind the back of a scene
void NoError(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.finish(f);
    if (out) *out = 0;
}

// 0x0119f2f0
void ActivateLevelEvent(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    const Name event = vm.get_name(f);
    vm.finish(f);
    const bool found = level_event(*running, event);
    if (out) put_bool(out, found);
}

// The PC program answers no (0x00ae6810). The console pages of the same scenes want the pad of the PS3, and this
// machine has its buttons: 0 asks for any console, 2 for that one.
// 0x00eedb20
void IsConsoleBuild(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    const uint8_t type = vm.get_byte(f);
    vm.finish(f);
    if (out) put_bool(out, type == 0 || type == 2);
}

// 0x00e58aa0: scenes give their own material another parent. Its values are read when it is drawn.
// 0x00e58aa0
void SetParent(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    auto* parent = vm.get_object(f);
    vm.finish(f);
    if (parent != self) running->world.set_object(self, "Parent", parent);
}

// The provider of the state of the game shows the fields of one object, 0x00cb13e0.
// 0x00cb13e0
void BindProviderInstance(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    auto* source = vm.get_object(f);
    vm.finish(f);
    const bool fits = bind_provider(*running, self, source);
    if (out) put_bool(out, fits);
}
// 0x00cb1470
void UnbindProviderInstance(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.finish(f);
    unbind_provider(*running, self);
    if (out) put_bool(out, true);
}


}  // namespace

// the test of 0x00c31e10, on names cut by 0x010e6e60
bool same_map(std::string map, std::string menu) {
    for (auto* name : {&map, &menu}) {
        const size_t folder = name->find_last_of("/\\");
        if (folder != std::string::npos) name->erase(0, folder + 1);
        name->erase(std::min(name->find_last_of('.'), name->size()));
        for (char& c : *name) c = char(std::tolower(uint8_t(c)));
    }
    return map == menu;
}

// 0x00c237a0
bool interface_active(Runtime& r, uint32_t flags) {
    auto& w = r.world;
    const auto list = apt::property(r.client, "ActiveScenes").array();
    if (flags & 0x20u) return list.num > 0;
    for (int32_t i = 0; i < list.num; ++i) {
        auto* scene = static_cast<Object**>(list.data)[i];
        if (!scene) continue;
        if (flags & 1u && w.get_name(scene, "SceneTag") == names().make("Transient")) return true;
        if (flags & 2u && w.get_byte(scene, "SceneInputMode")) return true;
        if (flags & 4u && w.get_bool(scene, "bPauseGameWhileActive")) return true;
        if (flags & 8u && w.get_bool(scene, "bDisplayCursor")) return true;
        if (flags & 0x10u && w.get_bool(scene, "bEnableScenePostProcessing") && !w.get_bool(scene, "bHidden") &&
            w.get_float(scene, "Opacity") > 0.f) return true;
    }
    return false;
}
namespace {

// 0x00aff460. The console of the engine takes the commands that change the map or end the game, before the scripts of the player.
void PlayerConsoleCommand(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    const auto command = vm.get_str(f);
    vm.get_bool(f);
    vm.finish(f);
    auto word = command.substr(0, command.find(' '));
    std::transform(word.begin(), word.end(), word.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    const bool engine = word == "open" || word == "start" || word == "disconnect" || word == "quit" || word == "exit";
    if (engine && running->command)
        running->command(command);
    else if (!player_script_exec(running->world, self, command))
        vm.log().push_back("interface: no script has the command " + command);
    if (out) put_str(out, "");
}

}  // namespace

void add_natives(Runtime& r) {
    running = &r;
    const struct { const char* path; NativeFn run; } replaced[] = {
        {"Engine.PlayerController.ConsoleCommand", PlayerConsoleCommand},
        {"TdGame.TdGameUISceneClient.OpenDiskAccessScene", OpenDiskAccessScene},
        {"TdGame.TdGameUISceneClient.CloseDiskAccessScene", CloseDiskAccessScene}};
    for (const auto& native : replaced)
        if (const auto* own = r.world.linker().find(native.path, "Function")) {
            const auto before = r.vm.native_of(static_cast<const Function*>(own));
            if (before && before != native.run) r.impl().before.push_back({native.path, before});
            r.vm.register_native(native.path, native.run);
        }
    const struct { const char* path; NativeFn run; } natives[] = {
        {"Engine.UIScreenObject.ActivateState", ActivateState},
        {"Engine.UIScreenObject.DeactivateState", DeactivateState},
        {"Engine.UIScreenObject.ActivateStateByClass", ChangeStateByClass<activate_class>},
        {"Engine.UIScreenObject.DeactivateStateByClass", ChangeStateByClass<deactivate_class>},
        {"Engine.UIScreenObject.HasActiveStateOfClass", HasActiveStateOfClass},
        {"Engine.UIScreenObject.IsEnabled", IsEnabled},
        {"Engine.UIScreenObject.IsFocused", IsFocused},
        {"Engine.UIScreenObject.SetEnabled", SetEnabled},
        {"Engine.UIScreenObject.CanAcceptFocus", CanAcceptFocus},
        {"Engine.UIObject.CanAcceptFocus", CanAcceptFocus},
        {"TdGame.TdUIButtonBar.CanAcceptFocus", CanAcceptFocus},
        {"TdGame.TdUIButtonBarButton.CanAcceptFocus", CanAcceptFocus},
        {"Engine.UIScreenObject.SetFocus", SetFocus},
        {"Engine.UIScreenObject.SetFocusToChild", SetFocusToChild},
        {"Engine.UIScreenObject.KillFocus", KillFocus},
        {"Engine.UIScreenObject.GetFocusedControl", GetFocusedControl},
        {"Engine.UIScreenObject.FindChild", FindChild},
        {"Engine.UIScreenObject.ContainsChildOfClass", ContainsChildOfClass},
        {"Engine.UIScreenObject.FindEventsOfClass", FindEventsOfClass},
        {"Engine.UIScreenObject.ActivateEventByClass", ActivateEventByClass},
        {"Engine.UIScreenObject.GetActivePlayerCount", GetActivePlayerCount},
        {"Engine.UIScreenObject.GetBestPlayerIndex", GetBestPlayerIndex},
        {"Engine.UIScreenObject.GetPlayerOwner", GetPlayerOwner},
        {"Engine.UIScreenObject.GetPosition", GetPosition},
        {"Engine.UIScreenObject.Initialize", InitializeObject},
        {"Engine.UIScreenObject.PlayUISound", PlaySceneSound},
        {"Engine.UIInteraction.PlayUISound", PlaySceneSound},
        {"Engine.UIScreenObject.RequestSceneUpdate", RequestSceneUpdate},
        {"Engine.UIScene.IsSceneActive", IsSceneActive},
        {"Engine.UIScene.GetPreviousScene", GetPreviousScene},
        {"Engine.UIScene.GetWorldInfo", WorldOfInterface},
        {"TdGame.TdUIObject.GetWorldInfo", WorldOfInterface},
        {"Engine.SequenceObject.GetWorldInfo", WorldOfInterface},
        {"Engine.Engine.GetCurrentWorldInfo", WorldOfInterface},
        {"Engine.UISceneClient.OpenScene", OpenScene},
        {"Engine.UIDynamicDataProvider.BindProviderInstance", BindProviderInstance},
        {"Engine.UIDynamicDataProvider.UnbindProviderInstance", UnbindProviderInstance},
        {"Engine.UISceneClient.InitializeScene", InitializeScene},
        {"Engine.UISceneClient.CloseScene", CloseScene},
        {"Engine.UISceneClient.IsUIActive", IsUIActive},
        {"Engine.GameUISceneClient.FindSceneByTag", FindSceneByTag},
        {"Engine.GameUISceneClient.CanUnpauseInternalUI", CanUnpauseInternalUI},
        {"Engine.GameUISceneClient.RequestCursorRenderUpdate", Nothing},
        {"Engine.GameUISceneClient.RequestInputProcessingUpdate", RequestInputProcessingUpdate},
        {"Engine.UIRoot.GetSceneClient", GetSceneClient},
        {"Engine.UIRoot.GetCursorPosition", GetCursorPosition},
        {"Engine.UIRoot.GetCurrentUIController", GetCurrentUIController},
        {"Engine.UIInteraction.GetPlayerIndex", PlayerIndexOfPad},
        {"Engine.UIInteraction.GetPlayerControllerId", PlayerIndexOfPad},
        {"Engine.UIEvent.GetOwnerScene", GetOwnerScene},
        {"Engine.UIEvent.ConditionalActivateUIEvent", ConditionalActivateUIEvent},
        {"TdGame.TdUIScene.GetTdPlayerController", GetTdPlayerController},
        {"TdGame.TdUIObject.GetTdPlayerController", GetTdPlayerController},
        {"TdGame.TdUIScene.IsGame", IsGame},
        {"TdGame.TdUIScene.ActivateLevelEvent", ActivateLevelEvent},
        {"Engine.MaterialInstanceConstant.SetParent", SetParent},
        {"Engine.WorldInfo.IsConsoleBuild", IsConsoleBuild},
        {"TdGame.TdUIScene.IsPlayingMovie", IsPlayingMovie},
        {"TdGame.TdUIScene.GetCurrentAudioDevice", GetCurrentAudioDevice},
        {"TdGame.TdUIScene.SetAudioDeviceToUse", SetAudioDeviceToUse},
        {"TdGame.TdUIScene.IsStreamingLevels", IsStreamingLevels},
        {"TdGame.TdEADMPatcherWrapper.GetCDKey", GetCDKey},
        {"TdGame.TdEADMPatcherWrapper.GetParamSuffix", GetParamSuffix},
        {"TdGame.TdEADMPatcherWrapper.IsEADMInstalled", IsEADMInstalled},
        {"Engine.UIInteraction.IsMenuLevel", IsMenuLevel},
        {"TdGame.TdUIScene.StartMovie", StartMovie},
        {"TdGame.TdUIScene.StopMovie", StopMovie},
        {"TdGame.TdUIScene_Start.StopMovie", StopMovie},
        {"TdGame.TdUtils.FormatFloatTime", FormatFloatTime},
        {"TdGame.TdUtils.FormatTime", FormatTime},
        {"TdGame.TdUIScene.TextureFullyStreamed", TextureFullyStreamed},
        {"Engine.UIScreenObject.ConditionalPropagateEnabledState", ConditionalPropagateEnabledState},
        {"Engine.UIScreenObject.RequestFormattingUpdate", RequestFormattingUpdate},
        {"Ts.TsSystem.GetLastError", NoError}};
    for (const auto& native : natives) r.vm.register_native(native.path, native.run);
    add_overlays(r);
}

}  // namespace amr::ui
