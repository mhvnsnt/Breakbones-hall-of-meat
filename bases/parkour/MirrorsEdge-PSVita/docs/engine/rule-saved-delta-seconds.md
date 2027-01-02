---
title: WorldInfo.SavedDeltaSeconds is the frame before the time dilation
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [4041af88]
files: [src/core/world.cpp, src/vita/alice_file.h, src/vita/render.cpp]
games: [Mirror's Edge]
---
## Problem
Looking straight down, the player saw the inside of Faith's body.

## Cause
`TdPlayerPawn.Tick` moves the neck of the first person camera (`TdSwanNeck.UpdateSwanNeck`) with
`WorldInfo.SavedDeltaSeconds`. We never wrote that field, so the step was 0 and the eye stayed above
the neck instead of going 24 units forward and 18 down. The renderer also drew the inner faces of all
characters, so the hole that the near plane cuts in the body showed the inside of the mesh.

## Change
`World::set_world_time` writes `SavedDeltaSeconds`, the length of the frame without `TimeDilation`.
The renderer culls the inner faces of a skinned section unless its material is two-sided.

## Why it is safe
Two scripts read the field: `TdPlayerPawn.Tick` and `TdPlayerCamera.UpdateViewTarget`. Both now get
the value of the PC. The cull mode is the one the world meshes and the aircraft glass already use.

## Proof
- PC run, clock of the WorldInfo: at dilation 1 saved 0.0333 and delta 0.0333; at dilation 0.5 saved
  0.0333 and delta 0.0167.
- PC run, `PlayerCamera.CameraCache` less `Pawn.Location` at five pitches from 0 to 88.7 degrees down.
  `me_first_person_view_down_matches_pc` has our eye within 0.3 unit of each. Without the change it is
  up to 24 units off.
- In the same test no pixel of an inner face is drawn. PC pictures of the same poses show the ground
  there, not the inside of the body.

## Limits and reuse
Engine field of every UE3 game that has it. `RealTimeSeconds` is still the dilated time here; on the PC
it is not. A slide on a slope was not compared with the PC: no tape reached that pose.
