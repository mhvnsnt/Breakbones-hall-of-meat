---
title: The camera shake, from its action to the eye bone, and the streaming zone action
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [acdbb444, 500288bb]
files: [src/core/kismet.cpp, src/core/animtree.cpp, src/core/pose_plan.cpp, src/core/natives_core.cpp, src/core/me_player.cpp, src/core/me_world.h, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
A run of Jacknife from its first checkpoint to its end counted two actions that nothing handles:
`SeqAct_StreamingZone` at a checkpoint and `SeqAct_TdCameraShake` in a chute. The campaign has 118 of the
first and 29 of the second.

## Cause
Both reached the last branch of `run_native_activated`, which reports the action and does nothing.

## Change
`SeqAct_TdCameraShake` (GOG 01259EE0) takes the first object of its `Target` link, a player pawn or its
controller, and keeps it in `PlayerPawn`. Input 0 writes the limits of `CameraNoiseControlRoll1p` and
`CameraNoiseControlPitch1p` to plus and minus `Amplitude`, cut to an integer, and their frequency to `Frequency`,
times 1.1 for the pitch. It then asks both controls for full strength over `BlendIn`. Any other input asks for none over
`BlendOut`. Nothing reads `Duration`.

The two controls are `UTdSkelControlRandom` objects of `AT_C1P`, in one chain on the bone `EyeJoint`. `UpdateCamera`
asks the script `TdPlayerPawn.CalcCamera`, which adds the angles of `EyeJoint` to the view: the yaw of the bone goes to
the roll of the view and the roll of the bone to its pitch, both negated. So `CameraNoiseControlRoll` turns the bone in
yaw and rolls the view, and `CameraNoiseControlPitch` turns the bone in roll and pitches the view.

`tick_noise` in `animtree.cpp` is the tick at GOG 01223560:

- When `TimeToUpdate` is 0 or less, draw `rand() % (Max - Min + 1) + Min`. With `bAlwaysSwitchSign` the sign alternates.
  With `bScaleByVelocity` scale it by the horizontal speed. A heavy weapon, or `WeaponAnimState` 2, gives 0. Then set
  `TimeToUpdate` to `Frequency`, which is a period in seconds. Otherwise subtract the tick.
- Move `CurrentAngle` by `TargetInterpolationTime * dt * 30` of the short way to the target, at most all of it, cut to
  an integer. Write it to one axis of `BoneRotation`.
- Then blend the strength (00D132A0).

The bone turns in its own space (00D134C0). The PC reads its sine table there, so an angle loses its two low bits.
A strength between 0 and 1 mixes the two rotations as for the swing control (00D1ECE6).

A pose is a plan that a reader evaluates bone by bone ([pose plans](perf-pose-bone-chain.md)). `bone_turns` puts the
turns in the plan, `BoneTurn::apply` turns the bone after the swing. The whole pose (`pose_chain_slow.flag`) uses the same
two functions, and the test runs both ways.

`SeqAct_StreamingZone` does not replace `Activated` in its native table, no script has a handler of that name,
and no other code of the executable looks for the class. It takes the path of a stock action: only its output fires.

`me_set_control_strength` is `SetSkelControlStrength` (GOG 00D10650), shared with `SetRootOffset`.

## Why it is safe
Neither action moves an actor. The two controls belong to the first person mesh.

## Proof
`me_campaign_camera_shake_drives_the_noise_controls` fails before the change and passes after it, for a pawn and for
a controller.

`me_camera_shake_turns_the_eye_as_the_pc` compares 24 ticks, at 30 and 62 per second, with the numbers that the machine
code of the PC gives for the same inputs and the C `rand` seeded with 1: both targets, both angles and the strength. The
same machine code run on 60 random bones gives the product of the cut rotation and the bone to 2.4e-7, and 4.2e-4 without
the cut. The test then checks the eye bone, and that `GetCameraAnimation` returns angles moved by the same amount.

## Limits and reuse
- The noise draws from its own stream. On the PC it shares `rand` with the AI and draws every tick, shake or not.
- The PC code depends on the frame rate. A target lasts two ticks when `Frequency` is shorter than a tick, so its shake at
  30 ticks per second is about 1.4 times as wide as at 62. We tick at 30 and get what the PC gives at 30.
- Other controls of the same class, on the arms and on the third person neck, are not drawn. The spring at the head of
  this chain has [its own sheet](rule-camera-lean-in-a-turn.md).
- In a first person film the pose of the film replaces the whole pose, and the noise with it.
