---
title: Start a released body at the last completed animation pose
kind: rule
scope: game
status: host-proven
commits: [964118fb]
files: [src/core/animtree.cpp, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
The first physical pose of an unseen bot could depend on an unrelated bone query.
A change to the reach test exposed one different body out of ten on the Flight route.

## Cause
This predates 964118fb. When the renderer or a trace did not need the pose, the
animation graph advanced without updating the local transforms. A release could
inherit an older cached pose or evaluate a new one after the animation had advanced.

## Change
Resolve a pending third-person bot pose on entry to the animation tick if health is
already depleted or a playing sequence with an actor end callback is within two
steps of its end. The callback can inflict lethal damage during node evaluation.
A health check alone missed seven of twelve disarms in the separate host review.

## Why it is safe
The PC component tick at 0x00d24b60 advances nodes and runs their callbacks before
updating bones. After SetFixed at 0x00bd6d00 releases a body, it no longer follows
the bone update. Preserve the preceding tick's pose before the next graph step.
An already evaluated pose and a body already in simulation need no extra work.

## Proof
Run me_sp01_bot_release_starts_from_the_pose_of_the_last_tick with the patrol data.
On 8dcb8b11 the greatest bone displacement from the previous pose was 0.000 units
after a bone read, 5.446 unseen and 7.638 on a lethal disarm callback. The fix gives
0.000 in all three cases. Three existing disarmed body tests also pass.
The independent reference comparison recorded zero wrong releases across ten route
deaths, twenty shots, twenty shots during disarm, eleven falls and twelve disarms.

## Limits and reuse
The anticipation rule covers the observed death and callback paths in this game.
Other scripts that release bodies mid-tick may need a different trigger. The test
checks every bone before the first physical step. A player route alone cannot do so.
