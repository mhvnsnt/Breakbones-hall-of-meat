#pragma once

#include <cstdint>

namespace amr {
class Vm;
class World;
struct Object;

struct ClockBombFuse {
    uint8_t state;
    float countdown;
    float critical;
    bool detonate = false;
};

ClockBombFuse advance_clock_bomb_fuse(ClockBombFuse fuse, float delta, bool paused);
void tick_clock_bomb(World& world, Object* clone, float delta);
void register_clock_bomb_natives(Vm& vm);
}  // namespace amr
