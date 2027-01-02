#pragma once
#include <stdexcept>
#include <string>

#include "core/me_world.h"

namespace amr {
// The tutorial opens with a camera pan. The game locks the move, look and
// button input on the first tick and gives look and buttons back after
// 15.07 s, as measured on the PC (frame 452 of a 30 Hz run). The move lock
// then waits for the first lesson. A test that places Faith elsewhere
// releases that last lock, as the PC recordings do before they place her.
inline void me_sp00_take_control(MeWorld& session, int hz) {
    auto& w = session.world;
    auto* pc = w.local_player()->controller();
    PadSample idle{};
    idle.dt = 1.f / hz;
    int ticks = 0;
    do {
        if (!session.tick_pad(idle)) throw std::runtime_error("SP00 opening pan stopped");
    } while (++ticks < 20 * hz && (w.get_byte(pc, "bIgnoreLookInput") || w.get_byte(pc, "bIgnoreButtonInput")));
    if (ticks < 15 * hz || ticks > 15 * hz + hz / 6)
        throw std::runtime_error("SP00 opening pan returned the input at tick " + std::to_string(ticks));
    w.set_byte(pc, "bIgnoreMoveInput", 0);
}
} // namespace amr
