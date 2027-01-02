// What the files of the base share. Widgets may use the geometry too.
#pragma once

#include <cstring>
#include <functional>
#include <set>

#include "core/config.h"
#include "core/ui/ui.h"
#include "core/vm.h"
#include "core/world.h"

namespace amr::ui {

// Byte offsets of the properties that every frame reads, taken from the linked classes.
struct Fields {
    int32_t position = 0, children = 0;                                                       // UIScreenObject
    int32_t owner = 0, owner_scene = 0, dock = 0, bounds = 0, vertices = 0;                   // UIObject
    int32_t client = 0, viewport = 0;                                                         // UIScene
    const Property* docking = nullptr;  // the bUpdate... flags of a scene
    const Property* positions = nullptr;
    const Property* navigation = nullptr;
    const Property* primitives = nullptr;
    const Property* styles = nullptr;
    const Property* formatting = nullptr;
    const Property* pre_rendered = nullptr;
    const Property* resolving = nullptr;
};

// The classes that the engine itself names.
struct Types {
    Class *enabled = nullptr, *disabled = nullptr, *focused = nullptr, *active = nullptr, *pressed = nullptr;
    Class *event = nullptr, *enter = nullptr, *leave = nullptr, *initialized = nullptr;
    Class *state_event = nullptr, *state_sequence = nullptr, *action = nullptr, *sequence_action = nullptr;
    Class *context_menu = nullptr;
};

// What an operation of a sequence does in native code. An empty entry takes the one of the super class.
struct ActionOps {
    void (*activated)(Runtime&, Object* self) = nullptr;         // USequenceOp 15C
    bool (*update)(Runtime&, Object* self, float dt) = nullptr;  // 158: true when it is over
};

struct Delayed {  // USequence.DelayedActivatedOps
    Object* sequence;
    Object* from;
    Object* op;
    int32_t input;
    float left;
};

struct Input;  // base_input.cpp
struct Drawn;  // widget_objects.h
struct Lists;  // widget_lists.cpp
struct Credits;  // widget_credits.h

struct Runtime::Impl {
    std::shared_ptr<Input> input;
    std::shared_ptr<Drawn> drawn;                     // the texts and the fonts of the open scenes
    std::shared_ptr<Lists> lists;                     // the lists of the open scenes
    std::shared_ptr<Credits> credits;                 // while their scene is open
    std::function<void(std::vector<Name>&)> pressed;  // the keys that are down when a menu opens
    std::vector<Delayed> delayed;
    Types types;
    std::unordered_map<std::string, ActionOps> action_tables;
    std::unordered_map<const Class*, std::unique_ptr<ActionOps>> actions;
    // For the bench: hears every call of a script, and answers it in place of the script when it returns true.
    std::function<bool(Object* self, const std::string& what, bool* result)> probe;
    const std::vector<struct Arg>* given = nullptr;  // what the call that the probe hears was given
    bool input_due = false;  // a script changed what a scene wants of the keys: 0x00c2ddc0 at the next step
    bool pause_due = false;  // the scenes changed: the game is told at the next step whether it must stand still
    std::set<std::string> unwritten;       // classes of operations that wait for their code
    void (*restyle)(Runtime&, Object* widget) = nullptr;  // 0x00c81910, given by the data part
    std::string (*label_text)(Runtime&, Object* widget, const std::string& text) = nullptr;  // given by the data part
    std::function<void()> scene_wanted;  // before a scene is copied: what it draws with must be there
    void (*scene_shown)(Runtime&, Object* scene) = nullptr;  // before the first focus, given by the data part
    void (*play)(Runtime&, Object* cue, int32_t player) = nullptr;
    std::vector<Object*> closed;  // copies of scenes that nobody shows any more, for MeMenus::give_back
    std::vector<std::pair<const char*, NativeFn>> before;  // natives of the game that this replaces, given back at the end
    Object* loading_engine = nullptr;  // runs the script that writes over the film of a load
    Object* player = nullptr;      // the Engine.LocalPlayer that the menus belong to
    bool player_logs_in = false;  // PlayerController.ReceivedPlayer makes the stores of the player, not start
    Class* widget_type = nullptr;  // Engine.UIObject
    Class* scene_type = nullptr;   // Engine.UIScene
    Fields fields;
    std::unordered_map<std::string, WidgetOps> widget_tables;  // as the parts gave them
    std::unordered_map<std::string, StoreOps> store_tables;
    std::unordered_map<const Class*, std::unique_ptr<WidgetOps>> widgets;  // merged with the super classes
    std::unordered_map<const Class*, std::unique_ptr<StoreOps>> data;
    std::unordered_map<const Object*, std::vector<DockingNode>> docking;  // UIScene.DockingStack
};

inline bool is_widget(Runtime& r, const Object* o) { return o && o->is_a(r.impl().widget_type); }
inline Bounds& position_of(Runtime& r, Object* o) {
    return *reinterpret_cast<Bounds*>(o->props + r.impl().fields.position);
}
inline DockingSet& dock_of(Runtime& r, Object* widget) {
    return *reinterpret_cast<DockingSet*>(widget->props + r.impl().fields.dock);
}
inline float* bounds_of(Runtime& r, Object* widget) {
    return reinterpret_cast<float*>(widget->props + r.impl().fields.bounds);
}
inline ScriptArray& children_of(Runtime& r, Object* o) {
    return *reinterpret_cast<ScriptArray*>(o->props + r.impl().fields.children);
}
inline Object* child_of(Runtime& r, Object* o, int32_t i) {
    return static_cast<Object**>(children_of(r, o).data)[i];
}
inline void set_number(Object* o, const char* name, int32_t value) {
    if (const auto to = apt::property(o, name); to.data && to.property->pk == PropKind::Int)
        std::memcpy(const_cast<uint8_t*>(to.data), &value, sizeof value);
}
Object* scene_of(Runtime& r, Object* o);   // 178: the scene of a widget, a scene itself
Object* parent_of(Runtime& r, Object* o);  // 170: the owner, else the scene, null for a scene

inline Face opposite(Face face) { return Face((face + 2) & 3); }  // 0x00c54200

// UIScreenObject.GetPosition, GetBounds, SetPosition. A position in pixels has the origin of the viewport,
// which is always zero here: there is one player and no split screen.
float get_position(Runtime& r, Object* o, Face face, Scale scale, bool zero_origin = false, bool no_padding = false);
float get_extent(Runtime& r, Object* o, bool vertical, Scale scale, bool no_padding = false);
float extent_unit(Runtime& r, Object* o, bool vertical, Scale scale);  // the pixels of one unit of an extent
void set_position(Runtime& r, Object* o, float value, Face face, Scale scale, bool zero_origin = false);
void align_children(Runtime& r, Object* panel, bool vertical, uint8_t where);  // 0 first side, 1 middle, 2 last side
bool viewport_size(Runtime& r, Object* o, float* size);
void change_face(Runtime& r, Object* o, float value, Face face, Scale scale);  // 0x00c23f80, SetPositionValue
// The value of a padding of a docked face, in this unit.
float get_padding(Runtime& r, Object* widget, Face face, PadScale scale = PadScale::Pixels);

void set_padding(Runtime& r, Object* widget, Face face, float value, PadScale scale);

// The steps of UIScene 19C that concern the positions.
void rebuild_docking(Runtime& r, Object* scene);     // 0x00c5f7f0
void resolve_positions(Runtime& r, Object* scene);   // 0x00c7d040
bool faces_resolved(Runtime& r, Object* o, Face face);  // 1C8
void set_scene_flag(Object* scene, const Property* flag, bool on);
bool scene_flag(const Object* scene, const Property* flag);

void add_positions(Runtime& r);

// ---- calls of the scripts ----
// One parameter, given in the order of the declaration.
struct Arg {
    enum Kind { Reference, Number, Flag, Text, Real, Key } kind;
    Object* object = nullptr;
    int32_t number = 0;
    Name name;
    float real = 0.f;
    Arg(Object* o) : kind(Reference), object(o) {}
    Arg(int32_t n) : kind(Number), number(n) {}
    Arg(bool on) : kind(Flag), number(on) {}
    Arg(Name n) : kind(Text), name(n) {}
    Arg(float f) : kind(Real), real(f) {}
    InputEvent input;
    Arg(const InputEvent& i) : kind(Key), input(i) {}
};
void write_args(const Function* fn, uint8_t* parms, const std::vector<Arg>& args);
bool event_call(Runtime& r, Object* o, const char* name, const std::vector<Arg>& args, bool* result = nullptr);
bool delegate_call(Runtime& r, Object* o, const char* name, const std::vector<Arg>& args, bool* result = nullptr);

// ---- states and focus, base_state.cpp ----
Object* active_state(Object* o, const Class* type, int32_t player);  // null type: any state
Object* current_state(Object* o, int32_t player = -1);
bool activate_class(Runtime& r, Object* o, const Class* type, int32_t player, Object** which = nullptr);
bool deactivate_class(Runtime& r, Object* o, const Class* type, int32_t player, Object** which = nullptr);
bool enabled(Runtime& r, Object* o, int32_t player, bool owners);
Object* focused_control(Object* o, bool deep, int32_t player);
Object* last_focused(Object* o, int32_t player);
void make_states(Runtime& r, Object* o);
void enter_first_state(Runtime& r, Object* o, int32_t player);
void add_states(Runtime& r);

// ---- events and sequences, base_sequence.cpp ----
// UIScreenObject.ActivateEventByClass 0x00c634b0. The operations behind the event run at the next step of time, or
// before it returns when it is wanted now.
void fire(Runtime& r, Object* o, int32_t player, const Class* event, Object* activator = nullptr, bool now = false);
bool queue_operation(Runtime& r, Object* op);  // from outside the run of its sequence
bool activate_event(Runtime& r, Object* event, int32_t player, Object* owner, Object* activator, bool now);
// The events of a widget and of its present states, or of one state only.
std::vector<Object*> events_of(Runtime& r, Object* o, const Class* type, Object* state = nullptr);
void tick_sequence(Runtime& r, Object* sequence, float dt);
void make_events(Runtime& r, Object* o);  // 0x00c9f3f0
bool same_map(std::string map, std::string menu);  // whatever their folder, extension and case
bool level_event(Runtime& r, Name event);  // the remote events of the level, true when there is one
void action_class(Runtime& r, const char* path, const ActionOps& ops);
Object* owner_of_sequence(Runtime& r, Object* op);  // UIAction.GetOwner
void add_actions(Runtime& r);
void add_data_actions(Runtime& r);  // base_actions.cpp
void read_variables(Object* op);   // USequenceOp 154, 0x00e0e240: before an operation runs
void write_variables(Object* op);  // 150, 0x00e0e300: after it
const ActionOps& action_ops(Runtime& r, const Object* op);
void action_activated(Runtime& r, Object* op);  // what every operation of the interface does first
void raise_output(Object* op, int32_t i);
bool cursor_position(Runtime& r, int32_t& x, int32_t& y);  // UIRoot.GetCursorPosition
uint32_t level_action(Runtime& r, Object* op);  // for Kismet::interface_action

// ---- animations, base_animation.cpp ----
void tick_animation(Runtime& r, Object* o, float dt);
void tick_animations(Runtime& r, float dt);  // of the widgets that asked for it
void add_animation(Runtime& r);

// ---- navigation, base_navigation.cpp ----
void rebuild_navigation(Runtime& r, Object* o);
bool navigate(Runtime& r, Object* o, Object* sender, Face face, int32_t player);
bool next_control(Runtime& r, Object* o, Object* sender, int32_t player, bool forward);
bool focus_first(Runtime& r, Object* o, Object* sender, int32_t player, bool first);
void add_navigation(Runtime& r);

// ---- keys, base_input.cpp ----
void state_keys(Runtime& r, Object* o, Object* state, int32_t player, bool on);  // a state comes or goes
std::vector<Object*> key_listeners(Runtime& r, Object* scene, Name key, int32_t player);
bool scene_input(Runtime& r, Object* scene, InputEvent event);  // UIScene 23C, true: no scene below may have it
void forget_input(Runtime& r, Object* scene);
void update_input(Runtime& r);
void start_film(Runtime& r, Object* scene, const std::string& name, bool block_input, bool may_skip = false);
void stop_film(Runtime& r, Object* scene);
void event_variables(Runtime& r, Object* event);  // what an event writes in its variables
std::string time_text(float seconds);  // minutes, seconds and hundredths
void tick_game_scene(Runtime& r, Object* scene, bool top, float dt);  // what some classes of scenes add to their tick
bool interface_active(Runtime& r, uint32_t flags);  // IsUIActive 0x00c237a0
bool background_pale(const Runtime& r);  // the game behind the menu loses its colours: SaturateBackground of the scenes
void pass_time(Runtime& r, float dt);
void add_input(Runtime& r);

// ---- scenes, base_scene.cpp ----
int32_t player_count(Runtime& r);              // 0x00c2f990
void track_players(Runtime& r, Object* o);     // the lists with one entry per player
int32_t best_player(Runtime& r, Object* o);    // UIScreenObject.GetBestPlayerIndex
Object* find_child(Runtime& r, Object* o, Name tag, bool deep);
void insert_first(Runtime& r, Object* o, Object* child);  // 0x00c73b30 for a new child: the owners up to the scene are told
void take_children(Runtime& r, Object* o, bool deep);  // the script variables for the widgets of their names
Object* copy_scene(Runtime& r, Object* source);  // runtime.cpp
void own_components(Runtime& r, Object* made);   // for a widget made while the menu runs
Object* scene_by_tag(Runtime& r, Name tag, Object* player);
bool open_disk_scene(Runtime& r, Object* source, Object** opened);
bool close_disk_scene(Runtime& r);
const ConfigKey* engine_setting(Runtime& r, const char* section, const char* key);  // of Engine.ini
void tell_pause(Runtime& r);  // the game must stand still, or go on
Object* initialize_scene(Runtime& r, Object* source, Object* player);
void activate_scene(Runtime& r, Object* scene);
bool deactivate_scene(Runtime& r, Object* scene);
void close_all_scenes(Runtime& r);
bool bind_provider(Runtime& r, Object* provider, Object* source);  // UIDynamicDataProvider
void unbind_provider(Runtime& r, Object* provider);
void leave_level(Runtime& r);  // the scripts hear that the game ends here, then no scene is left
void add_scenes(Runtime& r);
void add_natives(Runtime& r);
void add_bindings(Runtime& r);  // base_binding.cpp
std::vector<Object*> all_children(Runtime& r, Object* o);  // a whole row, then what is under each of them
bool set_dock_parameters(Runtime& r, Object* o, Face face, Object* target, Face target_face, float padding);  // in pixels
bool dock_to(Runtime& r, Object* o, Face face, Object* target, Face target_face, float padding);  // in the unit that the face has
bool scene_active(Runtime& r, Object* scene);
void save_values(Runtime& r, Object* scene);  // UIScene.SaveSceneDataValues 0x00c63f50, and the widgets stay subscribed
// Parse(text, "XL=", number) of the program, 0x010dfa60: small or big letters, at the start of a word. data_stores.cpp
bool number_after(const std::string& text, const char* key, float& out);
inline void restyle(Runtime& r, Object* widget) {
    if (r.impl().probe && r.impl().probe(widget, "restyle", nullptr)) return;
    if (r.impl().restyle) r.impl().restyle(r, widget);
}

}  // namespace amr::ui
