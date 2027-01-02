#pragma once
#include <cstdint>

namespace amr {
class World;
class Vm;
struct Frame;
struct Object;

void me_voice_friends(Vm&, Frame&, Object*, uint8_t*);
void me_tick_voice(World&, Object* manager, float dt, float now);
}  // namespace amr
