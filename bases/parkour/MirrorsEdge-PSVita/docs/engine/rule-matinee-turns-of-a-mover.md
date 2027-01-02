---
title: How a move track of a Matinee turns its actor
kind: rule
scope: engine
status: host-proven
commits: [f376136f]
files: [src/core/matinee.cpp, src/core/matinee.h, src/core/animtree.cpp, src/core/animtree.h, tools/pc_function_bench/cases_matinee.py, tools/pc_function_bench/host_matinee.cpp, tests/unit/test_matinee.cpp]
games: [Mirror's Edge]
---
## Problem
A vent and a car of Escape turned the wrong way round, up to 179 degrees off. The fans of the air conditioners in the
Tutorial and in Escape wobbled in place of turning on their axle. Two cameras aimed from the wrong place.

## Cause
Three rules of the PC were missing:
- `bUseQuatInterpolation` was read nowhere. The curve of the angles always ran.
- A track relative to its start added its angles to those of the start. That is a turn only when the start is upright.
- A camera with `IMR_LookAtGroup` aimed from its new place.

## Change
- With the flag, the actor turns between the two keys the short way, at an even speed, without curve or tangents
  (0x00E41080, slerp at 0x0116FC20). Before the first key and after the last one it has the rotation of that key.
- Half a turn has two short ways. The PC takes the one that the sine of 180 degrees gives: its table is computed in
  double, and that sine is a little more than zero (0x0116E630). Ours is a little less, so `matinee_turn_between` uses
  the number of the PC for this one angle. Fans have keys 180 degrees apart; with our sine they turned backwards.
- A relative track composes rotations: the key first, then the start (0x00E413C5). For an upright start the sum of
  the angles is the same, and stays.
- `IMR_LookAtGroup` aims from where the actor stands before the move of this update (0x00E4163F).
- Angles in degrees are cut to units, not rounded (0x0116F040).

## Why it is safe
A track without the flag, on an upright start, gives the same numbers as before but for one unit of the cut. The names
in `LookupTrack` that the PC also reads here are empty in all 2398 move tracks of the packages.

## Proof
Bench cases `matinee_quat_turn` (0x00E41080) and `matinee_move_place` (0x00E41340). With the old rules they differ on
1279 of 4000 and 3303 of 8007 inputs. Now they are the same within 0.02 units of place and 4e-4 of the quaternion,
the step of the sine table.

All 133 tracks of the game that have the flag, over their whole length at 60 Hz: 342126 samples, none
differs, 2.1e-4 of the quaternion at most. 27 of these tracks are in chapters 0 and 1.

Unit cases through a real action: `matinee_me_quaternion_track_turns_the_short_way`,
`matinee_me_relative_turn_keeps_the_axle_of_a_tilted_fan`, `matinee_me_camera_looks_at_its_group_from_where_it_stood`.

77 relative tracks turn an actor that does not stand upright, in ten chapters; 11 of them are in the Tutorial, Edge and
Escape. The change of what one sees is computed from the rules, not compared with a picture of the PC.

## Limits and reuse
The PC also gives the whole turns of the key back to the actor (0x00E413DE). It is the same rotation, so ours leaves
them. Our sine table comes from an angle in float: 9667 of its 16384 numbers differ from the PC's, by 4.1e-7 at most.
Its cost on the console is not measured. A turn between two keys asks for one arc cosine, three sines and three arc
tangents; a tilted relative track for three arc tangents more.
