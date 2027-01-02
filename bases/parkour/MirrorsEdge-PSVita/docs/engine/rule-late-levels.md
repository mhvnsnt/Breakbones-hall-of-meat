---
title: The picture of a zone holds the levels that arrive with it and that no checkpoint names
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [422ff02d, 1540c691, 1a4f2080]
files: [src/core/me_campaign.cpp, src/core/me_campaign.h, src/core/scene_binding.cpp, src/core/scene_binding.h, src/vita/scene_file.h, src/vita/scene_lod.cpp, src/vita/scene_lod_stream.cpp, tools/scene_lod_cook.h, tools/me_sp01_cook.cpp, tools/me_auto_player.cpp, tests/unit/test_scene_binding.cpp, tests/unit/test_me_campaign.cpp, tests/unit/test_scene_lod_stream.cpp]
games: [Mirror's Edge]
---
## Problem

In chapter 2 the ceiling lamps of a corridor before the roofs, parts of the skyline at the exit of the drain, a wall near the last
fight and the houses behind the drain are in memory and not in the picture. In later chapters whole rooms are missing: the arena of Factory, the loading bay and the roof of the
Mall, the train chase of Convoy.

## Cause

The cook makes one scene for the levels that a checkpoint restores. Kismet loads more: the action that brings the levels of a zone
also brings some that no checkpoint lists for it. The collision, the men and the scripts of such a level run, because they come from
the level itself. Only its picture comes from the scene of the zone.

## Change

`campaign::late_levels` finds them in the table of the chapter: if a load action brings at least two levels and half of them or more
belong to the zone, its other levels are late levels of that zone. `me_sp01_cook` adds them to the scene. All that stands still in one
gets one binding for the whole level (`SceneBinding::whole_level`), and its movers keep their own. The runtime shows the binding while
the level is loaded and visible, and it accepts that the movers of a late level are missing until then. Nothing else reads the late
levels: the choice of the zone, the boot images and the collision stay with the checkpoints.

A late level never moves. Its draws carry `kSceneStandsStill`, and `scene_draw_moves` is the one question that the culling, the levels
of detail and the marks of the beams ask. So they are left out behind the camera and lose detail far away like any draw without a
binding. Only the bounds of a mover say nothing.

The cook prints `late level NAME draws=N placed=M`; M counts the static meshes in the package. It stops if a late level is no package
of the scene. It also stops if the table of a chapter names other levels than the program does. Such a table was dropped without a
word before, and the scenes then had no late level at all.

`me_sp01_cook --no-late-levels` cooks the scenes as before. A scene without such a binding plays as before.

## Why it is safe

The rule reads only the packages and names no level. A backdrop cannot show before its level or after it. A mover without its actor
is still an error unless its level is late or belongs to the zone, and is not loaded.

## Proof

Chapter 2, host, full route with seed 2: the eight levels that `ME_ROUTE_LEVELS=1` names as late are now all in the scene that is
drawn at that moment. The table of ticks and the hash of the skins stay byte-equal (30,600 frames), and those of the three Flight
routes too. The scene of zone E3 of chapter 1 is byte-equal: its written description has no load actions, so it has no late level.

`scene_binding_late_level_shows_while_it_is_loaded` is red with a binding that always shows.
`me_campaign_late_levels_follow_the_load_that_brings_a_zone` checks the rule on a made table.

`lod_stream_culls_the_draws_of_a_level_that_stands_still` is red if either the stream or the flat plan asks for the binding alone.
`me_campaign_table_adds_chapters` holds the refused table, and a real cook with one wrong letter in a level name stops.

With and without the flag the scenes of E5, E7, E8, E9 and E10 differ in one bit for each late draw. 1,174 of 1,200 pictures from the
route are equal. In the others at most 0.04 % of the picture differs: levels of detail and pieces under 14 pixels. Zones E3 and E5 of
chapter 1 are byte-equal, and the route of chapter 2 keeps its ticks and skins with the new scenes.

## Gain

**Host**

What the late levels add to a zone of chapter 2, the same program with and without them:

| Zone | Late draws | Scene | Textures |
| --- | --- | --- | --- |
| E5 Waterfall | 124 | 33.1 + 2.1 MB | 26.4 + 4.5 MB |
| E7 exit of the drain | 11 | 30.0 + 0.2 MB | 26.4 + 0 MB |
| E8 roofs | 29 | 45.0 + 0.1 MB | 40.2 + 0.1 MB |
| E9, E10 roof of the last fight | 52 | 25.6 + 0.3 MB | 26.7 + 0.1 MB |

The largest textures of a zone stay 43.1 MB (E3, no late mesh). Zones of chapter 1 have up to 46.4 MB. The heap does not change: the
packages of these levels were in memory before.

What they cost to draw. Mean of 240 views for each zone: 60 places of the route, four directions, all late levels loaded:

| Zone | Draws, no flag | Draws, flag | Triangles, no flag | Triangles, flag |
| --- | --- | --- | --- | --- |
| E5 | 303 | 196 | 85,500 | 52,800 |
| E7 | 260 | 251 | 78,700 | 76,500 |
| E8 | 518 | 493 | 152,200 | 148,100 |
| E9 | 421 | 370 | 122,000 | 116,800 |
| E10 | 426 | 373 | 116,400 | 111,100 |

What they show. Views of the same kind in which more than 0.2 % of the picture changes when the level is there:

| Level | Zone | Views | Most | What it is |
| --- | --- | --- | --- | --- |
| StdE-Out_Blding_slc, StdE_Roof_boss_Bac, StdE-Out_slc_Spt | E5 | 0 of 120 | 0 % | she is underground there |
| Std_StdE_Bac | E7 | 5 of 168 | 3.2 % | a black hole in the skyline is filled |
| boss_Slc_Lgts | E8 | 8 of 196 | 0.7 % | the ceiling lamps of a corridor |
| boss_Bac | E9, E10 | 6 of 196, 2 of 120 | 0.5 % | the plaza below the roof |
| boss_Slc_spt | E10 | 2 of 120 | 5.7 % | a piece of wall and ceiling |

StdP_Bac, StdE-Out_Aud and boss_Aud are late too and hold no static mesh.

**Vita**

Not measured.

## Limits and reuse

- The scenes of a chapter must be cooked again. Without that nothing changes and nothing fails.
- The pictures are ours. They show that the levels are in the scene, not that they look as on the PC: that recording is still to be made.
- The scenes that were cooked before the flag still load. Their late draws are drawn whole.
- During a change of zone the new levels still wait for the new scene: 15 ticks at the waterfall, the roofs and the last fight.
- Levels that stay from the zone before are not late levels: five cars of Stormdrain_Roof_LW during the last fight.
- The late levels of the other chapters come from the same rule. Their scenes are not cooked with it yet.
