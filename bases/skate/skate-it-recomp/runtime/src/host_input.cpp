// Host input -> emulated Wii Remote + Nunchuk, with Skate 3 style controls.
//
// All devices are folded into one virtual Xbox pad: an SDL gamepad (XInput /
// Windows.Gaming.Input on Windows, evdev/hidapi elsewhere) and, optionally,
// keyboard & mouse with the same binds as the Skate 3 recomp
// (WASD = left stick, mouse / IJKL = right stick, Space/C/E/F = A/B/X/Y,
// LMB/RMB = RT/LT, Q/R = LB/RB, Tab/Return = Back/Start, arrows = D-pad).
//
// Skate 3 scheme: left stick steers and spins (Nunchuk stick), right stick
// does Flick-It tricks and manuals, A/X push, B brakes, LT/RT grab,
// LB/RB = Wii 1/2, Start/Back = Wii +/-, D-pad = D-pad.

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <deque>
#include <vector>

#include "config.h"
#include "controls.h"
#include "flickit.h"
#include "input.h"
#include "input_script.h"
#include "log.h"
#include "memory.h"

namespace overlay {
bool is_open();
void toggle();
}
namespace game_hooks {
bool in_gameplay();
}
namespace render {
bool profile_icon_screen();
}

uint64_t sim_step();  // game_hooks.cpp
bool sim_on_ground();
int surface_slope();
double sim_air_time();  // seconds since the skater left the ground, 0 = not in the air
int grind_end();         // the end of the board the skater grinds on: 1 nose, 2 tail, 0 neither

namespace host_input {

bool g_test_input = false;

namespace {

struct Pad {
    float lx = 0, ly = 0, rx = 0, ry = 0, lt = 0, rt = 0;  // y up
    bool a = false, b = false, x = false, y = false, lb = false, rb = false;
    bool back = false, start = false, guide = false, l3 = false, r3 = false;
    bool up = false, down = false, left = false, right = false;
    bool pad_flick = false;  // rx / ry are the controller's right stick
};

SDL_Gamepad* g_pad = nullptr;
input_script::PadState g_script_pad;
controls::Overrides g_ovr;
std::deque<flickit::Result> g_gestures;
double g_get_up_asked = 0;  // last face button press or flick
float g_mouse_stick[2] = {0, 0};
float g_cursor[2] = {0, 0};  // menu cursor in screen space (-1..1 over the game picture)
bool g_cursor_hidden = false, g_relative_mouse = false;
uint64_t g_ignore_motion_until = 0;  // SDL ticks (ns)
bool g_chord_down = false;
bool g_rumbling = false;
float g_tilt[2] = {0, 0};
float g_prev_ry = 0;

// Every movement of the right stick, as reported by the controller, since the
// last update: a flick is over in 30-60 ms, and looking at the stick only once
// per update misses parts of it when the PC is busy.
struct StickSample { double t; float x, y; };
std::vector<StickSample> g_stick_trail;
float g_stick_raw[2] = {0, 0};
double g_flick_until = 0;

float deadzone(float v, float dz) {
    float a = std::fabs(v);
    if (a <= dz) return 0.0f;
    return std::copysign(std::fmin(1.0f, (a - dz) / (1.0f - dz)), v);
}

// Radial deadzone keeps diagonal flicks accurate.
void stick_dz(float& x, float& y, float dz) {
    float m = std::hypot(x, y);
    if (m <= dz) { x = y = 0; return; }
    float s = std::fmin(1.0f, (m - dz) / (1.0f - dz)) / m;
    x *= s;
    y *= s;
}

void open_pad(SDL_JoystickID id) {
    if (g_pad) return;
    g_pad = SDL_OpenGamepad(id);
    if (g_pad) LOG_INFO("input: controller '%s'", SDL_GetGamepadName(g_pad));
}

// Manual / nose manual from the right stick: + = manual (pulled down), - = nose
// manual. Pulled part of the way (up to 85%) and kept there, it is a manual, in
// any situation; pulled to the edge it is the set-up for a trick, which starts no
// manual but does not end one either.
float manual_value(float x, float y, double now) {
    static float ref_x = 0, ref_y = 0;
    static double ref_t = 0;
    static int on = 0;  // 1 manual, -1 nose manual
    if (std::hypot(x - ref_x, y - ref_y) > 0.12f || std::hypot(ref_x, ref_y) < 0.07f || std::hypot(x, y) < 0.07f) {  // still moving, or at rest
        ref_x = x;
        ref_y = y;
        ref_t = now;
    }
    float down = -y, depth = std::fabs(y);
    if (on && (down * (float)on < 0.05f || depth < std::fabs(x) * 0.35f)) on = 0;
    // (A set-up for a trick can rest for a moment before the edge, too.)
    double settle = depth < 0.45f ? 0.05 : 0.13;
    if (!on && now - ref_t > settle && depth >= 0.07f && depth > std::fabs(x) * 0.6f && std::hypot(x, y) < 0.85f)
        on = down > 0 ? 1 : -1;
    static const bool dbg = getenv("SKATEIT_DEBUG_STICK") != nullptr;
    static float px = 0, py = 0;
    if (dbg && std::hypot(x - px, y - py) > 0.03f) {
        px = x; py = y;
        LOG_INFO("stick %.2f %.2f t %.3f ref %.2f %.2f age %.3f on %d step %llu", x, y, now, ref_x, ref_y, now - ref_t, on, (unsigned long long)sim_step());
    }
    // (The game starts no manual on a request under 0.6; from about 0.8 the tail
    // scrapes on the ground, which is left to the stick's edge, see update.)
    return on ? (0.64f + 0.1f * std::clamp(std::fabs(down) / 0.6f, 0.0f, 1.0f)) * (float)on : 0.0f;
}

// The game pushes only if the button goes down on the ground. Pressed shortly
// before landing, it is pressed again (or for the first time) at the landing.
uint16_t early_push(uint16_t b, double now) {
    static bool was = false;
    static double early = -10, up = -10, down = -10;  // pressed in the air; replay: released from / pressed until
    bool held = b & input::BTN_A, ground = sim_on_ground();
    if (!game_hooks::in_gameplay() || config::s.landing_trick_delay) {
        early = up = down = -10;
        was = held;
        return b;
    }
    if (held && !was) {
        early = ground ? -10 : now;
        down = -10;
    }
    was = held;
    if (ground && now - early < 0.4) {
        early = -10;
        up = held ? now + 0.035 : now;  // (a held button has to come up first)
        down = up + 0.06;
    }
    if (now >= down) return b;
    return now < up ? b & (uint16_t)~input::BTN_A : b | input::BTN_A;
}

Pad read_pad(SDL_Window* win) {
    Pad p;
    float pad_rx = 0, pad_ry = 0;
    if (g_pad) {
        auto ax = [&](SDL_GamepadAxis a) { return SDL_GetGamepadAxis(g_pad, a) / 32767.0f; };
        auto bt = [&](SDL_GamepadButton b) { return SDL_GetGamepadButton(g_pad, b); };
        p.lx = ax(SDL_GAMEPAD_AXIS_LEFTX);
        p.ly = -ax(SDL_GAMEPAD_AXIS_LEFTY);
        p.rx = ax(SDL_GAMEPAD_AXIS_RIGHTX);
        p.ry = -ax(SDL_GAMEPAD_AXIS_RIGHTY);
        p.lt = std::fmax(0.0f, ax(SDL_GAMEPAD_AXIS_LEFT_TRIGGER));
        p.rt = std::fmax(0.0f, ax(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));
        p.a = bt(SDL_GAMEPAD_BUTTON_SOUTH);
        p.b = bt(SDL_GAMEPAD_BUTTON_EAST);
        p.x = bt(SDL_GAMEPAD_BUTTON_WEST);
        p.y = bt(SDL_GAMEPAD_BUTTON_NORTH);
        p.lb = bt(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
        p.rb = bt(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
        p.back = bt(SDL_GAMEPAD_BUTTON_BACK);
        p.start = bt(SDL_GAMEPAD_BUTTON_START);
        p.guide = bt(SDL_GAMEPAD_BUTTON_GUIDE);
        p.l3 = bt(SDL_GAMEPAD_BUTTON_LEFT_STICK);
        p.r3 = bt(SDL_GAMEPAD_BUTTON_RIGHT_STICK);
        p.up = bt(SDL_GAMEPAD_BUTTON_DPAD_UP);
        p.down = bt(SDL_GAMEPAD_BUTTON_DPAD_DOWN);
        p.left = bt(SDL_GAMEPAD_BUTTON_DPAD_LEFT);
        p.right = bt(SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
        float dz = config::s.stick_deadzone;
        stick_dz(p.lx, p.ly, dz);
        // The flick stick gets a smaller deadzone: manuals and the crouch
        // respond to a light touch, as in Skate 3.
        stick_dz(p.rx, p.ry, std::fmin(dz, 0.12f));
        pad_rx = p.rx;
        pad_ry = p.ry;
        p.lt = deadzone(p.lt, 0.05f);
        p.rt = deadzone(p.rt, 0.05f);
    }
    if (config::s.keyboard_mouse && SDL_GetKeyboardFocus() == win) {
        const bool* k = SDL_GetKeyboardState(nullptr);
        float kx = (k[SDL_SCANCODE_D] ? 1.f : 0.f) - (k[SDL_SCANCODE_A] ? 1.f : 0.f);
        float ky = (k[SDL_SCANCODE_W] ? 1.f : 0.f) - (k[SDL_SCANCODE_S] ? 1.f : 0.f);
        if (kx || ky) { p.lx = kx; p.ly = ky; }
        float jx = (k[SDL_SCANCODE_L] ? 1.f : 0.f) - (k[SDL_SCANCODE_J] ? 1.f : 0.f);
        float jy = (k[SDL_SCANCODE_I] ? 1.f : 0.f) - (k[SDL_SCANCODE_K] ? 1.f : 0.f);
        if (jx || jy) { p.rx = jx; p.ry = jy; }
        // The mouse only takes over the right stick while it is moved further
        // than the controller's stick (its decaying residue, or a hand
        // resting on the mouse, must never block controller flicks).
        else if (std::hypot(g_mouse_stick[0], g_mouse_stick[1]) > std::hypot(p.rx, p.ry)) {
            p.rx = g_mouse_stick[0];
            p.ry = g_mouse_stick[1];
        }
        p.a |= k[SDL_SCANCODE_SPACE];
        p.b |= k[SDL_SCANCODE_C];
        p.x |= k[SDL_SCANCODE_E];
        p.y |= k[SDL_SCANCODE_F];
        p.lb |= k[SDL_SCANCODE_Q];
        p.rb |= k[SDL_SCANCODE_R];
        p.back |= k[SDL_SCANCODE_TAB];
        p.start |= k[SDL_SCANCODE_RETURN];
        p.guide |= k[SDL_SCANCODE_H];
        p.l3 |= k[SDL_SCANCODE_LSHIFT];
        p.up |= k[SDL_SCANCODE_UP];
        p.down |= k[SDL_SCANCODE_DOWN];
        p.left |= k[SDL_SCANCODE_LEFT];
        p.right |= k[SDL_SCANCODE_RIGHT];
        SDL_MouseButtonFlags mb = SDL_GetMouseState(nullptr, nullptr);
        if (game_hooks::in_gameplay()) {
            if (mb & SDL_BUTTON_LMASK) p.rt = 1;
            if (mb & SDL_BUTTON_RMASK) p.lt = 1;
            p.r3 |= (mb & SDL_BUTTON_MMASK) != 0;
        } else {
            // Menus are pointer driven: click = A, right click = B.
            p.a |= (mb & SDL_BUTTON_LMASK) != 0;
            p.b |= (mb & SDL_BUTTON_RMASK) != 0;
        }
    }
    if (input_script::active()) {
        // Script time follows the real clock, but advances at most 1/60 s per
        // input update so host stalls never shorten a scripted press (and
        // higher frame rates don't speed the script up).
        static double script_clock = 0;
        static uint64_t last_ns = 0;
        uint64_t t_ns = SDL_GetTicksNS();
        double step = last_ns ? (double)(t_ns - last_ns) / 1e9 : 1.0 / 60.0;
        last_ns = t_ns;
        script_clock += std::min(step, 1.0 / 60.0);
        input_script::PadState q = input_script::update(script_clock);
        g_script_pad = q;
        auto st = [](float& dst, float v) { if (v != 0.0f) dst = v; };
        st(p.lx, q.lx); st(p.ly, q.ly); st(p.rx, q.rx); st(p.ry, q.ry);
        p.lt = std::fmax(p.lt, q.lt); p.rt = std::fmax(p.rt, q.rt);
        p.a |= q.a; p.b |= q.b; p.x |= q.x; p.y |= q.y; p.lb |= q.lb; p.rb |= q.rb;
        p.back |= q.back; p.start |= q.start; p.guide |= q.guide; p.l3 |= q.l3; p.r3 |= q.r3;
        p.up |= q.up; p.down |= q.down; p.left |= q.left; p.right |= q.right;
    }
    p.pad_flick = g_pad && std::hypot(p.rx - pad_rx, p.ry - pad_ry) < 1e-6f;
    if (config::s.invert_flick_y) p.ry = -p.ry;
    return p;
}


void apply_script_pointer(input::Wiimote& w) {
    if (!input_script::active() || !g_script_pad.pointer) return;
    w.pointer_valid = true;
    w.pointer[0] = g_script_pad.px;
    w.pointer[1] = g_script_pad.py;
}

// The game picture inside the window (letterboxed to the display aspect), in
// window coordinates (the same units as mouse events).
void picture_rect(SDL_Window* win, float& x, float& y, float& w, float& h) {
    int ww = 1, wh = 1;
    SDL_GetWindowSize(win, &ww, &wh);
    x = 0; y = 0; w = (float)ww; h = (float)wh;
    if (config::s.aspect == config::ASPECT_STRETCH) return;
    float aspect = config::s.aspect == config::ASPECT_4_3 ? 4.0f / 3.0f : 16.0f / 9.0f;
    h = w / aspect;
    if (h > (float)wh) { h = (float)wh; w = h * aspect; }
    x = ((float)ww - w) / 2;
    y = ((float)wh - h) / 2;
}

// Screen position (-1..1 over the picture) -> emulated Wii Remote pointer.
// Measured: the game draws its cursor at screen = (1.1325 * px - 0.009,
// 0.9675 * py - 0.156) for the pointer the emulated IR camera reports.
void pointer_from_screen(float sx, float sy, float& px, float& py) {
    px = (sx + 0.009f) / 1.1325f;
    py = (sy + 0.156f) / 0.9675f;
}

// Profile icon screen: the left stick steps from icon to icon (4 x 3 grid,
// page arrows left/right of the middle row); centers in screen space.
const float kIconCol[4] = {-0.391f, -0.125f, 0.131f, 0.388f};
const float kIconRow[3] = {-0.333f, 0.094f, 0.511f};
const float kArrowX[2] = {-0.572f, 0.569f};
int g_icon_col = 0, g_icon_row = 0;  // col -1 / 4 = left / right page arrow (middle row)
int g_step_dir = 0;
double g_step_next = 0;

void icon_cell_center(int col, int row, float& x, float& y) {
    y = kIconRow[row];
    x = col < 0 ? kArrowX[0] : col > 3 ? kArrowX[1] : kIconCol[col];
}

void snap_to_nearest_icon() {
    float best = 1e9f;
    for (int r = 0; r < 3; r++)
        for (int c = (r == 1 ? -1 : 0); c <= (r == 1 ? 4 : 3); c++) {
            float x, y;
            icon_cell_center(c, r, x, y);
            float d = std::hypot(x - g_cursor[0], y - g_cursor[1]);
            if (d < best) { best = d; g_icon_col = c; g_icon_row = r; }
        }
}

// Returns true when the left stick was handled as icon stepping.
bool step_icons(const Pad& p, double now) {
    int dir = 0;  // 1 right, 2 left, 3 up, 4 down
    if (std::fabs(p.lx) > 0.5f || std::fabs(p.ly) > 0.5f) {
        if (std::fabs(p.lx) >= std::fabs(p.ly)) dir = p.lx > 0 ? 1 : 2;
        else dir = p.ly > 0 ? 3 : 4;
    }
    if (dir == 0) { g_step_dir = 0; return false; }
    bool first = dir != g_step_dir;
    if (!first && now < g_step_next) return true;
    g_step_next = now + (first ? 0.35 : 0.15);  // initial delay, then repeat
    g_step_dir = dir;
    snap_to_nearest_icon();
    int c = g_icon_col, r = g_icon_row;
    if (dir == 1) c++;
    if (dir == 2) c--;
    if (dir == 3) r--;
    if (dir == 4) r++;
    r = std::clamp(r, 0, 2);
    c = r == 1 ? std::clamp(c, -1, 4) : std::clamp(c, 0, 3);
    g_icon_col = c;
    g_icon_row = r;
    icon_cell_center(c, r, g_cursor[0], g_cursor[1]);
    return true;
}

void update_pointer(input::Wiimote& w, const Pad& p, double now, float dt) {
    if (game_hooks::in_gameplay()) {
        w.pointer_valid = false;  // pointing is only used by menus
        return;
    }
    // Menus: either stick moves the cursor (the mouse places it directly);
    // on the profile icon screen the left stick steps between icons.
    bool stepping = render::profile_icon_screen();
    if (stepping) step_icons(p, now);
    // Both sticks behave identically: whichever is pushed further drives the
    // cursor (one vector, never one axis from each stick).
    float lx = stepping ? 0.0f : p.lx, ly = stepping ? 0.0f : p.ly;
    bool left = std::hypot(lx, ly) >= std::hypot(p.rx, p.ry);
    float sx = left ? lx : p.rx, sy = left ? ly : p.ry;
    float m = std::hypot(sx, sy);
    if (m > 0.0f) {
        float speed = 0.35f + 1.6f * m * m;  // precise when nudged, fast at full tilt
        g_cursor[0] = std::clamp(g_cursor[0] + sx * speed * dt, -1.0f, 1.0f);
        g_cursor[1] = std::clamp(g_cursor[1] - sy * speed * dt, -1.0f, 1.0f);
    }
    pointer_from_screen(g_cursor[0], g_cursor[1], w.pointer[0], w.pointer[1]);
    w.pointer_valid = true;
}

// System cursor: hidden over the game (the game draws its own); captured
// (relative mode) while skating so the mouse works as the flick stick.
void update_system_cursor(SDL_Window* win) {
    bool focus = SDL_GetKeyboardFocus() == win;
    bool ui = overlay::is_open() || !focus;
    bool hide = !ui;
    bool rel = !ui && config::s.keyboard_mouse && game_hooks::in_gameplay();
    if (rel != g_relative_mouse) {
        SDL_SetWindowRelativeMouseMode(win, rel);
        g_relative_mouse = rel;
        g_mouse_stick[0] = g_mouse_stick[1] = 0;
        // Switching modes warps the pointer, which arrives as one large
        // motion: it must not read as a flick (a phantom trick on resume).
        g_ignore_motion_until = SDL_GetTicksNS() + 150000000ull;
    }
    // Checked against SDL's actual state every frame: anything else showing
    // the cursor (focus changes, relative mode) is undone right away.
    if (hide == SDL_CursorVisible() || hide != g_cursor_hidden) {
        if (hide) SDL_HideCursor();
        else SDL_ShowCursor();
        g_cursor_hidden = hide;
    }
}

}  // namespace

void init() {
    int n = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&n);
    if (ids && n > 0) open_pad(ids[0]);
    SDL_free(ids);
}

void handle_event(const SDL_Event& e) {
    switch (e.type) {
    case SDL_EVENT_GAMEPAD_ADDED: open_pad(e.gdevice.which); break;
    case SDL_EVENT_GAMEPAD_REMOVED:
        if (g_pad && SDL_GetGamepadID(g_pad) == e.gdevice.which) {
            SDL_CloseGamepad(g_pad);
            g_pad = nullptr;
            int n = 0;
            SDL_JoystickID* ids = SDL_GetGamepads(&n);
            if (ids && n > 0) open_pad(ids[0]);
            SDL_free(ids);
        }
        break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
        if (!g_pad || SDL_GetGamepadID(g_pad) != e.gaxis.which) break;
        bool ay = e.gaxis.axis == SDL_GAMEPAD_AXIS_RIGHTY;
        if (!ay && e.gaxis.axis != SDL_GAMEPAD_AXIS_RIGHTX) break;
        g_stick_raw[ay] = (float)e.gaxis.value / 32767.0f * (ay ? -1.0f : 1.0f);
        double t = (double)e.gaxis.timestamp / 1e9;
        // (x and y of one movement arrive as two events)
        if (g_stick_trail.empty() || t - g_stick_trail.back().t > 0.0005) g_stick_trail.push_back({t, 0, 0});
        g_stick_trail.back().x = g_stick_raw[0];
        g_stick_trail.back().y = g_stick_raw[1];
        if (g_stick_trail.size() > 256) g_stick_trail.erase(g_stick_trail.begin(), g_stick_trail.begin() + 128);
        break;
    }
    case SDL_EVENT_KEY_DOWN:
        if (!e.key.repeat && e.key.key == SDLK_ESCAPE) overlay::toggle();
        break;
    case SDL_EVENT_MOUSE_MOTION:
        if (config::s.keyboard_mouse && !overlay::is_open()) {
            if (game_hooks::in_gameplay()) {
                if (SDL_GetTicksNS() < g_ignore_motion_until || !g_relative_mouse) break;
                // Skating: mouse movement is the right (flick) stick.
                float s = config::s.mouse_sensitivity / 60.0f;
                g_mouse_stick[0] = std::clamp(g_mouse_stick[0] + e.motion.xrel * s, -1.0f, 1.0f);
                g_mouse_stick[1] = std::clamp(g_mouse_stick[1] - e.motion.yrel * s, -1.0f, 1.0f);
            } else if (SDL_Window* win = SDL_GetWindowFromID(e.motion.windowID)) {
                // Menus: the game cursor sits exactly where the mouse is.
                float x, y, w, h;
                picture_rect(win, x, y, w, h);
                g_cursor[0] = std::clamp((e.motion.x - x) / w * 2.0f - 1.0f, -1.0f, 1.0f);
                g_cursor[1] = std::clamp((e.motion.y - y) / h * 2.0f - 1.0f, -1.0f, 1.0f);
            }
        }
        break;
    default: break;
    }
}

void update(SDL_Window* win) {
    double now = SDL_GetTicks() / 1000.0;
    static double last = now;
    float dt = (float)std::clamp(now - last, 0.0, 0.1);
    last = now;
    // Mouse "stick" springs back to center.
    float decay = std::exp(-dt * 10.0f);
    g_mouse_stick[0] *= decay;
    g_mouse_stick[1] *= decay;
    if (std::hypot(g_mouse_stick[0], g_mouse_stick[1]) < 0.02f) g_mouse_stick[0] = g_mouse_stick[1] = 0;

    update_system_cursor(win);
    Pad p = read_pad(win);
    // The mouse stick only exists while skating (no drift in menus).
    if (!game_hooks::in_gameplay()) g_mouse_stick[0] = g_mouse_stick[1] = 0;

    // Settings menu chord.
    bool chord = (config::s.menu_chord == config::CHORD_RB_START && p.rb && p.start) ||
                 (config::s.menu_chord == config::CHORD_BACK_START && p.back && p.start);
    if (chord && !g_chord_down) overlay::toggle();
    g_chord_down = chord;

    input::Wiimote w;
    w.connected = true;
    g_ovr = controls::Overrides{};
    // The Nunchuk stays attached at all times with the Skate 3 scheme: a
    // detach (even for one frame) makes the game warn about the controller
    // and reopen its control-scheme screen.
    w.nunchuk = config::s.control_scheme == config::SCHEME_SKATE3;
    if (overlay::is_open()) {
        input::set(0, w);  // neutral while the menu is up
        return;
    }

    uint16_t b = 0;
    if (p.a || p.x) b |= input::BTN_A;
    if (p.b) b |= input::BTN_B;
    if (p.lb) b |= input::BTN_ONE;
    if (p.rb) b |= input::BTN_TWO;
    if (p.start) b |= input::BTN_PLUS;
    if (p.back) b |= input::BTN_MINUS;
    if (p.guide) b |= input::BTN_HOME;
    if (p.up) b |= input::BTN_UP;
    if (p.down) b |= input::BTN_DOWN;
    if (p.left) b |= input::BTN_LEFT;
    if (p.right) b |= input::BTN_RIGHT;
    if (g_test_input && ((uint64_t)(now * 10) % 40) == 0) b |= input::BTN_A;
    if (config::s.control_scheme == config::SCHEME_SKATE3) b = early_push(b, now);
    w.buttons = b;
    update_pointer(w, p, now, dt);
    apply_script_pointer(w);

    if (config::s.control_scheme == config::SCHEME_SKATE3) {
        w.nunchuk = true;
        w.stick[0] = p.lx;
        w.stick[1] = p.ly;
        if (p.y) w.nc_buttons |= input::NC_Z;
        if (p.l3) w.nc_buttons |= input::NC_C;

        // Tricks only while skating: in menus the right stick only points
        // (a flick there would be queued and pop out later as a trick).
        bool skating = game_hooks::in_gameplay();
        flickit::Result r;
        double fine_now = (double)SDL_GetTicksNS() / 1e9;
        auto feed = [&](float x, float y, double t) {
            if (!flickit::update(x, y, t, config::s.flick_sensitivity, r)) return;
            if (g_gestures.size() > 2) g_gestures.pop_front();
            r.done = t;
            g_gestures.push_back(r);
            g_get_up_asked = fine_now;
            LOG_DBG("flickit: %s (%.2fs, %.1fg) step %llu", flickit::name(r.gesture), r.duration, r.strength, (unsigned long long)sim_step());
        };
        if (!skating) {
            flickit::reset();
            g_gestures.clear();
        } else {
            if (p.pad_flick)  // the controller's stick is in use, not mouse / keys
                for (const StickSample& q : g_stick_trail) {
                    float x = q.x, y = config::s.invert_flick_y ? -q.y : q.y;
                    stick_dz(x, y, std::fmin(config::s.stick_deadzone, 0.12f));
                    feed(x, y, std::fmin(q.t, fine_now));
                }
            feed(p.rx, p.ry, fine_now);
        }
        static bool face_was = false;
        bool face = p.a || p.b || p.x || p.y;
        if (face && !face_was) g_get_up_asked = fine_now;
        face_was = face;
        g_ovr.active = true;
        static bool manual_was = false;
        g_ovr.manual = skating ? manual_value(p.rx, p.ry, fine_now) : (manual_value(0, 0, fine_now), 0.0f);
        if (g_ovr.manual != 0 && !manual_was) LOG_DBG("game: manual asked for slope %d step %llu", surface_slope(), (unsigned long long)sim_step());
        float grab = std::fmax(p.lt, p.rt);
        g_ovr.grab = grab > 0.3f;
        g_ovr.grab_value = grab;
        // The game starts no manual with the brake held: a manual releases it.
        // (Pressed during a manual it drags the tail, as in the original.)
        static bool brake_was = false, brake_off = false;
        bool brake = p.b || p.down;
        if (!brake) brake_off = false;
        else if (brake_was && g_ovr.manual != 0 && !manual_was) brake_off = true;
        brake_was = brake;
        manual_was = g_ovr.manual != 0;
        g_ovr.brake = brake && !brake_off ? 1.0f : 0.0f;
        // Stick all the way to the edge in a manual: the tail (nose) scrapes the
        // ground (full strength, see stategraph.cpp). On its way to a flick the
        // stick only passes there.
        static double edge_since = 0;
        bool edge = manual_was && std::fabs(p.ry) > 0.9f && (p.ry < 0) == (g_ovr.manual > 0);
        if (!edge) edge_since = fine_now;
        // (Pushing and braking win over the crouch.)
        if (skating && flickit::armed() && std::fabs(p.ry) > 0.75f && !manual_was && !brake && !p.a && !p.x)
            g_ovr.crouch = p.ry < 0 ? 1 : -1;
        if (fine_now - edge_since > 0.12) g_ovr.manual = g_ovr.manual > 0 ? 1.0f : -1.0f;
    } else {
        // Wii Remote motion emulation: left stick tilts the remote, a fast
        // upward right-stick flick shakes it.
        float pitch = -p.ly * 0.8f, roll = p.lx * 0.8f;
        g_tilt[0] += (pitch - g_tilt[0]) * 0.25f;
        g_tilt[1] += (roll - g_tilt[1]) * 0.25f;
        float cp = std::cos(g_tilt[0]), sp = std::sin(g_tilt[0]);
        float cr = std::cos(g_tilt[1]), sr = std::sin(g_tilt[1]);
        w.accel[0] = -sr * cp;
        w.accel[1] = sp;
        w.accel[2] = cr * cp;
        if (dt > 0 && (p.ry - g_prev_ry) / dt > 8.0f) g_flick_until = now + 0.12;
        if (now < g_flick_until) w.accel[2] += 2.5f;
    }
    g_prev_ry = p.ry;
    g_stick_trail.clear();
    input::set(0, w);

    // The control-scheme screen is skipped (disc.cpp): the game's chosen
    // scheme (GameBackEnd, set by that screen) follows the emulated
    // controller, as GetActiveControlScheme would detect it: 1 = Remote +
    // Nunchuk, 2 = Remote only. A mismatch would make the game reopen the
    // screen in-game and use the wrong trick set.
    mem::w32(0x8065F91C, w.nunchuk ? 1 : 2);

    // Wii Remote rumble -> controller rumble.
    bool rum = config::s.rumble && wiimote::rumble(0);
    if (g_pad && rum != g_rumbling) {
        SDL_RumbleGamepad(g_pad, rum ? 0x6000 : 0, rum ? 0xA000 : 0, rum ? 1000 : 0);
        g_rumbling = rum;
    }
}

bool gamepad_connected() { return g_pad != nullptr; }

}  // namespace host_input

namespace controls {
const Overrides& overrides() { return host_input::g_ovr; }

// Trick buffer. The game asks for a gesture once per simulation step and uses
// it only if a trick can start in that very step; otherwise it is lost (e.g. a
// flick made just before landing). So the same gesture is offered again until a
// trick starts (gesture_used) or it is too old. Every fourth step is left out:
// the game's trick state sends its signal once, when it is entered, and a
// gesture held without a break would keep it in there after a missed signal
// (e.g. when the push animation changes steps in that very frame).
namespace {
constexpr uint64_t kBufferNs = 350000000ull;
constexpr uint64_t kAirBufferNs = 700000000ull;  // waiting for the landing
uint64_t g_offered_ns = 0;  // when the front gesture was first offered, 0 = not yet
uint64_t g_waiting_ns = 0;  // when the front gesture started waiting for the ground, 0 = not
uint32_t g_offers = 0;      // steps since then
double g_trick_time = -10;  // last trick started (seconds)
}  // namespace

// Mid-air (late) tricks. A flick counts for one only if the stick was pulled for
// it after the jump. A second flick made because the first jump seemed late
// belongs to that jump and is dropped; one made later waits for the landing.
// Without a jump (ramps, drops) the skater
// must have been in the air for a moment; on small bumps the flick waits for the
// ground and becomes a normal trick.
enum Air { TAKE, WAIT, DROP };
Air air_rule(const flickit::Result& r) {
    double now = (double)SDL_GetTicksNS() / 1e9;
    double flying = sim_air_time(), air = now - flying, jump = g_trick_time;
    if (flying <= 0) return now - jump < 0.35 && r.start < jump + 0.2 ? WAIT : TAKE;  // (still on the ground, about to jump)
    if (air - jump < 0.4 && air >= jump) return r.start > air + 0.12 ? TAKE : r.done < air + 0.12 ? DROP : WAIT;
    return now - air > 0.15 ? TAKE : WAIT;
}

// Out of a grind on the nose the game only does nollie tricks, on the tail only
// ollie tricks, and turns every other flip into a plain hop. Asked for a flip of
// the wrong kind, the same flip of the right kind is meant.
int32_t for_grind(int32_t g) {
    using namespace flickit;
    static const int32_t pairs[][2] = {
        {OLLIE, NOLLIE}, {KICKFLIP, N_KICKFLIP}, {HEELFLIP, N_HEELFLIP}, {POPSHUVIT, N_POPSHUVIT}, {POPSHUVIT_360, N_360POPSHUVIT},
        {FSPOPSHUVIT, N_FSPOPSHUVIT}, {FS360POPSHUVIT, N_FS360POPSHUVIT}, {INWARDHEELFLIP, N_INWARDHEELFLIP},
        {VARIALHEELFLIP, N_VARIALHEELFLIP}, {VARIALKICKFLIP, N_VARIALKICKFLIP}, {HARDFLIP, N_HARDFLIP},
        {INWARDHEELFLIP_360, N_360INWARDHEELFLIP}, {LASERFLIP, N_LASERFLIP}, {FLIP_360, N_360FLIP}, {HARDFLIP_360, N_360HARDFLIP}};
    int end = grind_end();
    for (auto& p : pairs)
        if (end && p[end - 1] == g) return p[2 - end];
    return g;
}

bool pop_gesture(int32_t& id, float& duration, float& strength, bool& first) {
    auto& q = host_input::g_gestures;
    uint64_t t = SDL_GetTicksNS();
    if (g_offered_ns && t - g_offered_ns > kBufferNs) {
        if (!q.empty()) q.pop_front();
        g_offered_ns = 0;
    }
    if (q.empty()) {
        g_offered_ns = 0;
        return false;
    }
    if (g_offered_ns && q.size() > 1) {  // a newer flick replaces one still waiting
        q.pop_front();
        g_offered_ns = 0;
    }
    Air rule = air_rule(q.front());
    if (rule == WAIT) {
        if (!g_waiting_ns) g_waiting_ns = t;
        if (t - g_waiting_ns < kAirBufferNs) return false;
        rule = DROP;
    }
    g_waiting_ns = 0;
    if (rule == DROP) {
        LOG_DBG("game: repeated flick for the same jump dropped step %llu", (unsigned long long)sim_step());
        q.pop_front();
        g_offered_ns = 0;
        return false;
    }
    first = !g_offered_ns;
    if (first) {
        g_offered_ns = t;
        g_offers = 0;
    }
    if (g_offers++ % 4 == 3) return false;
    const flickit::Result& r = q.front();
    id = for_grind(r.gesture);
    duration = r.duration;
    strength = r.strength;
    return true;
}

double get_up_asked() { return (double)SDL_GetTicksNS() / 1e9 - host_input::g_get_up_asked; }
void forget_gestures() {
    host_input::g_gestures.clear();
    g_offered_ns = g_waiting_ns = 0;
}
bool gesture_waiting() { return !host_input::g_gestures.empty(); }
void gesture_used() {
    g_trick_time = (double)SDL_GetTicksNS() / 1e9;
    if (!g_offered_ns) return;
    if (!host_input::g_gestures.empty()) host_input::g_gestures.pop_front();
    g_offered_ns = 0;
}
}  // namespace controls
