---
title: The room of a beam of light does not depend on the zone that is cooked
kind: rule
scope: engine
status: host-proven
commits: [4de195f3]
files: [tools/me_sp01_cook.cpp, tools/me_mover_light.h, tests/unit/test_me_scene.cpp]
games: [Mirror's Edge]
---
## Problem
The level pack of SP02 stopped with "E1 changed Stormdrain_All-std_Slc_Lgts". Two zones share that level and the pack
keeps one copy, but the cook had given it other vertex bytes in each: 182 bytes.

## Cause
The cook measures the free room around each vertex of a [beam of light](rule-light-beams.md) and stores it there. It took
the walls of the zone being cooked. A wall of a level that only one of the two zones holds then changed the beam.

The PC stores nothing of the kind. It fades a beam in each pixel by the depth of the scene, so by any opaque surface that
is drawn at that moment, from whichever level is loaded. No single zone is that set.

## Change
A chapter cook already reads every level once, before the zones, for the
[light of moving meshes](rule-moving-mesh-light.md). It keeps the opaque walls that do not move. Now it also keeps
whether a wall has two sides and whether its pose mirrors it, because a room counts only the front of a wall.

A beam meets the walls of every level that shares a zone or a live set with its own, in the order of their names. That
list belongs to the level, so its bytes do too. A beam that rides on a lift still meets the walls of that lift alone, and
a cook of a single set still takes its own walls.

## Why it is safe
Only the six distances of a beam vertex can change.

## Proof
`me_scene_beam_room_does_not_depend_on_the_zone` runs the measure of the cook on two made-up zones that share a beam. With
the walls of each zone the rooms differ, with those of the chapter they are the same.
`me_scene_flight_beam_vertices_match_across_zones` compares the cooked zones of Flight.

Flight, nine zones cooked with and without the change: every file of the scenes is the same, byte for byte.

SP02, 20 sets: five levels with beams, all shared. Three of them changed with the zone: `Stormdrain_All-std_Slc_Lgts`,
`Stormdrain_Std_Lgts` and `Stormdrain_Std-StdP_slc_Lgts`. Now none does. Over all sets 4,712 of 28,710 beam vertices get
another room than with the walls of the zone alone. The whole cook of SP02 then passes, with its level pack.

## Limits and reuse
- Two levels that are never there together can both be neighbours of the level of a beam. The beam then ends at a wall
  that is not always there.
- The rule holds for anything that a cook derives from the rest of the zone: take it from the chapter, never from the zone.
- Open: the same count for SP03 to SP09, and the full suite of the merge that carries this commit. The new pictures of the
  beams of SP02 were not compared with the PC.
