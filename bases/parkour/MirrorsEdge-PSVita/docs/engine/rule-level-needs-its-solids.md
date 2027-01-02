---
title: A level without its hulls and its BSP tree does not start
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [60005249, 4eb472fb]
files: [src/core/collision.cpp, src/core/level_collision.cpp, src/core/me_world.cpp, src/core/me_sp01.cpp, src/core/me_parkour.cpp, src/core/me_player.cpp, tests/unit/test_collision.cpp, tests/unit/test_me_phase1_parity.cpp, tools/pc_function_bench/host_moves.cpp]
games: [Mirror's Edge]
---
## Problem
Two traces of a move had a second way for a level that has triangles only: `movement_trace` pushed the start of the box away from a
wall, and `me_movement_trace_for_blocking` asked a box of .70710678 of her radius on the way up. The PC does neither. A plain
line, a trace with a box of size 0, took that second way in every level.

## Cause
0x011f9760 and 0x011f97e0 both call 0x011f3f40 with the box that they are given, once. Our two rules made up for triangles that
held a box where the hull of the PC lets it go. Since version 6 of the collision each level carries the hulls and the tree, and
an older file is refused.

## Change
- Both functions ask once, for a box and for a line.
- The second one asks for any contact, flags 0x26ce, for every caller. Before, ours asked for the nearest one (0x24ce) where the caller
  reads only yes or no.
- `CollisionGeometry::require_solids`: a level of Mirror's Edge without that section does not start. The error names the level. Before,
  `LevelCollisionWorld::add` built the triangles from the package and went on.
- The switches that led to the second way are gone: `ME_HULL_TRIANGLES`, `ME_BSP_TRIANGLES`, `ME_FIRST_CONTACT_SLOW` and their three
  flag files on the console. `ME_RAY_TRIANGLES` and `ME_CHECK_PARTS_SLOW` stay.

## Why it is safe
Other games have no such section and are as before.

## Proof
Beside the PC program: `trace_for_blocking`, `can_uncrouch`, `crouch_tick`, `rump_after`, `slide_tick` and `move_tick` give the same bits on
4,000 inputs each. The last five were red for the bit 0x200 of the trace flags.

A made-up level without the section is refused, and the error has its name. A program that goes on in silence is red there in 5 checks.

Whole routes on the host, the program before this change beside the new one:

| Route | Seeds | End, old and new | Place lines that differ | Deaths old, new |
| --- | --- | --- | --- | --- |
| Flight | 1, 2, 3 | ticks 16,352, 16,453, 16,453 in both | 0 of 4,821 | 0, 0 |
| Edge | 1, 2 | ticks 8,924 and 8,921 in both, before the end of the route | 0 of 1,859 | 3, 3 |
| Training | 1 | tick 8,218 at C33 in both | none in 34 checkpoint rows | 0, 0 |

The checkpoint rows are equal in all columns but the bytes of memory. With `ME_CHECK_LEDGE` a Flight compares 9,063 ledge
answers of the search with the one trace: no difference.

The full unit suite has not ended on this code: of 2,287 names 971 passed, 95 skipped, 24 are not in the program and 1,196 have no result
yet. Two are red, as before the change: `me_fall_death_sp00_first_gap` and `me_audio_sp00_first_course_has_no_cold_wave_variants`.
One test looked at the removed way and was changed: the second try beside a wall is gone from
`me_parkour_phase1a_natives_and_crouch_parity`.

## Limits and reuse
- The part of `me_parkour_sp00_falling_ledge` that needed triangles (a box caught on a scaffold, then a second try) is gone. The
  box of the PC goes free there.
- The switches also served to compare. The numbers of the older sheets with "with the switch" stay as they were measured.
- 60 box shapes of chapters 0 and 1, in 4 mirrored placements (`Tutorial_p` 343, `Escape_Plaza_Art` 111, `Escape_Plaza` 265
  and 723), have triangles that look inward. A move or a line meets the box as a whole and does not care. Only a one-sided
  question to the triangles would miss them, and the player of Mirror's Edge asks none: `place_pawn_on_floor` and the step up with
  `SweepContact::Clearance` belong to the scenarios of the other games. Of 277 starts, checkpoints and spawn places of the two
  chapters, 4 stand above such a box, all on `Tutorial_p` 343. A new caller has to turn the sides of a box in a mirrored placement first.
