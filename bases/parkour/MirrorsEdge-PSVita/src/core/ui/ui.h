// The interface of the PC game: its scenes, widgets and data stores, read from the player's packages.
// Scripts run in the VM. This header is what the three parts share:
//   base_*.cpp    scenes, positions, focus, input, states, events, animations
//   data_*.cpp    data stores, texts, settings, skins and styles
//   widget_*.cpp  labels, buttons, sliders, images, and the list of what to draw
// Every value of an object stays in its own script properties. What the PC keeps in native memory, outside
// the reach of script, is in Runtime.
//
// The PC dispatches with virtual functions. Here a script class has a table of functions, and an empty entry
// takes the one of the super class. The number behind an entry is the byte offset in the PC vtable.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/objects.h"
#include "core/particle_source.h"
#include "core/props.h"
#include "core/ui/widget_column.h"

namespace amr {
class BinkMovieBackend;
class Vm;
class World;
}

namespace amr::ui {

class Runtime;

enum Face : uint8_t { Left, Top, Right, Bottom, FaceCount };

// Engine.UIRoot.EPositionEvalType, EUIDockPaddingEvalType
enum class Scale : uint8_t { None, PixelViewport, PixelScene, PixelOwner, PercentViewport, PercentOwner, PercentScene };
enum class PadScale : uint8_t { Pixels, PercentTarget, PercentOwner, PercentScene, PercentViewport };
enum class KeyEvent : uint8_t { Pressed, Released, Repeat, DoubleClick, Axis };  // Core.Object.EInputEvent
enum class FieldType : uint8_t { Property, Provider, RangeProperty, Collection, ProviderCollection };

// The layouts of the script structs of the same names. Runtime::start checks the sizes against the packages.
struct Bounds {  // UIScreenValue_Bounds
    float value[FaceCount];
    Scale scale[FaceCount];
    uint8_t invalid[FaceCount];
    uint8_t aspect;
};
struct DockingSet {  // UIDockingSet
    Object* owner;
    Object* target[FaceCount];
    float padding[FaceCount];
    PadScale padding_scale[FaceCount];
    uint32_t locks;  // 1 width, 2 height
    uint8_t target_face[FaceCount];
    uint8_t resolved[FaceCount];
    uint8_t linking[FaceCount];
};
struct DockingNode {  // UIDockingNode
    Object* widget;
    uint8_t face;
};

struct InputEvent {  // InputEventParameters, SubscribedInputEventParameters
    int32_t player = 0;
    int32_t controller = 0;
    Name key;
    KeyEvent event = KeyEvent::Pressed;
    float delta = 0.f;
    float dt = 0.f;
    uint32_t modifiers = 0;  // 1 Alt, 2 Ctrl, 4 Shift
    Name alias;              // what the key means for the widget and its state, such as Clicked
};

// UIProviderFieldValue. The value of one field of a data store.
struct FieldValue {
    FieldType type = FieldType::Property;
    std::string text;
    Object* image = nullptr;
    std::vector<int32_t> rows;
    float current = 0.f, minimum = 0.f, maximum = 0.f, nudge = 0.f;
    bool whole_numbers = false;
    bool set = false;
};

// What a text or an image needs from its style once the state of the widget is known (UICombinedStyleData).
struct StyleValue {
    float text_color[4] = {1, 1, 1, 1};
    float image_color[4] = {1, 1, 1, 1};
    Object* font = nullptr;
    Object* image = nullptr;
    float coordinates[4] = {};  // U V UL VL, all zero: the whole image
    uint32_t attributes = 0;    // 1 bold, 2 italic, 4 underline, 8 shadow, 16 strike
    uint8_t align[2] = {};      // EUIAlignment
    uint8_t clip = 0, clip_align = 0;
    float text_scale[2] = {1, 1};
    float text_spacing[2] = {};
    uint8_t auto_scale = 0;
    float auto_scale_minimum = 0.f;
    float text_padding[2] = {}, image_padding[2] = {};  // StylePadding of each
    // UIImageAdjustmentData of the image, across then down. Its ProtectedRegion is zero in every package of the game.
    uint8_t image_adjust[2] = {}, image_align[2] = {};  // EMaterialAdjustmentType, EUIAlignment
    const Object* data = nullptr;  // the UIStyle_Data that all this comes from
};

// One textured rectangle, in pixels of the viewport. Drawn in the order of the list.
struct Quad {
    Object* texture = nullptr;  // Texture2D or Material, null: plain colour
    float x[4], y[4];           // left top, right top, right bottom, left bottom
    float u0, v0, u1, v1;
    float color[4];             // linear, alpha included
    uint8_t blend = 0;          // EBlendMode
    int16_t column = -1;        // the column of a menu: `texture` is its material, its numbers are in DrawList.columns
    bool opacity = false;       // the one channel of `texture` is the opacity of `color`
    int16_t depth = 0;          // of the widget: inside a scene the larger ones are drawn first
};
struct DrawList {
    std::vector<Quad> quads;
    std::vector<Column> columns;
    float alpha = 1.f;  // of the widget that draws now, with the ones of its owners
    float away = 0.f;   // its ZDepth, with the ones of its owners
    void clear() { quads.clear(), columns.clear(); }
};

// UIScreenObject, UIObject and UIScene. `self` is always the widget or the scene.
struct WidgetOps {
    bool (*set_enabled)(Runtime&, Object* self, bool on, int32_t player) = nullptr;                      // 12C
    bool (*activate_state)(Runtime&, Object* self, Object* state, int32_t player) = nullptr;             // 130
    bool (*deactivate_state)(Runtime&, Object* self, Object* state, int32_t player) = nullptr;           // 134
    bool (*can_accept_focus)(Runtime&, Object* self, int32_t player) = nullptr;                          // 15C
    bool (*set_focus)(Runtime&, Object* self, Object* sender, int32_t player) = nullptr;                 // 160
    bool (*focus_first)(Runtime&, Object* self, Object* sender, int32_t player, bool first) = nullptr;   // 148, 14C
    bool (*next_control)(Runtime&, Object* self, Object* sender, int32_t player, bool next) = nullptr;   // 150, 154
    bool (*navigate)(Runtime&, Object* self, Object* sender, Face face, int32_t player) = nullptr;       // 158
    bool (*set_focus_to_child)(Runtime&, Object* self, Object* child, int32_t player) = nullptr;         // 164
    bool (*kill_focus)(Runtime&, Object* self, Object* sender, int32_t player) = nullptr;                // 168
    void (*skin_changed)(Runtime&, Object* self) = nullptr;                                              // 1AC
    void (*initialize)(Runtime&, Object* self, Object* scene, Object* owner) = nullptr;                  // 120
    void (*auto_navigation)(Runtime&, Object* self) = nullptr;                                           // 1CC
    void (*position_changed)(Runtime&, Object* self) = nullptr;                                          // 1D8
    void (*refresh_formatting)(Runtime&, Object* self) = nullptr;                                        // 1DC
    void (*resolution_changed)(Runtime&, Object* self, const float* before, const float* now) = nullptr; // 1E0
    void (*invalidate_position)(Runtime&, Object* self, Face face) = nullptr;                            // 1E8
    void (*pre_render)(Runtime&, Object* self) = nullptr;                                                // 1EC
    void (*render_children)(Runtime&, Object* self, DrawList& out) = nullptr;                            // 1F4
    bool (*input_key)(Runtime&, Object* self, const InputEvent& input) = nullptr;                        // 200
    bool (*input_axis)(Runtime&, Object* self, const InputEvent& input) = nullptr;                       // 204
    bool (*gain_focus)(Runtime&, Object* self, Object* sender, int32_t player, bool to_child) = nullptr; // 20C
    bool (*lose_focus)(Runtime&, Object* self, Object* sender, int32_t player) = nullptr;                // 210
    // UIObject
    void (*value_changed)(Runtime&, Object* self, int32_t player, int32_t flags) = nullptr;              // 218
    void (*render)(Runtime&, Object* self, DrawList& out) = nullptr;                                     // 260
    void (*style_subscribers)(Runtime&, Object* self) = nullptr;                                         // 26C
    void (*before_docking)(Runtime&, Object* self) = nullptr;                                            // 288, before its faces
    void (*style_resolved)(Runtime&, Object* self, Object* style, bool changed) = nullptr;               // 270
    bool (*add_docking_node)(Runtime&, Object* self, std::vector<DockingNode>& stack, Face face) = nullptr;  // 28C
    void (*resolve_face)(Runtime&, Object* self, Face face) = nullptr;                                   // 290
    // The interface UIDataStoreSubscriber of a widget.
    bool (*refresh_value)(Runtime&, Object* self, int32_t binding) = nullptr;
    bool (*save_value)(Runtime&, Object* self, int32_t binding) = nullptr;
    void (*bound_stores)(Runtime&, Object* self, std::vector<Object*>& out) = nullptr;
    void (*show_value)(Runtime&, Object* self) = nullptr;  // the binding is resolved: give it to the component, 118
    void (*clear_stores)(Runtime&, Object* self) = nullptr;
    // The keys that the class understands, for the lookup of the input aliases. Names of the DefaultUI and
    // BaseUI configuration: Clicked, NextControl, NavFocusUp... Each class adds its own after the super's: 1B0
    void (*action_names)(Runtime&, Object* self, std::vector<Name>& out) = nullptr;
};

// UIDataProvider and UIDataStore. `field` is the text behind the name of the store: ProfileData.Sensitivity
struct StoreOps {
    bool (*get)(Runtime&, Object* self, const std::string& field, FieldValue& out) = nullptr;            // 118
    bool (*set)(Runtime&, Object* self, const std::string& field, const FieldValue& value) = nullptr;    // 11C
    // The rows of a collection, such as TdMaps: the numbers of the elements, in their order.
    bool (*rows)(Runtime&, Object* self, const std::string& field, std::vector<int32_t>& out) = nullptr;
    bool (*cell)(Runtime&, Object* self, const std::string& field, int32_t row, Name tag, FieldValue& out) = nullptr;
    bool (*enabled)(Runtime&, Object* self, const std::string& field, int32_t row) = nullptr;  // can this row be chosen
    // 0x14 of its elements: this list is in an order of the store, not in the one of its columns.
    bool (*sorts)(Runtime&, Object* self, const std::string& field) = nullptr;
    void (*registered)(Runtime&, Object* self, Object* player) = nullptr;                                // 14C
    void (*unregistered)(Runtime&, Object* self, Object* player) = nullptr;                              // 150
    bool (*save)(Runtime&, Object* self) = nullptr;
};

// The tables. Each part fills its own classes once, before Runtime::start. `path` is "Engine.UILabel".
void widget_class(Runtime&, const char* path, const WidgetOps& ops);
void store_class(Runtime&, const char* path, const StoreOps& ops);

// Lives while a menu needs it. Without one there is no object, no package and no work in a tick.
class Runtime {
public:
    Runtime(World& world, Vm& vm);
    ~Runtime();
    Runtime(const Runtime&) = delete;
    Runtime& operator=(const Runtime&) = delete;

    // Makes the interaction, the scene client, the data store client and the skin, and binds the natives of
    // the three parts. The packages of the interface must be linked already.
    bool start(std::string* error);

    World& world;
    Vm& vm;
    Object* interaction = nullptr;  // Engine.UIInteraction
    Object* client = nullptr;       // TdGame.TdGameUISceneClient
    Object* stores = nullptr;       // Engine.DataStoreClient
    Object* skin = nullptr;         // the active Engine.UISkin
    // What the menus ask of the engine, as the game must run it: "start edge_p?LoadCheckpoint=After_Intro?Game=...",
    // "open takedown_p?LoadSaveGame=1?quiet", "disconnect", "quit".
    std::function<void(const std::string&)> command;
    // The full-screen player of films, the one of the game; without it no film of the menus starts.
    BinkMovieBackend* films = nullptr;

    // The merged table of a class. The address stays good until the class leaves.
    const WidgetOps& ops(const Object* widget);
    const StoreOps& store_ops(const Object* store);

    // ---- base ----
    // The resolved edges of a widget, in pixels of the viewport, after the last scene update.
    const float* edges(const Object* widget) const;  // four floats, of RenderBounds
    // Ask for work at the next update of the scene of this widget (UIScene 190).
    enum Request : uint32_t { Docking = 1, Positions = 2, Navigation = 4, Styles = 16, Formatting = 32 };
    void request(Object* widget, uint32_t what);
    bool has_state(const Object* widget, const char* state_class, int32_t player = 0) const;
    Object* focused(const Object* container, int32_t player = 0) const;
    // The meaning of a key for this class in its present state, none when the class ignores the key.
    Name alias(Object* widget, Name key);
    // Fires the UI events of this class in the sequence of the widget (UIEvent_OnClick and so on).
    bool fire(Object* widget, const char* event_class, int32_t player, Object* activator = nullptr);
    bool sound(Name cue, int32_t player);  // true: the skin has this name
    // Calls a delegate such as "OnClicked". `result` receives a bool result. False when nobody listens.
    bool delegate(Object* object, const char* name, const std::vector<uint8_t>& parameters, bool* result = nullptr);
    const float* viewport() const { return viewport_; }  // width, height

    bool open(Object* scene, int32_t player, Object** opened);
    bool close(Object* scene);
    bool key(Name key, KeyEvent event, float amount, float dt);  // true: a scene used it, the game must not
    void tick(float dt);
    void resize(float width, float height);
    // A copy of the scene with every position resolved, and nothing else run. For tests and tools.
    Object* place(Object* source, float width, float height);
    void draw(DrawList& out);

    // ---- data ----
    // The store and the field behind "<OnlinePlayerData:ProfileData.Sensitivity>".
    Object* store(const std::string& markup, Object* scene, std::string* field);
    bool read(const std::string& markup, Object* scene, FieldValue& out);
    bool write(const std::string& markup, Object* scene, const FieldValue& value);
    // A UIDataStoreBinding struct of `widget`: subscribe to its store, or leave it.
    void bind(Object* widget, const char* binding_property);
    void unbind(Object* widget, const char* binding_property);
    // The value of a UIStyleReference of `widget` for the state on top of its stack.
    bool style(Object* widget, const char* reference_property, StyleValue& out);
    bool style(Object* widget, const uint8_t* reference, StyleValue& out);
    std::string localize(const std::string& section, const std::string& key, const std::string& package);

    struct Impl;  // base.h
    Impl& impl() { return *impl_; }
    bool bind_layout(std::string* error);  // the first step of start: the layouts against the linked classes

private:
    std::unique_ptr<Impl> impl_;
    float viewport_[2] = {960.f, 544.f};
};

// Each part registers its tables and its script natives here.
void add_base(Runtime&);
void add_data(Runtime&);
void add_widgets(Runtime&);

}  // namespace amr::ui
