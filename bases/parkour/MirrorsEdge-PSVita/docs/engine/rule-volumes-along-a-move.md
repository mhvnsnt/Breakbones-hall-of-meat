---
title: A move touches the volumes it crosses
kind: rule
scope: engine
status: host-proven
commits: [e5ffa4c1, eb0c7977]
files: [src/core/actor_collision.cpp, src/core/movement.cpp, src/core/movement.h, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
In Jacknife the player lands on a girder that must turn under her. It never moved, and the chapter could not go on.

## Cause
The trigger of the girder is a plate 1.3 units above its floor. A walking pawn stands about 3 units above the floor, so
she never overlaps the plate where she stops. We tested only that place, once per tick.

On the PC, `UWorld::MoveActor` (0x00c12050) sweeps the move and keeps every contact. The loop at 0x00c12e66 to 0x00c12ee4
touches each non-blocking contact met before the blocking one. Then 0x00b96660 ends the pairs that no longer overlap. The
landing itself touches the plate.

## Change
- `TdPhysics` records each move of a pawn: start, delta, share before the blocking contact, radius and half height at
  that time (`PawnMove`, at most 64 between two contact passes).
- The volume pass sweeps these moves against each volume the pawn is not in at the end. A volume crossed receives `Touch`
  then `UnTouch`, with the normal of the face she entered.
- The broad phase looks up the box around all moves of the tick.

## Why it is safe
- A move that starts inside a volume is left to the pass before it, so no pair begins twice.
- The moves are copied and cleared before the first callback, which can move the pawn again.

## Proof
- `me_campaign_landing_touches_a_plate_in_the_floor` drops her on the girder in the real level. The event fires on the
  tick of the landing, nothing holds the plate after it, and the girder turns. Without the change the event never fires.
- Automatic player, Flight from Start to Plaza, 3 seeds before and after: all pass, with the same last frame and place for
  each seed (frames 16465, 16493, 16507). One row differs: `Chase_SolarPanels` is given at frame 12028 instead of 12109.
- 159 starts from the checkpoints of chapters 2 to 9, 60 s each: all finish without an error row.

## Limits and reuse
- The first form counted a sweep that misses (time 1) as a contact, see
  [the box against the hull](rule-volume-overlap-box-against-hull.md).
- Volumes only. The PC sweeps cylinder triggers in the same way; ours are still tested where the pawn stops.
- The touches come once per tick, after the moves, not between two moves as on the PC.
- The cost on the console was not measured.
- Core edits change the identity of cooked collision: recook before a run.
- For another UE3 game: a thin trigger that works only when the player jumps on it is this rule.
