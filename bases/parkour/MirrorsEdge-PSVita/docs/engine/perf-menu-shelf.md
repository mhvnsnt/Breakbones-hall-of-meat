---
title: The menus can keep their values in the file while they are closed (off without its file)
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [14aa455b, 4916455a, bfe518b0]
files: [src/core/ui/shelf.cpp, src/core/ui/shelf.h, src/core/ui/runtime.cpp, src/core/instance.cpp, src/core/package.cpp, src/core/me_menus.cpp, src/core/me_sp01.cpp, src/core/me_world.cpp, src/host/world_state_hash.h, tools/me_route_menus.h]
games: [Mirror's Edge]
---
## Problem
In play, with every menu closed, the program held 7,259 widgets of the scenes that `TdGame` and the map of the chapter carry,
also without the real menus, and 3,095 objects of the skins, the fonts and the pictures of the menu packages. Nothing reads
their values until a scene opens. The packages of the menus kept their files open too, with the tables of their bodies.

## Cause
MEASURED on the host, Flight, tick 60: the first three lines by taking each away, the others from the pieces of the heap by the
stack that asked for them, with the menus minus without.

| Owner | Bytes | Needed in play |
|---|---|---|
| Values of the scenes in `TdGame` and `Escape_p` (7,259 widgets) | 3.71 MB | no, only while a scene opens |
| Values of `UI_Skins`, `DefaultUISkin`, `UI_Fonts_Final`, `UI_Fonts_PS3`, `EngineFonts`, `TdUIResources`, `UI_Menus` | 1.07 MB | no, only while a scene is open |
| Open files and body tables of these packages | 0.58 MB | no |
| Their objects without values, their paths and their name and export tables | about 0.9 MB | yes: the scripts point at them, and the way back needs them |
| Data stores, settings and the interface itself (`MeMenus`, `Runtime`) | about 0.3 MB | yes: the scripts of the game ask them |
| Splash pictures, films, texts of other languages | 0 | not loaded. READ: the pictures and the vertices of a menu go with `MenuDraw::close` |

## Change
Only with the shelf on; without it nothing below runs.
- `shelve_scenes` gives the values of all widgets below a scene back, once the level is built. `copy_scene` borrows them
  (`SceneLoan`): it reads them from the package, copies the scene, and gives them back. The scene object itself keeps its
  values, because the scripts ask a closed scene for its tag. A widget that another object starts from keeps its values.
- `SkinShelf` does the same for the menu packages: out when the first scene opens, away when the last one has closed. Only
  in a level (`MeMenus::save_memory`): the title always has a scene.
- `Package::rest` closes the file and drops the body tables; `Package::wake` opens it again and wants the same size.
- `build_again` runs the code of the loading on a list of objects, and leaves alone what has its values.
- The training keeps everything (`SceneUse::Often`). MEASURED on the host over the whole training with the shelf on: 39 scenes
  read, 36 of them the message of a lesson with 143 widgets, which opens while the player runs.

## Why it is safe
The values come from the same bytes, through the same code, from the same defaults as at the loading. A window of the level
(`TdSplashHint`) and the pause both stop the game while they open, so the reading falls in no frame of play; in the whole
of Flight nothing else opened a scene. Two scenes do open while the game runs, `TdSupersMessage` and `TdDiskAccessIndicator`
(READ: their `bPauseGameWhileActive` is false). So do not turn the shelf on before their values are kept or their cost measured.

## Proof
MEASURED on the host, on the source of the g16 rehearsal (264d7daa) with this change:
- `ME_SCENES_CHECK=1` builds everything again at once and compares each property: 7,259 and 3,095 objects, 0 differ. With a
  `build_again` that forgets the archetype: 1,623 and 1,222 differ.
- Flight, 16,917 ticks, without against with: the render time of all actors after each tick and 170 hashes of
  every property of every object, without what is on the shelf (`AMR_STATE_HASH_SKIP_SCENES=1`), are the same.
- What a page draws, rectangle by rectangle (`drawn` of `me_route_menus.h`): 21 pages and empty screens and one window, the
  same as before. With skins that stay away, 19 of 22 differ.
- `tests/test_me_menus_play.py`: 31 of 32. The other one, the floor of the title, failed
  without this change too; it passes on g16.
- With the address checker: the 32 menu tests and Flight up to tick 15,900 with the pause and its pages at 60, 900, 4,000 and
  15,900: no use of freed memory. A read put in after the release was found.
- Unit tests ui, menu, package, instance, linker, streaming, config, vm, world: 0 failed. The program of the console links.
- Fifty visits: the same number of pieces left behind, 143 KB before and 146 KB after for 38 visits.

MEASURED on the host, on g16 (2f61f0b7) with this change, all on one stage cooked by the g16 rehearsal:
- OFF, against the program of g16 without the change: Flight to its end, 16,892 ticks, the same render time of all actors after
  each tick and the same hash of every property of every object each 100 ticks, nothing left out; the same 23 drawn screens;
  the training, 8,218 frames, the same table but for the memory of the process.
- ON against off: the same, without what is on the shelf. `ME_SCENES_CHECK=1`: 7,259 and 3,095 objects, 0 differ.
- `tests/test_me_menus_play.py`: 32 of 32, off and on. The unit tests named above: 0 failed. The program of the console links.

## Gain
| | Host, MEASURED | Vita, COMPUTED (0.844) |
|---|---|---|
| Flight in play, before and after, tick 60 | 167.02 and 161.66 MB: -5.36 | -4.5 MB |
| At the fullest place of the Avenue (15650, 15900) | -5.24, -5.25 MB | -4.4 MB |
| New with menus against old without, 23 of 28 stops of Flight | 1.9 to 3.0 MB less, was 2.4 to 3.4 more | |
| Pause and its pages, the most at any time over play | 2.1 MB, was 1.0 | 1.8 MB |

At the five other stops the two runs were caught at different moments of a level that loads. About 3.7 MB of the gain are also won
without the real menus.

### Cost
Opening the first scene reads 3,321 objects: 5.5 to 8 ms on the host, 57 ms once, with three runs side by side. COMPUTED for the console
from the loading there (62,417 objects in 5.4 s, files included): about 0.29 s, the game standing still. A page of the
options reads 262 to 555 objects more: 0.02 to 0.05 s. Closing the last scene costs 0.3 to 0.7 ms more on the host.

## Limits and reuse
No run on the console yet: the time of the first pause is the number to look at there (`menu scenes read` in the log).
A script that reads a widget whose values were given back is stopped with an error, where the PC finds the value of the
package; none did in Flight.
OFF by default. An empty file `menu_shelf.flag` in the data folder of the console turns it on, read when the program starts; on
the host `ME_MENU_SHELF=1`. It is the reserve for a chapter that needs the memory more than it minds the first pause.
