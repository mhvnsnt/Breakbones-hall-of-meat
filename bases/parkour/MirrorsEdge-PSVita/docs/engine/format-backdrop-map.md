---
title: The map behind a menu is cooked as a scene without a player
kind: format
scope: engine
status: host-proven
commits: [c4b883db, c6f0e15b]
files: [tools/me_sp01_cook.cpp, tools/me_lightmaps.h, src/vita/me_title_city.cpp, src/vita/me_main.cpp]
games: [Mirror's Edge]
---
## Problem
The main menu of the PC stands in front of a city. The cook only knew chapters: a table of zones, and a checkpoint for the view.

## Cause
`TdMainMenu` is an ordinary map with cameras and Kismet, but nobody is spawned in it.

## Change
`me_sp01_cook DATA OUT --backdrop TdMainMenu --light 512 --max-diffuse 256 --only scene`: one map, one zone, its first `CameraActor` in the
place of the checkpoint. `--light` takes the level of the light planes that is not larger. The planes of a chapter give small charts that fill a
page of 1024. Here a chart is a whole plane, 514 texels with its border, so only one went in a page: with `--light` a page is two planes wide.

On the console `TitleCity` draws it behind the title, from `menus/city/TdMainMenu.vsc`. The title starts behind the loading picture with a
renderer that has no scene. A second renderer then takes the city. Both the renderer and the city end before a chapter loads.
If a file is missing or memory is short, the second renderer ends too and the menu opens on the plain ground. `no_city.flag` in the
data folder switches it off. `boot.log` gets one line `play_heap title_city=before | open | off (why) | released`, with the free video memory under it.

## Why it is safe
Without `--light` and `--backdrop` nothing changes: the same level of the planes, the same pages of 1024.

## Proof
MEASURED on the host: 93,152 triangles, 45 draws, 19 materials, 22 placed meshes. The twelve cameras of the map drawn from the cooked scene
show the city, its light and the water.

| | pages of light | file | video memory |
| --- | --- | --- | --- |
| pages of 1024 | 5, 21.0 MB | 25.9 MB | 26.2 MB |
| pages of 1040 | 2, 8.7 MB | 13.6 MB | 13.9 MB |

## Gain
COMPUTED: 12.3 MB of video memory less than with the pages of the chapters. The title has no other scene, so the memory of a chapter is free there.

## Limits and reuse
- The water, its waves and the red building came later: [the water behind the menu](rule-water-behind-the-menu.md). One material with a blend that is not compiled is left.
- The camera is in [its own entry](rule-director-view.md).
- Beside a capture of the PC the buildings stand in the same place. The sky of the PC goes from grey to white and its far buildings fade; ours do not.
- Nothing was seen on the console: the time it takes to load and the frame rate have to be watched there.
- Any game of the engine whose menu has a map: only the name of the map changes.
