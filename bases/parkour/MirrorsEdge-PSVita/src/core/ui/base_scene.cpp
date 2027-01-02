// Scenes: made ready, opened on the stack of the client, left.
#include "core/audio_runtime.h"
#include "core/kismet.h"
#include "core/me_world.h"
#include "core/ui/base.h"
#include "core/ui/widget_objects.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace amr::ui {
namespace {

ScriptArray& list_of(Object* o, const char* name) {
    return *reinterpret_cast<ScriptArray*>(o->props + apt::find_property(o->cls, name)->offset);
}

// 0x00c54a90. The scene says who may press keys: 4 is everyone at once.
int32_t supported_players(Runtime& r, Object* o) {
    auto* scene = scene_of(r, o);
    if (!scene) return player_count(r);
    uint8_t mode = 0;
    const auto bound = apt::property(scene, "__GetSceneInputMode__Delegate").as<ScriptDelegate>(PropKind::Delegate);
    auto* target = bound.function.none() || !bound.object ? scene : bound.object;
    r.world.event_parms(target, bound.function.none() ? "GetSceneInputMode" : names().str(bound.function).c_str(), nullptr,
                        [&](Function* fn, const uint8_t* parms) {
                            if (fn->return_prop) mode = parms[fn->return_prop->offset];
                        });
    return mode == 4 ? 4 : player_count(r);
}

void resize_list(Object* o, const char* name, int32_t count, int32_t stride) {
    auto& list = list_of(o, name);
    const int32_t before = list.num;
    array_resize(list, count, stride);
    if (count > before) std::memset(static_cast<uint8_t*>(list.data) + before * stride, 0, size_t((count - before) * stride));
}

// UIScreenObject 120, 0x00c834e0
void prepare(Runtime& r, Object* o) {
    make_events(r, o);
    event_call(r, o, "Initialized", {});
    auto* scene = is_widget(r, o) ? scene_of(r, o) : o;
    if (!r.world.get_object(scene, "SceneClient")) return;
    const int32_t players = std::max(1, supported_players(r, o));
    for (int32_t player = 0; player < players; ++player) {
        enter_first_state(r, o, player);
        fire(r, o, player, r.impl().types.initialized, o, true);
    }
}

void initialize_children(Runtime& r, Object* o, Object* scene, Object* owner) {
    const uint8_t mask = r.world.get_byte(o, "PlayerInputMask");
    for (int32_t i = 0; i < children_of(r, o).num; ++i) {
        auto* child = child_of(r, o, i);
        if (!child) continue;
        track_players(r, child);
        if (owner && mask != 0xff) event_call(r, child, "SetInputMask", {int32_t(mask), true});
        r.ops(child).initialize(r, child, scene, owner);
        event_call(r, child, "PostInitialize", {});
    }
}

// 0x00c83890
void widget_initialize(Runtime& r, Object* o, Object* scene, Object* owner) {
    dock_of(r, o).owner = o;
    const auto& f = r.impl().fields;
    std::memcpy(o->props + f.owner_scene, &scene, sizeof scene);
    std::memcpy(o->props + f.owner, &owner, sizeof owner);
    if (!r.world.get_bool(o, "bInitialized")) {
        if (const auto& ops = r.ops(o); ops.style_subscribers) ops.style_subscribers(r, o);
        make_states(r, o);
        prepare(r, o);
        r.world.set_bool(o, "bInitialized", true);
    }
    initialize_children(r, o, r.world.get_object(o, "OwnerScene"), o);
}

// 0x00c83700
void scene_initialize(Runtime& r, Object* scene, Object*, Object*) {
    if (!r.world.get_bool(scene, "bInitialized")) {
        make_states(r, scene);
        r.store("<SceneData:>", scene, nullptr);
        prepare(r, scene);
    }
    initialize_children(r, scene, scene, nullptr);
    r.world.set_bool(scene, "bInitialized", true);
}

}  // namespace

// 0x00c73b30, for a widget that nobody holds yet, and a place that is not initialized
void insert_first(Runtime& r, Object* o, Object* child) {
    if (r.world.get_object(child, "Owner") || r.world.get_object(child, "OwnerScene")) return;
    if (find_child(r, o, r.world.get_name(child, "WidgetTag"), false) == child) return;
    auto& list = *reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(apt::property(o, "Children").data));
    array_resize(list, list.num + 1, sizeof(Object*));
    auto** first = static_cast<Object**>(list.data);
    std::memmove(first + 1, first, size_t(list.num - 1) * sizeof(Object*));
    first[0] = child;
    for (auto* at = o; at; at = parent_of(r, at)) event_call(r, at, "AddedChild", {o, child});
}

// 0x0129d680 and 0x0129f5a0: a script variable for a widget takes the child of its name. A widget of the game also puts
// below it the ones that its own fields hold: the black copy of the text of the load indicator is only there.
void take_children(Runtime& r, Object* o, bool deep) {
    const bool widget = apt::is_a(o, "UIObject");
    for (const auto* p : o->cls->all_props) {
        if (p->pk != PropKind::Object || !p->ref) continue;
        if (!(p->prop_flags & CPF_Transient)) {
            if (widget && (p->prop_flags & 0x4400008) == 0x4400008)
                for (int32_t i = 0; i < std::max(1, p->array_dim); ++i)
                    if (auto* held = reinterpret_cast<Object**>(o->props + p->offset)[i]; held && apt::is_a(held, "UIObject"))
                        insert_first(r, o, held);
            continue;
        }
        for (int32_t i = 0; i < std::max(1, p->array_dim); ++i) {
            auto** value = reinterpret_cast<Object**>(o->props + p->offset) + i;
            if (*value) continue;
            auto* child = find_child(r, o, p->name, deep);
            if (child && child->is_a(static_cast<Class*>(p->ref))) *value = child;
        }
    }
}

namespace {

// 0x0129f910
void game_scene_initialize(Runtime& r, Object* scene, Object* parent, Object* owner) {
    take_children(r, scene, false);
    scene_initialize(r, scene, parent, owner);
    take_children(r, scene, true);
}
void game_widget_initialize(Runtime& r, Object* o, Object* scene, Object* owner) {
    take_children(r, o, false);
    widget_initialize(r, o, scene, owner);
}

// UIScreenObject.GetChildren 0x00c62e30, with the ones of the ones: a whole row, then what is under each of them.
void add_children(Runtime& r, Object* o, std::vector<Object*>& out) {
    const size_t first = out.size();
    for (int32_t i = 0; i < children_of(r, o).num; ++i)
        if (auto* child = child_of(r, o, i)) out.push_back(child);
    for (size_t i = first, end = out.size(); i < end; ++i) add_children(r, out[i], out);
}

}  // namespace

std::vector<Object*> all_children(Runtime& r, Object* o) {
    std::vector<Object*> out;
    add_children(r, o, out);
    return out;
}

namespace {

// 0x00c63e60
void load_values(Runtime& r, Object* o) {
    for (auto* child : all_children(r, o))
        if (const auto& ops = r.ops(child); ops.refresh_value) ops.refresh_value(r, child, -1);
}

}  // namespace

void save_values(Runtime& r, Object* o) {
    for (auto* child : all_children(r, o))
        if (const auto& ops = r.ops(child); ops.save_value) ops.save_value(r, child, -1);
}

namespace {

// 0x00c641f0, behind the save when the scene wants it.
void leave_values(Runtime& r, Object* o, bool save) {
    if (save) save_values(r, o);
    for (auto* child : all_children(r, o))
        if (const auto& ops = r.ops(child); ops.clear_stores) ops.clear_stores(r, child);
}

void release_pressed(Runtime& r, Object* o) {
    const auto* pressed = r.impl().types.pressed;
    for (int32_t i = 0; i < children_of(r, o).num; ++i) {
        auto* child = child_of(r, o, i);
        if (!child) continue;
        for (int32_t player = 0; player < player_count(r); ++player)
            if (active_state(child, pressed, player)) deactivate_class(r, child, pressed, player);
        release_pressed(r, child);
    }
}

// UIScene 21C, 0x00c558f0
void uncover(Runtime& r, Object* scene, bool first) {
    if (!first) event_call(r, scene, "SceneActivated", {false});
    delegate_call(r, scene, "OnSceneActivated", {scene, first});
}
// UIScene 220, 0x00c64580
void cover(Runtime& r, Object* scene, Object* above) {
    delegate_call(r, scene, "OnTopSceneChanged", {above});
    release_pressed(r, scene);
}
// UIScene 218, 0x00c64460
void leave(Runtime& r, Object* scene) {
    event_call(r, scene, "SceneDeactivated", {});
    r.sound(r.world.get_name(scene, "SceneClosedCue"), 0);
    leave_values(r, scene, r.world.get_bool(scene, "bSaveSceneValuesOnClose"));
    delegate_call(r, scene, "OnSceneDeactivated", {scene});
}

}  // namespace
// 0x011e6c00: the picture of the game behind the menu loses its colours.
bool background_pale(const Runtime& r) {
    const auto& scenes = list_of(r.client, "ActiveScenes");
    bool on = false;
    if (scenes.num) {
        auto** list = static_cast<Object**>(scenes.data);
        const auto mode = [&](Object* scene) {
            const auto value = apt::property(scene, "SaturateBackground");
            return value.data ? int(value.as<uint8_t>(PropKind::Byte)) : 0;
        };
        if (list[scenes.num - 1] && mode(list[scenes.num - 1]) != 2)
            for (int32_t i = 0; i < scenes.num && !on; ++i) on = mode(list[i]) == 1;
    }
    return on;
}
// A scene that comes or goes sets the amount of TdUIBlurEffect (TdUIScene.UpdateSceneAnimVis), but the PC never draws that effect:
// docs/engine/rule-no-blur-when-a-menu-opens.md.
namespace {
void set_saturation(Runtime& r) { event_call(r, r.client, "ActivateBGSaturation", {background_pale(r), true}); }

// GameUISceneClient 188, 0x00c2e410
void scenes_changed(Runtime& r) {
    update_input(r);
    r.impl().pause_due = true;
}

}  // namespace

int32_t player_count(Runtime& r) { return r.impl().player ? 1 : 0; }

// 11C, 0x00c629d0, 0x00c63dc0
void track_players(Runtime& r, Object* o) {
    if (!is_widget(r, o)) event_call(r, o, "CalculateInputMask", {});
    const int32_t players = supported_players(r, o);
    resize_list(o, "FocusControls", players, 2 * sizeof(Object*));
    resize_list(o, "FocusPropagation", players, 4 * sizeof(Object*) + 4 + (sizeof(Object*) == 8 ? 4 : 0));
}

// 0x00c59160
Object* find_child(Runtime& r, Object* o, Name tag, bool deep) {
    const int32_t count = children_of(r, o).num;
    for (int32_t i = 0; i < count; ++i)
        if (auto* child = child_of(r, o, i); child && r.world.get_name(child, "WidgetTag") == tag) return child;
    for (int32_t i = 0; deep && i < count; ++i)
        if (auto* child = child_of(r, o, i))
            if (auto* found = find_child(r, child, tag, true)) return found;
    return nullptr;
}

// 0x00c5f0b0
int32_t best_player(Runtime& r, Object* o) {
    auto* scene = scene_of(r, o);
    if (!scene) return 0;
    return std::max(0, apt::property(scene, "LastPlayerIndex").as<int32_t>(PropKind::Int));
}

// UIScene.IsSceneActive 0x00c5f6d0
bool scene_active(Runtime& r, Object* scene) {
    const auto& list = list_of(r.client, "ActiveScenes");
    for (int32_t i = 0; i < list.num; ++i)
        if (static_cast<Object**>(list.data)[i] == scene) return true;
    return false;
}

Object* scene_by_tag(Runtime& r, Name tag, Object* player) {
    const auto& list = list_of(r.client, "ActiveScenes");
    for (int32_t i = 0; i < list.num; ++i) {
        auto* scene = static_cast<Object**>(list.data)[i];
        if (scene && r.world.get_name(scene, "SceneTag") == tag &&
            (!player || r.world.get_object(scene, "PlayerOwner") == player)) return scene;
    }
    return nullptr;
}

// client 150, 0x00c22c40
Object* initialize_scene(Runtime& r, Object* source, Object* player) {
    if (!source) return nullptr;
    auto* scene = source->outer == r.client ? source : copy_scene(r, source);
    auto& closed = r.impl().closed;
    closed.erase(std::remove(closed.begin(), closed.end(), scene), closed.end());
    auto& w = r.world;
    if (scene != source) w.set_name(scene, "SceneTag", w.get_name(source, "SceneTag"));
    w.set_object(scene, "PlayerOwner", player);
    w.set_object(scene, "SceneClient", r.client);
    track_players(r, scene);
    if (!w.get_bool(scene, "bInitialized")) {
        r.ops(scene).initialize(r, scene, nullptr, nullptr);
        event_call(r, scene, "PostInitialize", {});
    }
    return scene;
}

// What an opened scene does before it takes keys: 0x00c643a0, then its first focus.
void enter_scene(Runtime& r, Object* scene) {
    auto& w = r.world;
    set_number(scene, "LastPlayerIndex", 0);
    track_players(r, scene);
    rebuild_navigation(r, scene);
    load_values(r, scene);
    event_call(r, scene, "SceneActivated", {true});
    if (r.impl().scene_shown) r.impl().scene_shown(r, scene);
    r.sound(w.get_name(scene, "SceneOpenedCue"), 0);
}

// client 194, 0x00c22ee0
void activate_scene(Runtime& r, Object* scene) {
    auto& scenes = list_of(r.client, "ActiveScenes");
    if (scenes.num)
        if (auto* top = static_cast<Object**>(scenes.data)[scenes.num - 1]) cover(r, top, scene);
    array_resize(scenes, scenes.num + 1, sizeof(Object*));
    static_cast<Object**>(scenes.data)[scenes.num - 1] = scene;
    enter_scene(r, scene);
    const auto& ops = r.ops(scene);
    for (int32_t player = 0; player < std::max(1, supported_players(r, scene)); ++player) {
        set_number(scene, "LastPlayerIndex", player);
        if (ops.can_accept_focus(r, scene, player)) ops.set_focus(r, scene, nullptr, player);
    }
    set_number(scene, "LastPlayerIndex", 0);
    scenes_changed(r);
    uncover(r, scene, true);
}

// client 198, 0x00c2c8c0
bool deactivate_scene(Runtime& r, Object* scene) {
    if (apt::is_a(scene, "TdUIScene_TdCredits")) r.impl().credits.reset();
    auto& w = r.world;
    auto& scenes = list_of(r.client, "ActiveScenes");
    int32_t at = 0;
    while (at < scenes.num && static_cast<Object**>(scenes.data)[at] != scene) ++at;
    if (at == scenes.num) return false;
    static int depth = 0;  // 0x01ffc690
    ++depth;
    auto* owner = w.get_object(scene, "PlayerOwner");
    for (int32_t i = scenes.num - 1; i >= at; --i) {  // the ones above go too, unless they wish to stay
        if (i >= scenes.num) continue;
        auto** list = static_cast<Object**>(scenes.data);
        auto* above = list[i];
        if (w.get_object(above, "PlayerOwner") != owner || (w.get_bool(above, "bExemptFromAutoClose") && i != at)) continue;
        std::memmove(list + i, list + i + 1, size_t(scenes.num - i - 1) * sizeof(Object*));
        array_resize(scenes, scenes.num - 1, sizeof(Object*));
        leave(r, above);
        forget_input(r, above);
        forget_drawn(r, above);
        r.impl().closed.push_back(above);
    }
    if (depth == 1) scenes_changed(r);
    if (depth == 1 && scenes.num) uncover(r, static_cast<Object**>(scenes.data)[scenes.num - 1], false);
    --depth;
    return true;
}

// The sign that the disk is at work has a place of its own beside the stack: always above, and never closed with the rest.
// client 1B8, 0x011e6740
bool open_disk_scene(Runtime& r, Object* source, Object** opened) {
    auto* scene = r.world.get_object(r.client, "DiskAccessScene");
    if (!scene) {
        scene = initialize_scene(r, source, nullptr);
        if (!scene) return false;
        r.world.set_object(r.client, "DiskAccessScene", scene);
        if (opened) *opened = scene;
        enter_scene(r, scene);
        if (const auto& ops = r.ops(scene); ops.can_accept_focus(r, scene, 0)) ops.set_focus(r, scene, nullptr, 0);
        r.impl().pause_due = true;
        uncover(r, scene, true);
        return true;
    }
    if (opened) *opened = scene;
    return true;
}
// 0x011e6810
bool close_disk_scene(Runtime& r) {
    if (auto* scene = r.world.get_object(r.client, "DiskAccessScene")) {
        r.world.set_object(r.client, "DiskAccessScene", nullptr);
        leave(r, scene);
        forget_input(r, scene);
        r.impl().closed.push_back(scene);
        r.impl().pause_due = true;
    }
    return true;
}

// 0x00cb13e0
bool bind_provider(Runtime& r, Object* provider, Object* source) {
    const auto* type = static_cast<const Class*>(apt::property(provider, "DataClass").as<Object*>(PropKind::Class));
    if (!source || (type && !source->is_a(type))) return false;
    r.world.set_object(provider, "DataSource", source);
    event_call(r, provider, "ProviderInstanceBound", {source});
    return true;
}
// 0x00cb1470
void unbind_provider(Runtime& r, Object* provider) {
    auto* source = r.world.get_object(provider, "DataSource");
    if (!source) return;
    r.world.set_object(provider, "DataSource", nullptr);
    event_call(r, provider, "ProviderInstanceUnbound", {source});
}

// 1B0, 0x011e6da0: from the top to the bottom, then the sign of the disk
void close_all_scenes(Runtime& r) {
    for (int32_t i = apt::property(r.client, "ActiveScenes").array().num - 1; i >= 0; --i) {
        const auto scenes = apt::property(r.client, "ActiveScenes").array();
        if (i < scenes.num) r.close(static_cast<Object**>(scenes.data)[i]);
    }
    close_disk_scene(r);
}

// The stores and the scenes hear of it from the scripts (UIInteraction.NotifyGameSessionEnded). Where the PC program
// calls 1B0 was not read: here it follows the scripts, because the world goes away.
void leave_level(Runtime& r) {
    event_call(r, r.interaction, "NotifyGameSessionEnded", {});
    close_all_scenes(r);
}

// 1A0, 0x011e74f0
void tell_pause(Runtime& r) {
    auto* disk = r.world.get_object(r.client, "DiskAccessScene");
    const bool loading = disk && apt::is_a(disk, "TdUIScene_LoadIndicator") && r.world.get_bool(disk, "bIsLoadingLevel");
    r.impl().pause_due = false;
    event_call(r, r.client, "ConditionalPause", {interface_active(r, 4) || loading});
}

// 0x00c22e00, 0x011e66c0
bool Runtime::open(Object* source, int32_t, Object** opened) {
    if (opened) *opened = nullptr;
    auto* player = impl_->player;
    if (source && !scene_by_tag(*this, world.get_name(source, "SceneTag"), player))
        if (auto* scene = initialize_scene(*this, source, player)) {
            activate_scene(*this, scene);
            if (opened) *opened = scene;
        }
    set_saturation(*this);
    return opened != nullptr;
}

// 0x00c22e90, 0x011e6d70
bool Runtime::close(Object* scene) {
    auto* open = scene ? scene_by_tag(*this, world.get_name(scene, "SceneTag"), world.get_object(scene, "PlayerOwner"))
                       : nullptr;
    if (open) deactivate_scene(*this, open);
    set_saturation(*this);
    return open != nullptr;
}

// UIScene 1DC, 0x00c64870: every text is laid out again.
void refresh_formatting(Runtime& r, Object* o) {
    for (auto* child : all_children(r, o))
        if (const auto& ops = r.ops(child); ops.refresh_formatting) ops.refresh_formatting(r, child);
}

// What a scene asked for since the last time, UIScene 19C. Then the operations that take time.
// 0x00c837e0
void update_scene(Runtime& r, Object* scene) {
    const auto& f = r.impl().fields;
    if (const auto& ops = r.ops(scene); ops.pre_render && !scene_flag(scene, f.pre_rendered)) {
        ops.pre_render(r, scene);
        set_scene_flag(scene, f.pre_rendered, true);
    }
    if (scene_flag(scene, f.formatting)) {
        refresh_formatting(r, scene);
        set_scene_flag(scene, f.formatting, false);
        set_scene_flag(scene, f.positions, true);
    }
    if (scene_flag(scene, f.styles)) {  // 0x00c82a20
        set_scene_flag(scene, f.styles, false);
        for (auto* widget : all_children(r, scene)) restyle(r, widget);
    }
    if (scene_flag(scene, f.docking)) {
        rebuild_docking(r, scene);
        set_scene_flag(scene, f.docking, false);
        set_scene_flag(scene, f.positions, true);
    }
    if (scene_flag(scene, f.positions)) {
        resolve_positions(r, scene);
        set_scene_flag(scene, f.positions, false);
    }
    if (scene_flag(scene, f.navigation)) {
        rebuild_navigation(r, scene);
        set_scene_flag(scene, f.navigation, false);
    }
}

Object* sequence_of(Object* o) {
    auto* provider = apt::property(o, "EventProvider").object();
    return provider ? apt::property(provider, "EventContainer").object() : nullptr;
}
// The sequences of the widgets are nested in the one of the scene, 0x00c99ab0.
void tick_widgets(Runtime& r, Object* o, float dt) {
    if (auto* sequence = sequence_of(o)) tick_sequence(r, sequence, dt);
    for (int32_t i = 0; i < children_of(r, o).num; ++i)
        if (auto* child = child_of(r, o, i)) tick_widgets(r, child, dt);
}

// Slot 228 of the scenes that have their own, after the one of all the scenes of the game.
// 0x012d9ae0
std::string time_text(float seconds) {
    const float all = std::fabs(seconds);
    const int whole = int(all);
    char text[48];
    std::snprintf(text, sizeof text, "%02d:%02d:%02d", whole / 60, whole % 60,
                  int(std::lrint(float((double(all) - whole) * 100.0))));
    return text;
}

static void film_name(Object* scene, const std::string& name) {
    if (const auto field = apt::property(scene, "CurrentPlayingMovieName"); field.data)
        str_set(*reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(field.data)), name);
}

// A film over the whole screen that a scene starts. TdUIScene::StartMovie 0x0129ef20
void start_film(Runtime& r, Object* scene, const std::string& name, bool block_input, bool may_skip) {
    auto& w = r.world;
    if (!r.films || w.get_bool(scene, "bCurrentlyPlayingMovie")) return;
    film_name(scene, name);
    w.set_bool(scene, "bCurrentlyPlayingMovie", true);
    if (may_skip) r.films->start_skippable(name);
    else r.films->start(name);  // a film that does not start is over at the next tick
    if (!block_input) return;
    event_call(r, r.interaction, "BlockUIInput", {true});
    w.set_bool(scene, "bIsBlockingInputDuringMovie", true);
}

// 0x0129efe0, and what the start screen adds 0x0129f200
void stop_film(Runtime& r, Object* scene) {
    auto& w = r.world;
    if (r.films) r.films->stop();
    if (w.get_bool(scene, "bIsBlockingInputDuringMovie")) event_call(r, r.interaction, "BlockUIInput", {false});
    film_name(scene, "");
    w.set_bool(scene, "bCurrentlyPlayingMovie", false);
    w.set_bool(scene, "bIsBlockingInputDuringMovie", false);
    if (apt::is_a(scene, "TdUIScene_Start")) w.set_float(scene, "TimeElapsed", 0.f);
}

void tick_game_scene(Runtime& r, Object* scene, bool top, float dt) {
    auto& w = r.world;
    const auto pass = [&](const char* name, float by) {
        const float now = w.get_float(scene, name) + by;
        w.set_float(scene, name, now);
        return now;
    };
    if (w.get_bool(scene, "bCurrentlyPlayingMovie") && r.films && !r.films->playing()) stop_film(r, scene);  // 0x0129e740
    if (apt::is_a(scene, "TdUIScene_MainMenu")) event_call(r, scene, "Tick", {dt});  // 0x0129f070
    if (apt::is_a(scene, "TdUIScene_Start") && top) {  // 0x0129f0a0
        if (!w.get_bool(scene, "bSkippedfirstTick")) {
            w.set_bool(scene, "bSkippedfirstTick", true);
            return;
        }
        if (!w.get_bool(scene, "bCurrentlyPlayingMovie") &&
            pass("TimeElapsed", dt) > w.get_float(scene, "TimeTillAttractMovie") && !w.get_bool(scene, "bBlockAttractMode"))
            start_film(r, scene, str_get(*reinterpret_cast<const ScriptArray*>(apt::property(scene, "MovieName").data)), false);
        // The scene appears during its second second.
        if (const float now = pass("TimeElapsedInScene", dt); now > 1.f)
            w.set_float(scene, "Opacity", now < 2.f ? now - 1.f : 1.f);
        if (w.get_float(scene, "TimeElapsedInScene") >= w.get_float(scene, "TimeTillStartButton"))
            event_call(r, w.get_object(scene, "PressStartLabel"), "SetVisibility", {true});
    }
    if (apt::is_a(scene, "TdUIScene_SupersMessage") && !interface_active(r, 4)) {  // 0x0126b4f0
        const float left = pass("Duration", -dt);
        if (left <= 1.f) w.set_float(scene, "Opacity", std::max(left, 0.f));  // it fades during its last second
        if (left < 0.f) r.close(scene);
    }
    if (apt::is_a(scene, "TdUIScene_TutorialHUDMessage") && w.get_bool(scene, "bAutoClose") && !interface_active(r, 4) &&
        pass("Duration", -dt) < 0.f)  // 0x0129f530
        r.close(scene);
    if (apt::is_a(scene, "TdUIScene_LoadIndicator")) me_tick_load_indicator(w, scene);  // 0x0129f3c0
}

// 0x00c55a30, 0x0129eae0
void tick_scene(Runtime& r, Object* scene, float dt) {
    if (!apt::is_a(scene, "TdUIScene")) return update_scene(r, scene);
    const auto& list = list_of(r.client, "ActiveScenes");
    const bool top = list.num && static_cast<Object**>(list.data)[list.num - 1] == scene;
    event_call(r, scene, "OnPreTick", {dt, top});
    update_scene(r, scene);
    event_call(r, scene, "OnPostTick", {dt, top});
    tick_game_scene(r, scene, top, dt);
}

// 0x011e6b50, 0x00c2e000. A script opens and closes scenes while the list is read, and the PC goes on by number: a scene
// behind one that closes itself waits for the next step, and one that opens is reached in this one.
void Runtime::tick(float dt) {
    pass_time(*this, dt);
    if (std::exchange(impl_->input_due, false)) update_input(*this);
    if (impl_->pause_due) tell_pause(*this);
    const auto& list = list_of(client, "ActiveScenes");
    const auto at = [&](int32_t i) { return static_cast<Object**>(list.data)[i]; };
    for (int32_t i = 0; i < list.num; ++i)  // 0x00c55a40
        if (auto* scene = at(i); scene && sequence_of(scene)) tick_widgets(*this, scene, dt);
    for (int32_t i = 0; i < list.num; ++i)
        if (auto* scene = at(i)) tick_scene(*this, scene, dt);
    tick_animations(*this, dt);
    // The sign of the disk comes last, and is never the top one.
    if (auto* disk = world.get_object(client, "DiskAccessScene"); disk && sequence_of(disk)) tick_widgets(*this, disk, dt);
    if (auto* disk = world.get_object(client, "DiskAccessScene")) tick_scene(*this, disk, dt);
}

Object* Runtime::focused(const Object* container, int32_t player) const {
    return focused_control(const_cast<Object*>(container), true, player);
}

namespace {
// The controller of the player says it, 0x00ef81a0, as Actor.PlaySound does: PlayerController.ClientHearSound.
void play_on_player(Runtime& r, Object* cue, int32_t) {
    auto* audio = audio_instance(r.vm);
    auto* controller = r.world.get_object(r.impl().player, "Actor");
    if (audio && controller) audio->actor_play_sound(controller, cue, nullptr, false, nullptr);
}
}  // namespace

// UIInteraction.PlayUISound 0x00c30bd0
bool Runtime::sound(Name cue, int32_t player) {
    if (impl_->probe && impl_->probe(nullptr, "sound " + names().str(cue), nullptr)) return true;
    if (!skin || cue.none()) return false;
    const auto cues = apt::property(skin, "SoundCues");
    for (int32_t i = 0; i < cues.array().num; ++i)
        if (cues.element(i).field("SoundName").as<Name>(PropKind::Name) == cue) {
            auto* found = cues.element(i).field("SoundToPlay").object();
            if (found && impl_->play) impl_->play(*this, found, player);
            return true;
        }
    return false;
}

void add_scenes(Runtime& r) {
    r.impl().play = play_on_player;
    WidgetOps ops;
    ops.initialize = widget_initialize;
    widget_class(r, "Engine.UIObject", ops);
    ops.initialize = game_widget_initialize;
    widget_class(r, "TdGame.TdUIObject", ops);
    ops.initialize = scene_initialize;
    widget_class(r, "Engine.UIScene", ops);
    ops.initialize = game_scene_initialize;
    widget_class(r, "TdGame.TdUIScene", ops);
}

}  // namespace amr::ui
