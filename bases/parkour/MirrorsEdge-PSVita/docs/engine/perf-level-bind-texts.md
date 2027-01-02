---
title: Bind the shown levels without a copy of their texts
kind: perf
scope: engine
status: host-proven
commits: [61d2bbf6]
files: [src/vita/level_resident.cpp, src/vita/level_resident.h, src/vita/scene_materials.h, src/vita/render.cpp, src/vita/render.h, src/vita/scene_app.cpp, src/vita/me_main.cpp, tests/unit/test_scene_tables.cpp]
games: [Mirror's Edge]
---
## Problem
Each time a level appears or goes away, the frame that shows the change binds all the shown levels again. In trial 8 the
field `bind_ms` of ten such frames in the Office is 7 to 16 ms (runs A1 to A3).

## Cause
A shown zone has 630 to 985 materials, 780 to 1,165 light images and 410 to 480 images. For each bind:
- the number of each image became a text, went into a map of texts, and each of the 1,900 users looked its text up there,
  only to find the number it came from;
- the names of all materials were copied twice, and the names of the lights once for nobody.

## Change
`Resident::assemble` gives each image its place by number and leaves out the names that nobody reads.
`SceneTables::publish_levels` takes the scene instead of copying it. A whole zone, whose images come with names, still
uses `publish`.

## Why it is safe
Only the way to the tables changed, not what they hold: same order of levels, materials, lights, images and movers.

## Proof
`scene_tables_of_a_pack_are_the_same_without_the_texts` binds each zone of the Flight both ways: the same materials,
looks, images, lights and movers for 40,595 draws, on a pack with looks and on one without.
`scene_tables_show_the_same_for_a_zone_and_for_its_levels` checks that the tables hold the texts of the scene itself.
`scene_tables_of_the_flight_levels_show_what_the_zones_show` is red with `ME_BIND_SLOW=1`.

## Gain
| One bind, nine zones of the Flight, best of 40 | Before | After |
| --- | --- | --- |
| Host, texts and tables | 273 to 320 us | 78 to 125 us |
| Vita | 7 to 16 ms with the image descriptors | not measured |

## Limits and reuse
`bind_slow.flag` brings back the old way. The names of the materials are still copied once per bind, and each image gets
its descriptor again. The log line `stream_publish_bind` shows what each part takes on the Vita.
