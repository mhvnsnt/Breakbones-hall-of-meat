---
title: List the slots of her animation trees once for a scene
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [f40fe917]
files: [src/core/animtree.h, src/core/animtree.cpp, src/core/me_matinee.cpp, src/core/field_row.h, src/vita/me_main.cpp]
games: [Mirror's Edge]
---
## Problem
A scene with her body cost 36 k to 49 k instructions a tick before any clip was read.

## Cause
A scene writes its clip in the slots of her arms and of her whole body that have the name of the track. For each track and each tick
`MeMatineeCast::pose_player` walked all nodes of both trees, and looked for the slot class among the parents of each.

## Change
An animation tree lists its slots at the first request (`AnimTreeRuntime::slot_nodes`). A graph that is built again empties the
list. The name of each slot is still read at each use. `scene_slots_slow.flag` (host `ME_SCENE_SLOTS_SLOW=1`) walks all nodes, and
boot.log prints `ME scene_slots_slow=0/1`.

## Why it is safe
The class of a node does not change, and the nodes of a tree change in one place only, which empties the list. The slots keep the order
of the nodes.

## Proof
`ME_CHECK_FIELD_ROWS=1` lists the slots again at every use and stops at the first difference. Whole Flight, 17,149 ticks: 0 differences, and
the state hash every 60 ticks and the skin hash of every tick are the same as before. A program whose list lacks the last slot stops.

## Gain
Host, thousand instructions per tick (MEASURED), one seed, flag on and off:

| Stretch | Before | After |
|---|---|---|
| First scene (Start) | 49.3 | 16.7 |
| Scene before the Office fight | 36.0 | 7.1 |
| Fights | 0 | 0 |

COMPUTED for the Vita with 6 to 10 ms for a million: 0.17 to 0.33 ms in these scenes, nothing in play. Not measured on the Vita.

## Limits and reuse
The fields of Runner Vision were bound in the same way and gave 0.4 k to 1.7 k instructions a tick. That part was dropped.
