#pragma once
#include "vm.h"

namespace amr {
class World;
struct Object;

// What the background of a place asks of the sound device.
struct ZoneSounds {
    virtual ~ZoneSounds() = default;
    virtual Object* zone_at(Vec3 point) = 0;  // the TdReverbVolume of highest priority there
    virtual Object* component(Object* zone) = 0;
    virtual void fade_in(Object* component, float seconds, float level) = 0;   // 00B6A300
    virtual void fade_out(Object* component, float seconds) = 0;               // 00B6FE70, to silence
    virtual void levels(float indoor, float outdoor, float seconds) = 0;
};

// The part of ATdPlayerPawn's tick that gives each place its background sound, 012C3E60. Without a device `sounds` is null.
void me_tick_zone(World& w, Object* pawn, float dt, ZoneSounds* sounds);
// Another mixer has taken over: the background of the place where she is starts in it.
void me_zone_in_new_mixer(World& w, Object* pawn, ZoneSounds& sounds);
}  // namespace amr
