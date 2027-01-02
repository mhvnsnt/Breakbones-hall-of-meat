---
title: A blast, a force field and a set speed reach each part of a fallen figure
kind: rule
scope: engine
status: host-proven
commits: [860fd436]
files: [src/core/me_ragdoll.cpp, src/core/me_ragdoll.h, src/core/me_rigid_body.cpp, src/core/me_rigid_body.h, src/core/natives_engine.cpp, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
A dead policeman lay still in a blast and in the wind of a force field. `SetRBLinearVelocity`, `WakeRigidBody` and `PutRigidBodyToSleep` did nothing to him.

## Cause
These calls looked for one stiff body. A figure has sixteen, in its ragdoll.

## Change
READ in the PC executable 58de3df2, each one walks the bodies of the physics asset of the figure:
- 0x00d48ab0 `AddRadialImpulse` (called by `FireImpulse` of the blast of a level, 0x00d4a100): each part takes the push from its own middle, with or without its mass.
- 0x00d4b930 a force field: each free part takes the force, if the field takes the channel of the figure.
- 0x00d46af0 `SetRBLinearVelocity`: a speed is set on every part, or added to it.
- 0x00d46750 `WakeRigidBody` and 0x00d46a80 `PutRigidBodyToSleep` are for the whole figure.
- 0x00d46860 `RigidBodyIsAwake`: yes as soon as one part is awake.

The scripts of the game ask the first four of grenades and dropped weapons, and `WakeRigidBody` and `PutRigidBodyToSleep` in `EnableRagdoll` and
`RemoveRagDoll` (READ in the list of the callers).

Switch: with `loose_new` off, the default, nothing of this runs.

## Why it is safe
- A figure that stands has no ragdoll, and none is made for a push.

## Proof
MEASURED on the host. `me_sp01_bot_dead_body_is_blown_part_by_part`, a policeman of the prologue: a blast before he falls makes no ragdoll. After it each
of the 16 parts gains 300 units a second as a change of speed, or 300 divided by its mass as a push, and nothing beyond the radius. A field of another
channel does nothing.

## Gain
A dead policeman flies in a blast of the level and drifts in its wind, each limb by its own weight.

## Limits and reuse
- The loose hair of Faith has no bodies here, so no field moves it. Every placed cloth of the game is in the group `PhysXOnly`, which is off: no gap.
- No recording of the PC shows a fallen policeman in a blast.
