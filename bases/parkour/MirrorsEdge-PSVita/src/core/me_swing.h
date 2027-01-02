#pragma once

#include <functional>

#include "actor_collision.h"
#include "movement.h"

namespace amr {

// TdMove_Swing stores radians and radians per second on the move instance.
struct MeSwingArc {
    float angle, velocity;
    void advance(float dt, float limit, int hint, bool interpolating);
};

// UTdMove_Swing::CheckForTargetVolume (0x01206770): the next bar on the way. `trace` finds the nearest movement volume.
using MeVolumeTrace = std::function<bool(const Vec3& start, const Vec3& end, const Vec3& extent, SweepHit& hit)>;
Object* me_swing_target(World& w, Object* move, const MeVolumeTrace& trace);
extern bool (*me_swing_holds)(World& w, Object* volume, Vec3 point);  // AVolume::Encompasses. The bench gives its own.
void me_swing_shimmy(World& w, Object* move, float dt);  // UpdateShimmy, 0x011f3170
Vec3 me_swing_position(Vec3 pivot, Vec3 direction, float length, float angle);
float me_swing_angle(Vec3 pivot, Vec3 direction, Vec3 location);
Vec3 me_swing_transfer_velocity(Vec3 delta, float speed, float vertical, float gravity, float dt);

void me_finish_swing(World& w, Object* move);

void me_advance_swing(World& w, Object* pawn, const ActorShape& body, Object* move, float dt);

void register_me_swing_natives(Vm& vm);
}  // namespace amr
