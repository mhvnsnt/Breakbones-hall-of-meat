---
title: A running MoveToward answers to its number
kind: rule
scope: engine
status: host-proven
commits: [68910d9e, a4749338]
files: [src/core/natives_engine.cpp, tests/unit/test_enemy_natives.cpp]
games: [Mirror's Edge]
---
## Problem
`Controller.InLatentExecution(503)` said false while the generic `MoveToward` moved the pawn, and `InLatentExecution(0)`
said true, as if nothing ran.

## Cause
The generic `MoveToward` keeps the number 0 in its latent action, because `Vm::invalidate_unload_caches` finds by that
number the polls that must not outlive an unload. `n_InLatentExecution` compared this private number.

## Change
`InLatentExecution` compares the number of the original engine: 0 when nothing runs, 503 for the marked `MoveToward`, else
the number that the action was started with (501 for `MoveTo`).

## Why it is safe
- The PC (0x00fa3780) returns `LatentAction == N` of the state frame. `MoveToward` stores 503 there and `MoveTo` 501.
- The mark in the latent action is not touched, so an unload still ends the same polls.

## Proof
- `enemy_controller_natives`: RED without the change (three checks), green with it.
- Flight from the start to Plaza, seeds 1 to 3, 51,928 ticks, with and without the change: the same place, speed, view and
  move of the player on every tick. Six times per second, every actor within 200 metres has the same place, clip and
  state.

## Limits and reuse
- Nothing to see in Mirror's Edge: its policemen and helicopters use the paths of `me_navigation.cpp`, which already store
  501 and 503. Its scripts ask in three places, all of them about those pawns.
- A game whose pawns use the generic `MoveToward` depends on it: a script that asks "am I still moving?" stopped or
  restarted the move.
