---
title: Name every native tick that an actor needs and the runtime does not have
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [2a3cbfbb, ecdc247f, d1347786, 40c786ac]
files: [src/core/me_native_gaps.cpp, src/core/me_native_gaps.h, src/core/world.cpp, src/core/world.h, src/core/natives_engine.cpp, src/vita/me_main.cpp, tools/me_auto_player.cpp, tools/me_campaign_play.cpp]
games: [Mirror's Edge]
---
## Problem
The pursuit helicopter of chapter 1 was missing for days, and no test saw it. It was spawned, counted as live, and its
AI script ran. Only its flight was missing.

## Cause
In UE3 a class can move in native code: the PC executable overrides `TickSpecial`, `Tick`, `performPhysics` or
`moveToward` in the class's virtual table. No script call asks for that function, so the list of missing natives stays
empty. The generic tick runs the script of the actor, and the generic `MoveToward` slides it in a straight line.

## Change
`src/core/me_native_gaps.cpp` lists the PC overrides that have no counterpart here: class, function, PC address and
effect. The first tick of a class looks its parents up. The generic `MoveToward` and an actor that enters a physics mode
without an integrator report the same way. Each function is named once per world:
`native gap: InterpActor.TickSpecial: PC 00E3C010, MoverFinished for a waiting controller, first on InterpActor`.
The line goes to `boot.log` on the console, to stderr in `me_auto_player` and to a `gap` row in `me_campaign_play`.
Remove a row with the commit that implements it. When only part of a tick is implemented,
name the remaining effect. The [pursuit helicopter](rule-pursuit-helicopter.md) now flies and raises its
dust: it has left the table, with its pilot, air movement and temporary navigation anchor.

## Why it is safe
The report writes nothing to the game state. The lookup is in the miss path of the class cache of the tick, once per
class.

## Proof
`me_sp01_td_factories_spawn_possessed_bots_and_helicopter` ticks the prologue's helicopter. It checks the remaining
`TickSpecial` report and its address. Neither the implemented helicopter move nor the policeman's tick
should appear.

The first two host runs with the report reached Plaza with exit code 0. The automatic player took
16,397 ticks from Start and 3,187 from Avenue. The log named 20 functions once each. Before this change
it named none.

The console log has not been verified on hardware.

## Limits and reuse
The table is made from the virtual tables of GOG 41238 with the class layout of UE3-RE, then compared with the code by
hand. It covers actors. Components, `UObject` helpers and overrides of functions that neither tick nor move are not in
it. For another UE3 game the method is the same: list the classes whose table differs from their parent's in the tick
slots, and remove what is implemented.
