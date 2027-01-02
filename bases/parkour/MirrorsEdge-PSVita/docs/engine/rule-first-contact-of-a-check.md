---
title: The first contact: BSP first, then times that are already pulled back
kind: rule
scope: engine
status: host-proven
commits: [87d74fd8, 30e8041b, b6c14b16, 3ae871bd, 33a768a1]
files: [src/core/collision.cpp, src/core/collision.h, src/core/component_time.cpp, src/core/component_time.h, src/core/level_collision.cpp, src/core/octree_order.cpp, src/core/octree_order.h, src/core/me_trace.h, tests/unit/test_octree_order.cpp, tests/unit/test_level_collision.cpp]
games: [Mirror's Edge]
---
## Problem
Each thing alone gave the right contact, and the check of the world still chose another one.

## Cause
`UWorld::MultiLineCheck` (0x00c10f70) asks the BSP first and shortens the line to that contact and five units more. Only then come
the other things. Each of them reports a time that it has pulled back from its surface, by an amount of its own kind. The world
compares those times, not the raw ones. With the flag 0x200 it stops at the first thing that its octree visits, which is not the
nearest one. A BSP contact then returns at once.

## Change
- `LevelCollisionWorld::first_contact` does it in that order, `ComponentTimes` holds the pull-back of each kind.
- `first_in_octree` finds which of the things met comes first in the octree. We keep no octree: its shape follows from how many
  things lie in each cell.
- It had the off switch `ME_FIRST_CONTACT_SLOW`, which is gone: [a level needs its solids](rule-level-needs-its-solids.md).

## Why it is safe
Only checks that take the times of the PC (`past_end`) use it. The others keep the nearest contact.

## Proof
MEASURED, function bench with the PC's own octree, 700 boxes in each of Escape_Off and Escape_R1, another first contact:

| Question | With the switch, Off / R1 | Now, Off / R1 |
|---|---|---|
| a move | 24 / 37 | 12 / 43, all of them things at an equal time |
| a trace, nearest | not measured alone | 10 / 36, all of them things at an equal time |
| a trace, any (0x200) | 59 / 69 | 0 / 0 |

### Cost
Two questions instead of one. Host instructions of collision per tick, seed 1 from the start of Flight to the Plaza (MEASURED):

| Part of the way | Old contacts | Those of the PC, first form | Now |
|---|---|---|---|
| all | 414 k | 579 k | 424 k |
| Office | 59 k | 130 k | 74 k |
| Office_AfterCS | 1,069 k | 1,345 k | 893 k |
| Avenue | 786 k | 1,143 k | 919 k |
| Plaza | 492 k | 652 k | 519 k |

- The part for the BSP asks only the levels whose tree lies near. A check that takes the first found uses the window of near things
  too. The face of a BSP node comes from a list. Off switch for the first two: `ME_CHECK_PARTS_SLOW=1`, `check_parts_slow.flag`.
- 57,105 boxes met the test of a hull in 18,540 ticks, 3 a tick, and 9,967 that of a box element. The hulls are not the cost.
- The old column is another run (18,720 ticks), so she and the policemen do not stand at the same places.
- COMPUTED at 6.7 ms for a million: .07 ms a frame for all, .9 ms on the Avenue, 1.2 ms less in Office_AfterCS. Not measured on
  the console.

### Sharing pull-backs across levels of a trace

For one segment the delta and the ray test are identical at each level. The world now computes ComponentTimes
once on the stack and passes it through trace_level to query_instanced. A BSP hit can shorten the next segment,
which gets its own values. An explicit requested delta still gets local values, as do standalone component queries.
Unsplit checks use raw times and need no dummy calculation. No candidate, contact order or tie rule changes.

MEASURED on Apple Silicon against gameplay-g27-green, chapter 2, console streaming, g27 patient route.
The 339 Sluice_Out_RoofUp ticks (19384 to 19722) average 39.68 collision calls against 18.31 in Sluice_out1.
The component time constructor ran 360.04 times per tick before and 41.09 after. Across 29,138 ticks the two runs
agree on the ordered draw list hashes, skin hashes and final world 8e849423599df317. At the roof both average
286.08 scene draws and 115,697 triangles with a peak of 281,096. Stormdrain_Roof_Bac, Stormdrain_Roof_Art and
Stormdrain_Roof account for 79,244 triangles per tick together. The last 30 roof ticks average 264,837 triangles
as the roof comes into view. No level name is repeated within a frame in this section.

MEASURED separately, seed 2 with window Sluice_out1 40, 1,200 ticks. During the 374 roof ticks the camera and
submitted index bytes also match by hash. With the constructor counter removed, the host recorded 483,307 then
462,513 collision instructions per roof tick (COMPUTED reduction of 4.30%). The window starts from a checkpoint,
so it has a different trajectory from the full route. These are host observations of work and draw inputs.
Four interleaved runs each (ABBA BAAB) average 145.31 then 139.36 microseconds of thread CPU time per roof
tick, measured with CLOCK_THREAD_CPUTIME_ID around outer collision zones. In a separate interleaved series on
the shared Mac, elapsed means increased from 133.81 to 144.19 microseconds and medians fell from 124.65 to
123.56. The two clocks were sampled in different runs. There is no demonstrated elapsed time improvement.
The GPU image and any change to the frame rate on hardware still need a console test.

## Limits and reuse
- Equal times: of several things at the same time the PC takes the one that its octree gave last, after a sort that is not stable.
  We take ours. The place is the same, the normal or the name of the thing can differ.
- ACCEPTED, with this count: two recordings of a person on the PC (Flight, 25,600 ticks) give 44,414 different moves of her box: the
  move she made, the one the stick asked for, the look for the floor. 10,548 of them meet something. In 774 several things come at
  one time, and in 547 we name another one. The normal is another in 4. Two of those are one place of Escape_R1 (11106, 29208, 2811), where
  a floor and a steep side come together: the look for a floor takes walkable faces only, so she keeps the floor. The other two
  move her by less than .1 unit. The name can still change the sound of a step.
- ACCEPTED (pilot, 24 Dec 2026): any contact (0x200) differs in 1 of 3,000 rows.
