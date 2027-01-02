#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "core/me_hud.h"
#include "core/me_menus.h"
#include "core/me_parkour.h"
#include "core/player.h"

namespace amr::vita {

// sceCtrlPeekBufferPositive layout. Use the same physical levels on the host
// and device so a replay includes the menu edges and stick sensitivity.
namespace me_key {
constexpr uint32_t select = 1, start = 8, up = 16, right = 32, down = 64, left = 128;
constexpr uint32_t l = 256, r = 512, triangle = 4096, circle = 8192, cross = 16384, square = 32768;
constexpr uint32_t all = select | start | up | right | down | left | l | r | triangle | circle | cross | square;
}  // namespace me_key

// Count sustained pressure without movement. A wedged pawn can alternate
// Walking and Falling every tick on the same edge. Real falls and respawns
// reset the window through displacement or loss of control.
struct MeStallMonitor {
    float held = 0, longest = 0;
    Vec3 origin{};
    int last_move = -1;

    bool update(const PadSample& sample, Vec3 from, Vec3 to, int move, int physics, bool controlled) {
        const bool grounded = physics == 1;
        const bool falling = physics == 2 && move == 2;
        const bool transition = (last_move == 1 && move == 2) || (last_move == 2 && move == 1);
        const bool changed = last_move != move && !transition;
        last_move = move;
        if (held == 0) origin = from;
        const float dx = to.x - origin.x, dy = to.y - origin.y;
        if (!controlled || (!grounded && !falling) || changed ||
            dx*dx + dy*dy >= 25.f || std::abs(to.z - origin.z) >= 5.f ||
            (std::abs(sample.lx - 128) < 40 && std::abs(sample.ly - 128) < 40)) {
            held = 0;
            return false;
        }
        const float before = held;
        held += sample.dt;
        longest = std::max(longest, held);
        return before < .5f && held >= .5f;
    }
};

template<class Sample>
struct MePad {
    MeLivePad<Sample> input;
    uint32_t previous_stick = 0;

    template<class Press>
    void menu(bool was_paused, Press press) {
        const auto& pad = input.last;
        uint32_t stick = 0;
        if (pad.ly < 48) stick |= me_key::up;
        else if (pad.ly > 208) stick |= me_key::down;
        if (pad.lx < 48) stick |= me_key::left;
        else if (pad.lx > 208) stick |= me_key::right;
        const uint32_t pressed = input.pressed;
        const uint32_t nav = pressed | (stick & ~previous_stick);
        previous_stick = stick;
        // DefaultInput GBA_Pause and GBA_InGameMenu are release commands.
        // Observe quick taps inside the same history without replaying them.
        if (input.released & me_key::start) press(MeHudKey::Start);
        else if (input.released & me_key::select) press(MeHudKey::Select);
        else if (was_paused) {
            if (pressed & me_key::cross) {
                input.menu_consumed |= me_key::cross;
                press(MeHudKey::Cross);
            } else if (pressed & me_key::circle) {
                input.menu_consumed |= me_key::circle;
                press(MeHudKey::Circle);
            } else if (nav & me_key::up) press(MeHudKey::Up);
            else if (nav & me_key::down) press(MeHudKey::Down);
            else if (nav & me_key::left) press(MeHudKey::Left);
            else if (nav & me_key::right) press(MeHudKey::Right);
        }
    }

    PadSample gameplay(float dt, bool paused, bool was_paused, const MeProfile* profile,
                       bool sticks_swapped = false) {
        auto pad = input.last;
        if (sticks_swapped) {  // before the sensitivity, which is for the stick that looks
            std::swap(pad.lx, pad.rx);
            std::swap(pad.ly, pad.ry);
        }
        PadSample sample;
        sample.dt = std::clamp(dt, 1.f / 240.f, .05f);
        sample.lx = pad.lx;
        sample.ly = pad.ly;
        sample.rx = pad.rx;
        sample.ry = pad.ry;
        // With the menus of the PC, TdPlayerInput.PlayerInput gets both options and does this itself.
        if (profile && !me_real_menus) shape_look_stick(sample.rx, sample.ry, profile->look_sensitivity, profile->invert_y);
        const uint32_t buttons = input.gameplay(paused, was_paused);
        sample.buttons = game_keys(buttons);
        sample.again = game_keys(input.again);
        return sample;
    }

    static uint32_t game_keys(uint32_t buttons) {
        uint32_t keys = 0;
        if (buttons & me_key::l) keys |= MeL1;
        if (buttons & me_key::r) keys |= MeL2;
        if (buttons & me_key::right) keys |= MeR1;
        if (buttons & me_key::left) keys |= MeR2;
        if (buttons & me_key::cross) keys |= MeCross;
        if (buttons & me_key::circle) keys |= MeCircle;
        if (buttons & me_key::square) keys |= MeSquare;
        if (buttons & me_key::triangle) keys |= MeTriangle;
        if (buttons & me_key::up) keys |= MeUp;
        return keys;
    }
};

}  // namespace amr::vita
