---
title: The menus use the scenes that the maps hold, and give them back when they close
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [ba45cb52]
files: [src/core/me_menus.cpp, src/core/ui/base_scene.cpp, src/core/ui/runtime.cpp, src/core/world.cpp, src/core/ui/text_property.h, src/vita/scene_app.cpp]
games: [Mirror's Edge]
---
## Problem
The real menus took 8.4 MB (COMPUTED for the console) more than no menus in the prologue, while the console has about 23 MB of
heap left in Flight (`docs/FLIGHT_HEAP.md`). Each visit to the pause and its options left another 0.73 MB behind.

## Cause
- The packages `TdUI`, `TdUI_InGame`, `TdUI_InGame_Tutorial` and `TdUI_Options` were linked beside the level. The cook of
  the game had already put copies of their scenes in the packages that a level loads: `TdGame` holds the scenes of `TdUI`
  and of `TdUI_Options`, the persistent map of each of the ten chapters holds its pause. The scripts refer to the copies,
  so nobody used ours.
- The interface opens a copy of a scene. The PC program frees the copy at its next collection, and we had none for it.
- Two tables grew at each opening: the docking order of a scene, and the memo of names, which keeps an address for each
  text, also for a text that was only put together for one call.

## Change
- A level links the skin, the fonts and the shared pictures only. The title keeps all packages.
- A copy is made as an object that may leave (`Vm::LeavingSpawn`), so the holder list knows who refers to it. A closed
  scene goes on a list, and `MeMenus::give_back` frees the list with the code that frees a level.
- On the console `give_back` runs after the thread that draws has joined: that thread reads the paths of the pictures.
- A text that was put together is looked up without the memo.
- With less than 3 MB of free heap the pause of the game is not opened: `take_plain_pause` tells the program to show ours,
  with one line in the log.

## Why it is safe
The PC program loads the same copies from the same packages. A closed scene is not on any list of the interface any more;
a reference that a script kept becomes None, which the PC does not do. The 18 walks through the menus show no script that
needs one, and 19 menu runs with the address checker on the interface, the script machine and the linker found no use of a
freed page; a use put in on purpose was found.

## Proof
READ: the export tables of `TdGame` and of the ten maps of the story. MEASURED on the host: 18 walks of
`tests/test_me_menus_play.py`, among them fifty visits and a pause without room.

## Gain
| Prologue, 60 frames in | Host, MEASURED | Vita, COMPUTED (0.844) |
|---|---|---|
| Kept in play by the menus | 172.17 - 169.34 = 2.83 MB | 2.4 MB |
| The same in Flight, before the first pause | 2.90 to 2.93 MB | 2.5 MB |
| The same in Flight, after a first visit | 3.18 MB | 2.7 MB |
| Pause, options and four pages in Flight, the most at any time | 1.19 MB | 1.0 MB |
| Pause, options and a page of them in the prologue, the most at any time | 1.1 MB | 0.9 MB |
| Left behind by one visit | 730 KB before, 4 KB now | 3 KB |

With a real limit of 8 MB on the heap from the first frame on (a `malloc` that refuses more), the pause and the four pages
of its options opened one after the other, and nothing was refused. The same in Flight, with the limit put on in play.
Freeing a page takes 1 to 4 ms on the host; right after the loading of Flight 9 and 24 ms, once each.

## Limits and reuse
The scripts of a page make a `TdMenuPostProcesWrapper` and a `MaterialInstanceConstant` that belong to nobody. The PC
collects them; here they stay until the level ends, and they are most of the 4 KB.
The first visit of a level leaves 0.12 to 0.26 MB more, once. Flight was measured on the host with `me_auto_player`
(`ME_ROUTE_PAUSE`, `ME_ROUTE_MENUS`) at `Avenue` (150, 300, 900 ticks) and `01bPlaza_Tunnels` (150, 300), one run each, not in
its other zones. The difference is between two runs on the same route, without and with the menus.
No run on the console yet. A game whose maps were not cooked for the PC may not hold the copies: read the export table first.
