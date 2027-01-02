// The local player: the host-side part of UGameEngine's local player spawn and
// the per-frame PlayerController.PlayerTick path.
//
// The cooked script has the whole client side: Engine.PlayerController.
// InitInputSystem creates `new(self) InputClass` (AliceGame.AlicePlayerInput),
// SpawnPlayerCamera spawns `CameraClass` (AliceGame.AlicePlayerCamera) and
// PlayerTick runs PlayerInput.PlayerInput -> PlayerMove -> ProcessMove. What
// the script cannot do is create the ULocalPlayer itself: that object is made
// by the engine's native Engine.LocalPlayer.SpawnPlayActor (SUB_8257CCC0) and
// is the UPlayer the controller's `Player` property points at. This class
// performs that step and drives PlayerTick once per frame after the world's
// actor ticks, as the engine's viewport tick does.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "vm.h"

namespace amr {

class World;

// Physical PS Vita gameplay buttons, as a device-independent mask. Each bit is
// fed to the cooked Xe-AliceInput.ini Engine.PlayerInput.Bindings entry of the
// Xbox key it stands for (the last binding of a key wins, as input_key reads
// them). XboxTypeS_Back (CheshireCatAppear | TryToCancelMatinee |
// togglephysicsmode) is deliberately unmapped.
enum LivePadButton : uint32_t {
    kLivePadCross     = 1u << 0,   // XboxTypeS_A: Jump / held Float / contextual Umbrella
    kLivePadSquare    = 1u << 1,   // XboxTypeS_X: Vorpal Blade + StartContextAction
    kLivePadCircle    = 1u << 2,   // XboxTypeS_RightShoulder: Butterfly Dodge
    kLivePadTriangle  = 1u << 3,   // XboxTypeS_LeftShoulder: held Shrink / UnShrinking
    kLivePadL         = 1u << 4,   // XboxTypeS_LeftTrigger: held lock-on / TogglePOI
    kLivePadR         = 1u << 5,   // XboxTypeS_RightTrigger: Pepper / range weapon fire
    kLivePadDpadDown  = 1u << 6,   // XboxTypeS_B: Clock Bomb
    kLivePadDpadLeft  = 1u << 7,   // XboxTypeS_RightThumbstick: FPS aim toggle
    kLivePadDpadRight = 1u << 8,   // XboxTypeS_Y: secondary / heavy
    kLivePadDpadUp    = 1u << 9,   // XboxTypeS_DPad_Up: range weapon switch
    kLivePadSelect    = 1u << 10,  // XboxTypeS_LeftThumbstick: L3 / Hysteria substitute;
                                   // the caller masks it out during a Start+Select quit chord
};
constexpr uint32_t kLivePadAllButtons = (1u << 11) - 1;
// The cooked key a single LivePadButton bit drives, or nullptr for anything else.
const char* live_pad_button_key(uint32_t button);
// Live-mode allowlist for one binding clause (with or without its OnRelease
// prefix). Only the cooked gameplay verbs of the mapped keys pass; cheat,
// debug, console, quit and conditional `On <button>` clauses are rejected.
bool live_pad_clause_allowed(std::string_view clause);

// One physical sample; Vita bytes (centre 128, up 0), and the clamped
// simulation delta. Host transcripts use: dt lx ly rx ry context_down
// [buttons], where the optional 7th column is a LivePadButton mask in decimal
// or 0x-prefixed hex.
struct PadSample {
    float dt = 1.f / 30.f;
    int lx = 128, ly = 128, rx = 128, ry = 128;
    bool context_down = false;
    bool left_click = false;
    uint32_t buttons = 0;  // LivePadButton mask; 0 keeps the legacy context/L3 path
    uint32_t again = 0;    // of those, let go and pressed again since the last sample
};
bool parse_pad_script(const std::string& text, std::vector<PadSample>* out, std::string* why);
// Keep the signed, normalized sample until the receiver chooses between
// the binding's axial deadzone and a paired stick calibration.
struct PadBindingAxis {
    float raw, deadzone, speed;
    operator float() const;
};
PadBindingAxis pad_binding_axis(int value, bool invert, float deadzone, float speed = 1.f);
void shape_look_stick(int& rx, int& ry, float sensitivity, bool invert_y);

// The Vita peeks overlapping histories at 30 Hz. Keep hardware levels separate
// from levels observed by the last unpaused MeParkourInput::update. Sample is
// SceCtrlData on device, or the same fields in a host replay.
template<class Sample>
struct MeLivePad {
    Sample last{};
    uint32_t pressed = 0, released = 0, menu_consumed = 0;
    uint32_t again = 0;  // held at the last tick, let go and pressed again since: this tick gets both, as on the PC
    static constexpr int kDepth = 64;  // all that the driver keeps: a tap in a long frame is far back

    MeLivePad() { neutral(); }

    template<class Peek>
    bool poll(Sample& pad, Peek peek) {
        Sample history[kDepth]{};
        int n = peek(history, initialized ? kDepth : 1);
        pressed = released = 0;
        // A tied history has no identifiable newest end. Ask for the
        // current level alone instead of replaying ambiguous old edges.
        if (n > 1 && history[0].timeStamp == history[n - 1].timeStamp)
            n = peek(history, 1);
        if (n <= 0) {
            if (++failures == 3) {
                neutral();
                initialized = false;
                deferred = menu_consumed = 0;
            }
            pad = last;
            return false;
        }
        failures = 0;
        const bool reversed = newer(history[0].timeStamp, history[n - 1].timeStamp);
        for (int i = 0; i < n; ++i) {
            const auto& next = history[reversed ? n - 1 - i : i];
            // Only the newest level can correct a duplicate timestamp.
            // Replaying the tail of an overlapping peek would invent taps.
            if (initialized && !newer(next.timeStamp, last.timeStamp) &&
                !(i == n - 1 && next.timeStamp == last.timeStamp)) continue;
            pressed |= next.buttons & ~last.buttons;
            released |= last.buttons & ~next.buttons;
            last = next;
            initialized = true;
        }
        menu_consumed &= last.buttons & ~pressed;
        pad = last;
        return true;
    }

    uint32_t gameplay(bool paused, bool was_paused) {
        if (paused) {
            // No simulation tick during the menu. A release must survive
            // even if the same key is held again before resuming.
            released_in_menu |= delivered & (~last.buttons | pressed);
            deferred = again = 0;
            return 0;
        }
        // Ignore completed menu taps. Resume with physical holds, except
        // for the menu key itself, which stays consumed until released.
        const uint32_t taps = was_paused ? 0 : pressed;
        const uint32_t active = (last.buttons | taps | deferred) & ~menu_consumed;
        again = delivered & taps & active & ~released_in_menu;
        deferred = delivered & (pressed | released_in_menu) & active & ~again;
        released_in_menu = 0;
        delivered = active & ~deferred;
        return delivered;
    }

private:
    static bool newer(uint64_t a, uint64_t b) {
        return a != b && (a - b) < (uint64_t{1} << 63);
    }
    void neutral() {
        last.buttons = 0;
        last.lx = last.ly = last.rx = last.ry = 128;
    }
    bool initialized = false;
    int failures = 0;
    uint32_t delivered = 0, deferred = 0, released_in_menu = 0;
};

struct PlayerCameraPOV {
    Vec3 location{};
    Rot3 rotation{};
    float fov = 0.f;
    float usual_fov = 0.f;  // DefaultFOV of the camera, 0: no camera
    // FOV over DefaultFOV, as the PC makes it for each view (0x00B40245). It holds the lower one at 0.01.
    float zoom() const { return fov > 0.f && usual_fov > 0.f ? fov / (usual_fov < .01f ? .01f : usual_fov) : 1.f; }
};
bool read_camera_cache(Object* camera, PlayerCameraPOV* out);
bool read_view_target(Object* camera, PlayerCameraPOV* out);  // ViewTarget.POV, before the cache is filled
// PlayerController.GetPlayerViewPoint: the camera as it was last placed, else what the player looks through.
PlayerCameraPOV me_player_view(World& world, Object* controller);
bool is_first_person_view(Vm& vm, Object* controller);
void register_ability_camera_natives(Vm& vm);
void register_live_camera_natives(Vm& vm);
void register_previous_ability_camera_natives(Vm& vm);
void clear_camera_preset_references(World& world, const ObjectSet& removed);
void release_world_camera_presets(World& world);

// A context-button sample, not a generic Use command. Shipped Xe-AliceInput.ini
// Engine.PlayerInput.Bindings (XboxTypeS_X/C) executes StartContextAction on
// press, with no context release command. Other commands on those keys are out
// of this bounded adapter's scope. Vita's proposed binding is SQUARE.
struct ContextActionResult {
    bool accepted = false;      // usable local controller; sample was consumed
    bool changed = false;       // press/release edge, not a repeated hold
    bool pressed = false;
    bool dispatched = false;    // a press called the state-resolved script event
    bool script_ok = false;     // event returned without VM error, NOT event success
    bool context_started = false; // observed bContextActionStarted after dispatch
};

// The outcome of one apply_live_keys sample. `context` describes the Square
// edge (StartContextAction is one clause of the cooked XboxTypeS_X binding).
struct LiveKeysResult {
    bool accepted = false;     // usable local controller and input
    bool active = false;       // gameplay active and no UI capture or pause
    uint32_t held = 0;         // logical keys held after this sample
    uint32_t pressed = 0;      // press edges delivered this sample
    uint32_t released = 0;     // release edges delivered this sample
    uint32_t blocked = 0;      // physically held, waiting for a fresh press
    uint32_t handled = 0;      // edges for which an allowed clause found a handler
    int rejected_clauses = 0;  // clauses refused by the live-mode allowlist
    ContextActionResult context;
};

// Device samples contain no transforms, actor pointers or route state. Capture
// after writing the frame's input and before PlayerTick mutates the axes.
struct LocalInputSample {
    // aBaseY, aStrafe, aTurn, aLookUp, aUp, aMouseX, aMouseY, in that order.
    std::array<float, 7> axes{};
    bool context_down = false;
};

// Player FExec fallback, restricted to supported reflected parameter kinds.
void native_should_show_skip_ui(Vm&, Frame&, Object*, uint8_t*);
bool player_script_exec(World& world, Object* controller, std::string_view command);

enum class InputKeyPhase { Pressed, Released, Repeat };
enum class InputKeyEvent { Pressed, Released, Repeat };
bool update_input_key_level(Object* input, Name key, InputKeyEvent event);
bool input_key_is_down(Object* input, Name key);

class LocalPlayer {
public:
    LocalPlayer(World& world, Vm& vm);
    ~LocalPlayer();

    // Sets PlayerController.Player, then calls InitInputSystem (which creates
    // PlayerInput) and SpawnPlayerCamera (which creates PlayerCamera and calls
    // InitializeFor). Both must exist before GameInfo.PostLogin reaches
    // RestartPlayer: AliceGameInfo.SpawnDefaultPawnFor calls
    // NewPlayer.PlayerCamera.InitializeFor(ResultPawn). Returns false with *why
    // when Engine.LocalPlayer or the controller is unusable.
    bool create(Object* controller, std::string* why);
    // The Engine.LocalPlayer alone, before a controller exists: the PC has it before the first map.
    Object* make_object(std::string* why);

    Object* object() const { return object_; }
    Object* controller() const { return controller_; }
    Object* player_input() const { return input_; }
    Object* player_camera() const { return camera_; }
    // Clears the objects in `removed`. Returns true when the player lost its
    // engine object, controller or input, so the world must drop it.
    bool forget_unloaded_objects(const ObjectSet& removed);
    void visit_objects(const std::function<void(Object*)>& visit) const {
        for (auto* o : {object_, controller_, input_, camera_}) if (o) visit(o);
    }
    int ticks() const { return ticks_; }

    // Raw input axes as the input device writes them before PlayerInput runs:
    // aBaseY (forward), aStrafe, aTurn, aLookUp, aUp, aMouseX, aMouseY. A value
    // of 1 is a full deflection. Unknown names are ignored.
    void set_axis(const char* axis, float value);
    void set_axis(const char* axis, PadBindingAxis binding);
    float axis(const char* axis) const;
    LocalInputSample sample_input() const;
    // Apply after begin_frame, through the same public axes/button edge path.
    ContextActionResult apply_input(const LocalInputSample& sample);
    // Zeroes every axis, the state of the input device at the start of a frame.
    void begin_frame();
    // Axes, then buttons. Buttons go through apply_live_keys(held, true) when
    // sample.buttons != 0, a live key is still held, or use_live_buttons(true);
    // context_down folds into kLivePadSquare and left_click into kLivePadSelect
    // there, so a Square press reaches StartContextAction exactly once.
    // Otherwise the legacy context_down / left_click adapters run unchanged.
    ContextActionResult apply_pad(const PadSample& sample);
    void use_live_buttons(bool on) { use_live_buttons_ = on; }
    // Full gameplay buttons: `held` is the LivePadButton mask physically down.
    // Each press/release edge updates PlayerInput.PressedKeys first, then runs
    // the cooked binding through the live-mode clause allowlist. While
    // !gameplay_active, a UI capture or a gameplay pause, no press edge is
    // delivered and every held key is released (its OnRelease clauses run);
    // a key still held then needs a physical release before it can press
    // again. XboxTypeS_Back is never dispatched.
    LiveKeysResult apply_live_keys(uint32_t held, bool gameplay_active);
    // Focus loss / world reset: release every live key now. With a live
    // controller the release edges dispatch; otherwise only key levels clear.
    // Keys still physically held need a fresh press afterwards.
    void release_live_keys();
    uint32_t live_held_mask() const { return live_held_mask_; }
    bool input_key(Name key, InputKeyPhase phase);
    // Same CameraCache.POV read by the cooked GetCameraViewPoint.
    bool camera_pov(PlayerCameraPOV* out) const;
    std::string pad_diagnostic(int frame, const PadSample& sample) const;

    // Supply down every frame from either replay or a pad adapter. Holds never
    // retrigger; release rearms only (EndContextAction is a script lifecycle
    // event, not the button-up handler). begin_frame clears axes, not buttons.
    // A failed press is consumed until release, just like a physical edge.
    ContextActionResult set_context_button(bool down);

    // Engine.PlayerController.PlayerTick(DeltaTime) through the script event,
    // which dispatches to the controller state's PlayerTick (AlicePlayerController
    // overrides it and calls its super).
    void tick(float dt);
    // The ME first-person camera reads the animated eye and camera joints.
    // World calls this after evaluating the pawn's animation for the frame.
    void update_camera(float dt);

private:
    // Legacy fixed-step probe POV. Live pad uses the cooked UpdateCamera
    // instead; both movement projection and rendering read CameraCache.POV.
    void sync_camera();
    struct BindingRun {
        // A run is a live pad edge: clauses pass the allowlist and never reach
        // the CheatManager.
        Name observe;                 // clause verb whose dispatch is recorded
        bool observed = false;        // `observe` selected a handler
        bool observed_ok = false;     // ...and its event returned without VM error
        bool handled = false;
        int rejected = 0;
    };
    bool run_binding(Name key, InputKeyPhase phase, BindingRun* run);
    // One edge of a live key: PressedKeys level first, then the binding.
    void live_key_edge(uint32_t button, bool down, LiveKeysResult* result);

    World& world_;
    Vm& vm_;
    Object* object_ = nullptr;
    Object* controller_ = nullptr;
    Object* input_ = nullptr;
    Object* camera_ = nullptr;
    int ticks_ = 0;
    std::vector<Name> pressed_keys_;
    bool context_down_ = false;
    bool left_click_ = false;
    bool live_pad_ = false;
    bool use_live_buttons_ = false;
    uint32_t live_held_mask_ = 0;     // logical keys whose press was delivered
    uint32_t live_blocked_mask_ = 0;  // held through an inactive sample; need re-press
};

}  // namespace amr
