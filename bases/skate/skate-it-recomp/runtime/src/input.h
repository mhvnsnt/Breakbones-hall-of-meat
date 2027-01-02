#pragma once
#include <cstdint>

// Host-side controller state, written by the window/input code and read by
// the emulated Wii Remotes (hw/wiimote.cpp).
namespace input {

// Core buttons as they appear in the two button bytes of a Wii Remote input
// report: (byte0 << 8) | byte1.
enum : uint16_t {
    BTN_LEFT = 0x0100, BTN_RIGHT = 0x0200, BTN_DOWN = 0x0400, BTN_UP = 0x0800, BTN_PLUS = 0x1000,
    BTN_TWO = 0x0001, BTN_ONE = 0x0002, BTN_B = 0x0004, BTN_A = 0x0008, BTN_MINUS = 0x0010,
    BTN_HOME = 0x0080,
};

// Nunchuk buttons (logical, active high).
enum : uint8_t { NC_Z = 1, NC_C = 2 };

struct Wiimote {
    bool connected = false;
    uint16_t buttons = 0;
    // Acceleration in g, remote frame: +x left, +y toward the screen
    // (pointing end), +z up through the face. At rest face-up: (0, 0, 1).
    float accel[3] = {0, 0, 1};
    // IR pointer, screen space -1..1 (+y down). Invalid = sensor bar not seen.
    bool pointer_valid = false;
    float pointer[2] = {0, 0};

    bool nunchuk = false;
    uint8_t nc_buttons = 0;
    float stick[2] = {0, 0};  // -1..1, +y up
    float nc_accel[3] = {0, 0, 1};
};

constexpr int kMaxRemotes = 4;

// Where the game's menu cursor belongs for a pointer position, in units of the
// 640x480 picture (calibrated against what the game computes from the infrared
// camera for a resting pointer).
inline void pointer_pixels(const Wiimote& w, float& x, float& y) {
    x = 320.0f + 483.33f * w.pointer[0];
    y = 202.0f + 232.8f * w.pointer[1];
}

Wiimote get(int chan);
void set(int chan, const Wiimote& w);

}  // namespace input
