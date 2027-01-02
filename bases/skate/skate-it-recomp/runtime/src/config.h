#pragma once
#include <string>

// User settings, persisted to skateit.ini and edited in the Esc menu.
namespace config {

enum Aspect { ASPECT_16_9 = 0, ASPECT_4_3 = 1, ASPECT_STRETCH = 2 };
enum ControlScheme { SCHEME_SKATE3 = 0, SCHEME_WIIMOTE = 1 };
enum ButtonPrompts { PROMPTS_AUTO = 0, PROMPTS_WII = 1, PROMPTS_XBOX = 2 };
enum MenuChord { CHORD_RB_START = 0, CHORD_BACK_START = 1, CHORD_NONE = 2 };

struct Settings {
    // Display
    int window_width = 1280;
    int window_height = 720;
    bool fullscreen = false;
    bool vsync = false;       // presentation runs on the game thread; the FPS cap paces frames
    int fps_cap = 60;         // presented frames per second, 0 = unlimited
    // Gameplay draws every simulation step (60 fps instead of 30) and the
    // renderer blends extra frames up to the FPS cap.
    bool unlock_framerate = false;
    int aspect = ASPECT_16_9;

    // Rendering
    int render_scale = 2;     // internal resolution = 640x528 * scale
    int msaa = 4;             // 1 (off), 2, 4, 8
    bool fxaa = false;
    int anisotropy = 8;       // 1..16
    bool bilinear_copies = true;

    // Game post-processing (each pass can be turned off)
    bool pp_bloom = true;
    bool pp_depth_of_field = true;
    bool pp_color_grading = true;
    bool pp_vignette = true;
    bool pp_wipeout_effect = true;
    bool pp_skater_shadow = true;

    // Audio
    int master_volume = 100;  // percent
    bool mute_unfocused = false;

    // Controls
    int control_scheme = SCHEME_SKATE3;
    int button_prompts = PROMPTS_AUTO;  // Auto: controller icons while a gamepad is connected
    bool keyboard_mouse = true;   // keyboard/mouse act as a virtual Xbox pad
    float stick_deadzone = 0.20f;
    float flick_sensitivity = 1.0f;
    float mouse_sensitivity = 1.0f;
    bool invert_flick_y = false;
    bool late_flips = true;             // tricks in mid-air (read when the game starts)
    int falling = 1;                    // how easily the skater falls: 0 original, 1 realistic, 2 hard
    bool landing_trick_delay = false;   // the game's own moments without tricks / manuals
    bool rumble = true;
    int menu_chord = CHORD_RB_START;
};

extern Settings s;
extern std::string path;

void load(const std::string& file);
void save();

}  // namespace config
