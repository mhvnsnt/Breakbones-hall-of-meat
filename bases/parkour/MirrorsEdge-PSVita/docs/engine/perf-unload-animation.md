---
title: Leave the poses and the clips of others alone when a level leaves
kind: perf
scope: engine
status: host-proven
commits: [e1b39004]
files: [src/core/animtree.cpp, src/core/animtree.h, src/core/object_set.h, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
A departure spends 4.8 of 31.9 ms in the animation trees (host, 41 departures of a Flight run), although the trees of the level itself are few.

## Cause
- Every waiting pose was built at once, all bones, because its plan might name a clip that leaves. On Flight none did.
- The readers of the plans had to finish first, for the same reason.
- The table of clip and set was a tree, read twice from end to end.

## Change
- The clips and skeletons that leave are listed first. Only a plan that names one of them is built, and the readers
  have to finish only when there is one.
- The table is two flat lists now, read once.

## Why it is safe
A plan holds the values of its moment. It gives the same bones later. Its masks belong to the tree, and the pose of an
aim profile to the tree's template: when the template leaves, the tree goes and settles the readers itself.

## Proof
- `me_flight_story_streams_each_zone_from_the_one_before` counts the poses that a departure builds: none. With
  `ME_UNLOAD_SLOW=1` it fails.
- `me_weapon_visual_sp00_disarm_and_fire` takes a clip away in the middle of its play, then the skeleton of the weapon.
- Flight with fixed arrivals: the same state on seeds 1 to 3, with and without the switch.

## Gain
| Part | Host | Vita |
| --- | --- | --- |
| Animation trees, 41 departures of a Flight run | 4.8 -> 1.5 ms | not measured |

## Limits and reuse
`unload_slow.flag` on the Vita and `ME_UNLOAD_SLOW` on the host build the poses as before. A pose that is not built here
is built when something asks for it, with the bones that it needs.

A new pointer in `struct PosePlan` (`pose_plan.h`) must be known to `names_departing`, or a waiting plan can outlive what it
points at.
