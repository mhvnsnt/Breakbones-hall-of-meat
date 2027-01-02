---
title: A level opens and closes the scenes of the menus, and starts and ends with them
kind: rule
scope: engine
status: host-proven
commits: [6eb7bc7c, 344d908e, 045bc86c, 8dc02d99, 88a57898, a71111a7, 38108dae, b81367d2, 0f94588a, 416ebce4]
files: [src/core/kismet.cpp, src/core/me_menus.cpp, src/core/me_title.cpp, src/core/ui/base_scene.cpp, src/core/ui/base_sequence.cpp, src/core/ui/base_natives.cpp, src/core/me_menus.h, src/core/me_world.cpp, src/core/player.cpp, src/core/game.cpp, src/core/me_sp01.cpp, src/core/me_runtime.cpp, src/vita/me_main.cpp, tests/unit/test_me_menus.cpp]
games: [Mirror's Edge]
---
## Problem
The scenes ran beside the game. A map could not open one, nothing closed them when a level ended, and the orders of the
menus (start a map, go back to the main menu) went nowhere.

## Cause
The sequence of a map holds operations of the interface: TdMainMenu opens its start screen with UIAction_OpenScene. Our
Kismet did not know the class UIAction. The viewport of the player had no interface either, so the script of the pause
key found nothing to open.

## Change
Kismet gives every UIAction of a level to `Kismet::interface_action`, a function that only a session of menus sets.
`MeMenus` holds that session: it reads the menu packages, takes the keys, and turns `Runtime::command` into an order
(a chapter, a checkpoint, the options, or the main menu) that the loop of the program obeys. `MeTitle` runs the map of
the main menu. `leave_level` tells the scripts, then closes every scene from the top to the bottom.
UIDynamicDataProvider takes and frees one object, of the class that it names.

### Continuing from the title
The title built its own folder list. A level relied on a list saved at language startup and appended
only `plain`. With an incomplete list, the chapter could miss `menus/TdUIResources.upk` and report
only the last open in `plain`. The console title, training and story now build the same search order
from the current root and language on each boot. Explicit host folders take precedence, followed by
`menus/<language>`, `menus`, then `plain`. An unsuccessful search reports each attempted path and error.
Already linked packages are kept and only the button sounds remain optional.

## Why it is safe
Without the option "real menus" nothing sets `interface_action`: a UIAction of a level is then handled as before.

## Proof
`me_menu_packages_continue_uses_the_card_even_without_startup_folders` uses synthetic v536 packages to
check the localized font, the shared resource ahead of a duplicate in `plain`, legacy fallback, a
second load and a malformed shared package. On the Mac the title and all nine first story zones linked
with the retail menus in FRA and INT. The test read the source path of TdUIResources in each linker.
With a profile set to the Mall checkpoint, two presses of Cross in the running title returned the
SP05 order in each language. The host started the story with menus enabled and resumed that checkpoint.
Removing the shared folder or the language folder separately failed the unit test.

The original console log only retained the final error, so it cannot tell whether the earlier open
failed on the device or the folder was absent from the list. A console replay remains to be done.

MEASURED, tools/ui_tree_bench/stack.py, 4 seeds, 27,520 values, 0 different from the PC program: close all the scenes
0x011e6da0, open and close by an operation 0x00e6d290 and 0x00e6d390, take and free an object 0x00cb13e0 and
0x00cb1470. The bench found two faults, repaired: opening a scene that is open already is a success, and the class of
the provider was never read, so it took any object.
MEASURED, tests/unit/test_me_menus.cpp: the words of an order of the menus and what each one asks for.
MEASURED, tests/test_me_menus_play.py: ten ways of a player, from the title to the end of a chapter.

## Limits and reuse
Films of the menus end at once (docs/KNOWN_DIVERGENCES.md). Where the PC calls 0x011e6da0 was not read: ours follows
the scripts of the end of a session. Any UE3 game with menus made of UIScene can use it.
