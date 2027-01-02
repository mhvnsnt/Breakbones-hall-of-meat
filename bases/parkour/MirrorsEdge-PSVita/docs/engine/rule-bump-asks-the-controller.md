---
title: A bump is told by the move, and to the controller first
kind: rule
scope: game
status: host-proven
commits: [3c70e14c, 696be856]
files: [src/core/movement.cpp, tests/unit/test_me_phase1_parity.cpp, tests/unit/test_me_walking_collision.cpp]
games: [Mirror's Edge]
---
## Problem
A policeman whom Faith touched did nothing about it. His `TdAIController.NotifyBump` never ran. When she fell or jumped
into him, nobody was told at all.

## Cause
On the PC `UWorld::MoveActor` ends with the bump (0x00c12cac to 0x00c12e66), whatever the kind of the move. If the actor
who was hit has no `bWorldGeometry` and the mover does not stand on him, he is told first and the mover second.
`APawn::NotifyBump` (0x00c103e0) asks `Controller.NotifyBump`, and calls `Bump` of the pawn only when the answer is false.

Ours sent `Bump` to both, the mover first, from the handling of walls. A fall leaves out pawns there.

## Change
`TdPhysics::move` calls `retail_move_notify_blocking_hit`, which already did this for a slide in the other game.
`hit_wall` does nothing for a pawn, as 0x00efe520 does.

What changes in the game:

- A policeman whom Faith touches runs `NotifyBump`. He may ask another one to clear the way. In one of her moves he
  hurts her or pushes her by 10 units.
- Movers and loose objects also send `Bump` now, together with the `HitWall` they sent before. `TdPawn.Bump` hands it to
  the current move, and the two barges and the kick in the air use it.

Cost, COMPUTED: up to three script calls for a move that ends at a pawn or a mover, none for a move that ends at the level.

## Why it is safe
The bump can run script, so the walk starts another batch of sweeps after it, as it does after `HitWall`.

## Proof
`me_bump_asks_the_controller_first` lets Faith fall against a policeman. He hears of it before she does, and his own
`Bump` only runs when his controller says false. Before the change the list was empty. A wall of brushes tells nobody: the
PC gives it the `WorldInfo`, which is world geometry.

MEASURED on the PC, events of the two recordings of a person in reports/pc-human-1224 (`Start` is the session of 22 Dec
20:28, `After_Office` the test of 23:57). They show `Bump` and `HitWall` in one tick, `Bump` first:

| Move | Recording and first tick | Events of the contact |
|---|---|---|
| Barge of a door | `Start` 10631 and 16412, `After_Office` 2068 | `Bump+Bump+HitWall` |
| Kick in the air | `Start` 10583, `After_Office` 1973 | `Bump+HitWall` |
| Barge in the air | `Start` 5013 | `Bump+HitWall` |

Open: nobody has played these tapes on our side since this change. They are the check of the barge and of the kick. Not played yet.

## Limits and reuse
The moves that do not go through `TdPhysics::move`, such as the climbs and the zip line, still send no bump.
