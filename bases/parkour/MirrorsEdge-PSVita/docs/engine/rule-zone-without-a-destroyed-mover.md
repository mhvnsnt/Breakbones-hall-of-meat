---
title: A zone comes although the game destroyed one of its movers
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [68e58f8b]
files: [src/core/scene_binding.cpp, src/core/scene_binding.h, src/vita/me_sp01_vita.cpp, tests/unit/test_me_respawn_reload.cpp]
games: [Mirror's Edge]
---
## Problem

If the game destroys a mover and the scene of a zone with that mover comes later, the change of zone fails with "story mover binding mismatch" and the game stops.

## Cause

The change of zone wants an actor for every mover of the new scene. It accepts a missing one only while its level is not loaded. A loaded level without the actor counted as a fault of the cook.

## Change

For a level in memory `SceneBindingPlan::absent` asks its package. If the package places the actor, the game took it away: the mover is hidden and the zone comes. If the package does not place it, the scene does not fit the level, and that is still an error.

## Why it is safe

The package is searched only for a mover that has no living actor. A complete zone runs the same code as before.

## Proof

`me_zone_swap_after_a_mover_was_destroyed` boots the Avenue, destroys a mover before the scene comes and then changes the zone. The rule before stops with 213 of 214. The same case asks for a mover that no package places and wants the error.

## Limits and reuse

The campaign cannot reach this today. All 3,360 `InterpActor` and `KActor` of its packages keep `bNoDelete` of their class, and `World::destroy` refuses those. The case takes the mark away first.
