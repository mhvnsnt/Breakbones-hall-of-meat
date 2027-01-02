---
title: A pawn with a clip that moves him goes no further on a track than the clip
kind: rule
scope: engine
status: host-proven
commits: [95e42e1a]
files: [src/core/movement.cpp, src/core/movement.h, src/core/matinee.cpp, tests/unit/test_matinee.cpp]
games: [Mirror's Edge]
---
## Problem
A scene can move a pawn along a track while he plays a clip that has its own steps. Ours took the whole way of the track in
each tick, and the feet slid.

## Cause
Read in `AActor::physInterpolating` (PC 0x00f04130, the part from 0x00f04201 to 0x00f04476). When the mesh of a pawn has
`RootMotionMode` 1 (the clip gives the speed), and it was not 2 (ignore) in the tick before, the track gives only the
direction. The pawn goes as far as the clip went in this tick, and never beyond the place of the track. The step of the clip
is then spent: `RootMotionDelta.Translation` becomes 0. A way under 0.0001 or of 200 units and more is a seek, and the track
wins.

## Change
`me_track_step_of_a_clip` in `movement.cpp`, called by `Matinee::set_move_pose` for a pawn of Mirror's Edge in a step that
takes time. The turn comes from the track, as before. The speed that scripts read (`Velocity`) is that of the shortened step: the PC
puts the shortened place back (0x00f04426) before it computes the speed (0x00f044a4).

## Why it is safe
A pawn whose clip does not move him, or whose mode is another one, takes the same way as before. Seeks and resets do too.

## Proof
`matinee_me_a_pawn_with_a_clip_goes_no_further_than_the_clip`: six rows, the clip shorter and longer than the track, one that
stands still, the first tick after `RMM_Ignore`, and the two other modes. Red without the change, on three of the rows.

## Limits and reuse
- No recording of the PC has a scene that does this with a pawn in view. The rule was read, not measured.
