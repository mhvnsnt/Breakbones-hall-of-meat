#pragma once
// The feet of a pawn on the ground (UTdSkelControlFootPlacement, PC 0x01223770). A ray goes from the hip through the foot;
// the leg bends or stretches until the foot is on what it finds, and the foot can turn to the slope.
// Nothing here asks the world: the caller has the ray.

#include "pose_plan.h"

namespace amr {

// The control as the package made it, and what it keeps from one tick to the next.
struct FootControl {
    float offset = 0.f;              // FootOffset: from the bone to the sole
    float most_up = 0.f, most_down = 0.f, most_turn = 0.f;  // units, units, degrees
    float place_speed = 0.f, turn_speed = 0.f;
    uint8_t bone_axis = 1, up_axis = 1;                     // EAxis: 1 X, 2 Y, 4 Z
    bool bone_flipped = false, up_flipped = false;
    bool aligns = true, turns = true, only_up = false, eases_place = false, eases_turn = false;
    Rot3 up_turn;                    // FootRotOffset
    bool fresh = false;              // bResetOnActivated
    bool placed = false, turned = false;  // bAdjustFootPlacement, bAdjustFootRotation
    float height = 0.f;              // InterpolatedPosition
    Rot3 rotation;                   // InterpolatedRotation
};

// The space of the bones in the world.
struct BoneSpace {
    Vec3 origin, axis[3];
    Vec3 out(Vec3 p) const;       // a point, to the world
    Vec3 out_way(Vec3 d) const;   // a direction, to the world
    Vec3 in(Vec3 p) const;        // a point, to the space of the bones
    Vec3 in_way(Vec3 d) const;
};

struct FootRay {
    Vec3 hip, foot, way;  // in the world; `way` goes from the hip to the foot
    Vec3 end;
};
struct Ground {
    bool hit = false;
    Vec3 place, normal;
};

// `foot` is the bone in the space of the bones. A pawn of the game also gets ten units along the axis of his foot,
// its height left out.
FootRay foot_ray(const FootControl& control, const BoneSpace& space, const BoneXform& hip, const BoneXform& foot, bool td_pawn);

// Where the foot goes, in the world. Says in `placed` whether the leg moves. `slope`: the floor of the pawn is not level;
// `settled`: he does not come down a step (SmoothOffset is 0).
Vec3 foot_goal(FootControl& control, const FootRay& ray, Ground& ground, bool slope, bool settled, float dt);

// The turn of the foot once the leg is there, in the space of the bones. False: it keeps its own.
bool foot_turn(FootControl& control, const BoneSpace& space, const BoneXform& foot, Vec3 goal, const Ground& ground, bool slope,
               float dt, Quat* out);

}  // namespace amr
