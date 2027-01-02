---
title: The lessons of the training and its page of objectives show with the real menus
kind: rule
scope: engine
status: host-proven
commits: [549c0e3b, fbc084c8, caa44dd6]
files: [src/core/kismet.cpp, src/core/vm.cpp, src/core/me_world.cpp, src/core/me_sp01.cpp, src/automation/scene_eyes.h, src/automation/me_tutorial_route.h, src/automation/me_route.h, src/automation/vita_route.h, src/vita/scene_app.cpp, tools/me_route_texts.h, tools/me_tutorial_run.cpp]
games: [Mirror's Edge]
---
## Problem
The training with the real menus: the automatic player waits for the button of the first lesson for ever. A person saw no
lesson either, and four lines "Initial Label Text" with red marks on the page of objectives.

## Cause
1. `SeqAct_TdTutorialMessage` had no update with the real menus. Its script only opens the scene when the program calls it,
   and we only gave the text to our own HUD, which is empty then.
2. A script that turns a text into a name kept "SubObjectiveLabel_0" in one piece. A package holds the same name as
   "SubObjectiveLabel" and a number, so the page did not find its four labels and could not hide them.

### The rule of the PC
READ. `0x0125ec40`, the update of the action: while `WorldInfo.Pauser` is set it waits. Then it calls
`BeginShowTutorialMessage` and is finished. That script opens the scene, changes its text or closes it.
READ. `0x0114c7f0`, the cast from text to name, builds the name with the split of its number. `make_split` already has the rule.

## Change
Kismet calls the script when the scenes of the PC are in use. The cast uses `make_split`. `enable_menus` lets go of the
message object of our HUD: the training makes its HUD first, and that object said that our HUD draws the texts.
The automatic player reads the text of the open scene (`scene_eyes.h`), sees the page of objectives and the question at the end,
and gives SELECT to the menus. On the console its route goes on while the page of objectives stops the game.

## Why it is safe
Without the real menus the action and the eyes do what they did. The cast changes only texts that end in "_" and a number.

## Proof
MEASURED on the host, the whole training by `tools/routes/tutorial.route`, both runs to their end without a death: 8219 ticks
with our HUD, 8218 with the menus. The same 37 lessons in the same order, each opens and closes at the same tick, or one or two ticks apart. The
page of objectives opens at tick 524 and closes at 543 in both, and the question comes at the end. The controls come back one
tick later with the menus, because the game stands still while its page is open; the later differences follow from that.
Our HUD shows a 38th text for one tick (4816, the start of a lesson clears it); the scene never opens it.
Two hint windows open besides (ticks 605 and 6832), which only exist with the menus.
MEASURED: pictures of the scenes. The page of objectives reads "Les bases, Commandes de base" after the change of the cast.
`tests/test_me_training_menus.py` repeats this. The same route with the new eyes and the old action stops at the first lesson
(exit 2, line 5): no scene opens.
`tests/unit/test_vm.cpp`: the cast.

## Limits and reuse
Nothing was seen on the console. The cast is shared with the other games of the engine; only Mirror's Edge was run with it.
`ME_ROUTE_TEXTS=<file>` lists the texts with their ticks, `ME_ROUTE_PICTURES=<folder>` takes a picture of each scene.
