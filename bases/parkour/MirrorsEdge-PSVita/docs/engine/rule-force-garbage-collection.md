---
title: A forced collection delays the next Kismet action until the purge finishes
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [367085243, 6c646b635]
files: [src/core/kismet.cpp, src/core/natives_engine.cpp, src/core/ui/base_natives.cpp, tests/unit/test_me_kismet_handlers.cpp]
games: [Mirror's Edge]
---
## Problem
The Mall sequence reported an unhandled action twice along the route through the window and the vent. Export 10377
of Mall_Mall_Spt has a successor that ran in the activation tick.

## Cause
On PC, Activated (0x00e08d30) requests collection through the player controllers. UpdateOp (0x00e07250) waits
for the request to clear and the purge to end. The generic handler finished immediately.

## Change
Bind WorldInfo.ForceGarbageCollection in the engine, so player controllers can call it without opening the UI.
Request collection on the live player controllers and leave the action running for the rest of the tick.
On later ticks give the linker a millisecond to reclaim departed objects. Fire Finished when that work is done.

## Why it is safe
Only the Mirror's Edge handler changes. The linker still decides which objects can be freed. This action never
removes a live level or authorizes collection of a referenced object.

## Proof
The retail test me_kismet_collection_waits_before_firing_finished failed both checks on the activation tick
before the change. With the change, the action stays active and the linked action waits. With an empty queue
it runs once on the next tick and its activation count remains unchanged on the third tick.
The controller request was unbound in the headless player. The test also checks this binding without a scene client.

## Limits and reuse
This maps the PC wait to our deferred reclamation queue. The one millisecond budget is local to this port.
No PC timing trace or console cost measurement is available.
