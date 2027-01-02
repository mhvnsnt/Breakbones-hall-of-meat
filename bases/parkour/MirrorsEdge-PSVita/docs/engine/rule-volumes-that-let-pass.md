---
title: The invisible volumes answer who passes them as on the PC
kind: rule
scope: engine
status: host-proven
commits: [0f1920a6]
files: [src/core/actor_collision.cpp, tools/pc_function_bench/cases_contact.py]
games: [Mirror's Edge]
---
## Problem
Nobody had compared the rule that says which actor stops which. It decides for each move, each door and each lift.

## Cause
`AActor::IsBlockedBy` (0x00b91db0) asks both actors `IgnoreBlockingBy`. The PC has seven versions of that function. Ours
joined them into one rule, so the volumes also followed the rule of the plain actor.

| Volume | PC | Ours before |
|---|---|---|
| `BlockingVolume` (0x00b8e730) | lets only projectiles pass | also let a mover pass when the volume had `bIgnoreEncroachers` |
| `TdAIBlockingVolume` (0x0122d290) | stops nobody here; its own trace rule does the work | stopped like a wall |
| `TdAIPawnBlockingVolume` (0x0122cd00) | lets nobody pass here, not even a projectile | let projectiles pass |

## Change
The three volumes answer first in `ignores_blocking`. Changes the game only for a volume that the trace rules did not
already sort out (`td_volume_allows_trace`). Not played.

## Why it is safe
Doors, lifts, crates, pawns, controllers, projectiles, vehicles and physics volumes were the same before and are the same
now. The three tests come first and end early, so the function does not cost more.

## Proof
Bench case `blocked_by`: ten classes of actors in every pair, with their flags and physics, 20,000 inputs, the same bit for
bit. It was red on 216 of 4,000 inputs before. The seven versions run for real inside it.

## Limits and reuse
`KAsset` has a flag `bBlockPawns`, and the PC program has a function that reads it (0x00bd5090), but no class calls it.
