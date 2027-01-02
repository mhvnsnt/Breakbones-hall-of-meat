---
title: Vehicles and grenades tick after the other actors
kind: rule
scope: engine
status: host-proven
commits: [4279e950]
files: [src/core/world.cpp, src/core/world.h, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
The pursuit helicopter of Chase_SoftLanding flew another line than on the PC: 3 to 47 units away from it. In two plays of
eight its gunner lost sight of the player behind the edge of a roof, which never happens in the eight plays of the PC. The
aim then starts wide again, so a player who stood still lived up to 1,112 ticks. On the PC it is 487 to 648.

## Cause
The original engine ticks the actors in groups. `TickGroup` of a class names the group. `SVehicle`, `TdProj_Grenade` and the
rigid bodies are in `TG_PostAsyncWork`, after the controllers and the pawns. Ours ticked all actors in the order of the list.
The aircraft is in the list before its pilot. In its first tick it had an enemy but no target yet, so it steered to the
point 0, 0, 0 for one tick and turned the wrong way.

## Change
`World::tick` sets the actors of this group aside during its walk, and ticks them after it, in the order of the list. The
group is read once for each class, from its default object. Mirror's Edge only.

## Why it is safe
The order inside each of the two parts is the old one. Nothing is sorted and the list of awake actors is not touched. The
crew now aims from where the aircraft was before its move of the tick, as on the PC.

## Proof
The recorder of the PC wrote the aircraft of Chase_SoftLanding on every tick, nobody playing, 30 Hz. Ours with the change:
538 ticks, place, speed and push all within 0.001. Before it the first tick already differed.

Eight plays a side, the player stands still, normal difficulty:

| | PC | before | after |
|---|---|---|---|
| First hit, tick | 374 (361-403) | 372 (363-459) | 379 (364-472) |
| Death, tick | 517 (487-648) | 551 (400-1112) | 502 (415-539) |
| Hits | 48 of 428, 11.2 % | 52 of 577, 9.0 % | 48 of 412, 11.7 % |

The Office, where no vehicle flies, stays inside the PC too: 41.7 % of hits against 38.3 %, p 0.61.
`me_flight_helicopter_ticks_after_its_pilot` checks the first push of the aircraft.

## Limits and reuse
The group `TG_DuringAsyncWork` (HUD, emitters, inventory) still ticks with the first one. Another UE3 game has the same
groups; its profile keeps the old order until it is checked.
Cost: one test of a bit for each actor that ticks. Not measured on the console.
