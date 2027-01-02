---
title: A level leaves without a script call
kind: rule
scope: engine
status: host-proven
commits: [a8fcd16b]
files: [src/core/world.cpp, src/core/streaming.cpp]
games: [Mirror's Edge]
---
## Problem
A level that left called `Destroyed`, `LostChild`, `Detach` and `BaseChange` for each of its placed actors. The original
does not. The levels of a zone leave in one tick, so all these calls were in one frame.

## Cause
`World::remove_level` treated the end of a level as the destruction of each actor.

## Change
`World::remove_level` calls no script and starts no Kismet event `SeqEvent_Destroyed`. It ends the timers
and detaches the components. A survivor also loses its `Base` and `Attached` ties to what left, see
[the removal in one pass](perf-level-removal-set.md). References to the actors become None, as before.

## Why it is safe
It is the rule of the original, and what the skipped bodies did is not needed:
- `AITeam.Destroyed` takes the team out of `TdAIManager.Teams`. In all 11,816 script functions only `AddTeam` and
  `RemoveTeam` use that list. It now keeps a None for each team, as in the original.
- `InterpActor.Detach` calls `NotifyDetached` on its `SeqEvent_Mover` events. That starts an output when a pawn leaves
  the mover. Mover, event and what it starts are in the level that leaves.
- `DynamicSMActor.Detach` (KActor) gives the actor its rigid body physics back when the last pawn leaves it.
- `Pawn.BaseChange` only acts on a new base, and there is none.
The placed actors that leave in Flight have no other body for the four events.

## Proof
PC, read in the code and not traced in a running game: see
[the spawned actors](rule-spawn-in-level-of-owner.md) for the four names. This rule is for the actors of the level. What
its Kismet actions made in the persistent level [is destroyed just before](rule-actions-clean-up-their-level.md), and
that does call script. `USeqEvent_Destroyed` (class pointer
0x01ffd524) is used at run time by one function, 0x00c10c50, and only `DestroyActor` (0x00c14120) calls it.

Host: `me_flight_a_level_leaves_without_a_script_call` takes a whole zone out, 4068 actors. Before the change it made
4139 script calls, now none. The route from start to Plaza and the route with deaths have the same rows (position, move,
enemies, doors, lifts, movers, orders) with and without the events, in one binary. Ten deaths and three passes keep the
same number of actors and script objects.

## Gain
Clear of all levels that leave in one frame, Mac host with other work on it, best of two runs:

| Frame | Levels | Calls | Before | After |
|---|---|---|---|---|
| f2294 | 7 | 2821 | 12.1 ms | 6.1 ms |
| f8176 | 8 | 2672 | 13.1 ms | 9.4 ms |
| f13588 | 13 | 3706 | 22.1 ms | 11.4 ms |
| f15856 | 8 | 2563 | 19.0 ms | 11.9 ms |
| death | 4 | 903 | 5.6 ms | 4.6 ms |

It has not been measured on the console.

## Limits and reuse
`TdLookAtPoint.Destroyed` took the point out of `TdGameInfo.ActiveLookAtPoints`. Six script levels of other chapters have
such points (Boat, Stormdrain, Subway). The list now keeps a None for them after a reload, and `GetLookAtPoint` reads a
None as a point at the origin of the world. The look key then finds nothing when the player is nearer to the origin than
to every real point. By the code above the original does the same. This was not tried in either game.
