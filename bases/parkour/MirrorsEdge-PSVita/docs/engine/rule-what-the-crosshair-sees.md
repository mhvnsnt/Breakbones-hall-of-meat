---
title: The game knows what is under the crosshair, and guns get their aim help
kind: rule
scope: game
status: host-proven
commits: [b56eb22c]
files: [src/core/me_player.cpp, src/core/me_fade.h, src/core/player.cpp, src/core/player.h, src/core/me_native_gaps.cpp]
games: [Mirror's Edge]
---
## Problem
`TdHUD.TargetingActor`, `TargetingHitLocation`, `TargetingHitDistance` and `bCrosshairOnEnemy` were never written. Three
parts of the game read them or hang on the same look:
- The aim help. `TdWeapon.UpdateStickyActor` takes `TargetingActor`, and `GetAdjustedAim` bends the shot to that man. Our
  shots followed the view only.
- The Runner Vision. An object that she looks at gets `ActivateLOI`; ours only had the way by distance.
- The focus. `UpdateDOF` reads the distance.

## Cause
The tick of the HUD (0x012679d0) calls 0x01267670, and that part was not written.

## Change
`me_look_ahead`: one trace from the view of the camera (`ViewTarget.POV`, not the cache of the last picture) for
`TargetingMaxDistance` (10,000 in the class), with the flags 0xa20df. It keeps a living pawn, or a moving object with
`bIsStickyWhenAimedAt`; it tells an object of interest that it is looked at when the player can see them, but not in a time
trial. It asks for no gamepad and no option: the PC has none here. The script does the rest.

This changes the game, and it was not played yet.

## Why it is safe
The writes are those of the PC function, in its order. The trace is the one that the other natives of the game use.

## Proof
0x01267670 against ours (`look_ahead` in `tools/pc_function_bench` of `me/bot-pawn-bench`), 4,000 inputs, same, bit for
bit, 25 of 36 branches: the two ends of the trace, its flags, the place, the distance, the target, the enemy mark and the
call of `ActivateLOI`.

## Limits and reuse
Bench only: no whole level, no console. The trace itself is answered in the bench. The aim help leaves a man that was not
drawn for a while (`LastRenderTime`): a program without a renderer has to write that time.
The other full-screen effects of 0x012679d0 are still missing. The Runner Vision now also starts by a look: new red
objects can appear where ours stayed white.
Cost: one trace per tick, with or without a gun, as on the PC. Not measured on the console.
