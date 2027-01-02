---
title: Which cooked scene to draw when levels stay in memory
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [7bc60a33, e9738a22]
files: [src/vita/me_sp01_vita.cpp, src/vita/me_sp01_vita.h, src/vita/me_main.cpp, src/vita/scene_file.cpp, src/vita/scene_file.h, tests/unit/test_me_sp01_vita.cpp, tests/unit/test_scene_binding.cpp, tests/unit/test_level_resident.cpp]
games: [Mirror's Edge]
---
## Problem
Each zone of a chapter has its own cooked scene. The program chose the scene whose level list was
exactly the one in memory, with two exceptions written by hand for Escape_p. In the other chapters
the list never matches again after some zone changes, so the picture would stay on the old zone.

## Cause
A checkpoint restores the exact list of a zone. A story that is played does not: Kismet loads the
next levels first, unloads the old ones later, and never unloads some of them.

## Change
From Flight onwards, committed_render_zone waits for pending changes to finish.
The normal candidates have all their levels in memory. The drawn zone stays while all of it
is in memory, unless a candidate contains it, or the last checkpoint belongs to a later candidate.
When a level of the drawn zone is gone, the largest candidate replaces it.
SP01a keeps its two-part arrival check.

Some restores preload a backdrop that a streaming volume controls independently in play.
At startup the session records package names from the volumes' StreamingLevels descriptors,
including disabled volumes. A later checkpoint may select its scene after an outgoing unload
and a committed Kismet load unique to the incoming set relative to the old one. Every absent
member must have a volume descriptor and no live request. A failed or unknown member blocks
this exception. The check changes only the scene selection. It never requests a level or
marks it loaded.

A scene containing only the persistent map matches once all streamed levels
have left. Without this check the empty set of required sublevels would match
every partial unload. For an empty story mover plan, read the destination
scene's version and bounded binding count before changing audio or the active
zone. Only an explicit zero in a valid VSC3 table completes that plan. The
session records this result until the next successful swap or boot so that
an uninitialized binding count still fails the completeness check.

## Why it is safe
Waiting for the first unload keeps the old rooms in the picture during the exchange.
The checkpoint alone cannot move the scene. The cached names survive actor retirement.

## Proof
Unit test `me_sp01_vita_chapter_paths`, on the 11 zones of Stormdrain_p from each other zone. A script that applies
the load and unload actions of each chapter, zone after zone, finds the cases where levels stay.

The ordinary Flight path at 4c50ff62 kept E4 at the lift and E7 at the plaza because
the avenue music remained loaded. Skipping trigger 2284 also retained the connector and
left E4 active even at the plaza. The game had loaded the new levels while the renderer
still used the previous scene. The live story test checks both sequences through E6,
E7 and E8. The Office test keeps E0 only while the whole previous zone remains loaded.
One leftover intro package cannot hold back a complete Office scene.
The route presses the first lift button and drives the later script events. Both runs
require exactly six swaps from E0 through E2, E3, E4, E6, E7 and E8, in that order.
The idle checkpoint test also checks the initial scene on each staged restore.

`me_sp01_vita_checkpoint_volume_arrives_independently` reproduces the partial exchange
and checks missing, requested, pending and failed packages. In an isolated host replay with
the unload and animation retention fixes, the sluice unload committed at frame 340.
Action 1131 requested eleven levels at 341. Volume 800 was disabled and the restore-only
backdrop stayed unrequested through frame 917. The old rule held E0 throughout. The new
rule selected E1 at 342. The short `me_jacknife_sluice_unload` replay also checks the
resulting scene, so an unload refusal still fails the test. No PC or Vita comparison yet.

The SP05 host probe originally refused two swaps with zero resolved movers
out of zero. At CombatRooftops only the connector audio and lighting had left.
All 78 bound components remained among 99 InterpActors in 19 loaded levels.
The persistent-only candidate would have dropped the entire roof scene.
At R2beforevent only Mall_p was loaded. Its 3,766 exports contain no
InterpActor and the cooked table declares zero. The synthetic checkpoint
test covers the partial unload before and after checkpoint activation.
The scene decoder test covers missing, old, truncated, overlapping, empty
and populated tables. The chapter probe also submits a missing plan before
the first populated swap and checks that the active scene stays unchanged.

## Gain
Not a speed change.

## Limits and reuse
Not played on the Vita. Levels that stay in memory but are not part of the drawn zone are not drawn.
In Mall_p, the second half of the shop appears at its checkpoint, not when it is loaded.

Ported on g16 for chapter 2 (25 Dec 2026). On the full route of Jacknife the g16 program drew zones 0, 3 and 7 only, so the
rooms of the others were missing from the picture. Now 0, 1, 3, 5, 6, 7, 8 and 9. Zones 2 and 4 are parts of 1 and 3, which stay
in memory. Chapter 1: `flight`, `flight-skip` and `flight-office-deaths` give the same tick tables, 24,567 ticks, byte for byte.

`ME_ROUTE_LEVELS=1` on the automatic player names the levels in memory that the drawn zone leaves out. Those that the scene holds as
[late levels](rule-late-levels.md) have the mark `late:`.
