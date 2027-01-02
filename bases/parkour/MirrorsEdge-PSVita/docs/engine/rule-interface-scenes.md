---
title: Interface scenes open, close and run their events with the scripts of the game
kind: rule
scope: engine
status: host-proven
commits: [f9d5c9b6, ccbee8d8, 25924312, a558402b, c01b2e1f, 06b9d44d, 4f854060, b2c35a39, e5a043e6, 992ec17f, b6077f61, 80182f79, 462de20d]
files: [src/core/ui/base_scene.cpp, src/core/ui/base_sequence.cpp, src/core/ui/base_natives.cpp, src/host/amr_me_ui.cpp, tools/ui_tree_bench/stack.py, tools/ui_tree_bench/draw.py, tools/ui_tree_bench/bench.py]
games: [Mirror's Edge]
---
## Problem
The menus of the game are scenes of packages with scripts and small sequences. The engine had nothing to open them.

## Cause
The premade menus replaced them.

## Change
The client keeps the stack of open scenes, copies a scene when it opens, initialises its widgets, activates it, covers
and uncovers the ones below, and saves its values when it closes. At the next step of time
it says to the game whether it must stand still. The events of the widgets run the operations of their
sequences, with delays and variables. The scenes with work of their own at each step (start, main menu, loading, two
messages) do it. The scripts find the native functions they call by name.
The sign of the disk at work has its own place above the stack: it moves and is drawn last and is never the top scene.
A scene starts and stops a film over the whole screen through the film player of the engine (`Runtime::films`); its keys
wait meanwhile. A step of time goes through the open scenes by number, as the PC does: a script may close or open one
meanwhile. The keys that a scene wants are asked again only when a scene or a script says so. The controller of the interface is the class of the game, which holds that wait.

A step of time (0x011e6b50, 0x00c2e000) goes through the open scenes by number, because a script opens and closes scenes while
the list is read: a scene behind one that closes itself waits for the next step, and one that opens is reached in this one. Ours
walked a copy of the list. The sign of the disk comes last and is never the top scene. What the scenes want of the keys is asked again
only after `RequestInputProcessingUpdate` (0x00adb3e0), and a scene that asks for new styles gets them (0x00c82a20).
`ConditionalPropagateEnabledState` (0x00c63370, 0x00c65340) gives the state of a widget to those below it: first its children, then what
is below each of them (0x00c62e30). Ours went down each child first.

## Why it is safe
Nothing calls it yet outside the host tool: the present menus do not change.

## Proof
MEASURED on the host: `amr_me_ui <dir> press 1280 720 TdUI_FrontEnd.TdMainMenu <keys>` opens the main menu with its own
scripts. The four columns slide, New Game opens the page of the difficulty, Options opens Controls and B comes back to
the button it left. The pause opens, Quit asks, and the answer closes it. No script lacks a native function on these ways.
`amr_me_ui <dir> stack` opens and closes empty scenes at random and `tools/ui_tree_bench/stack.py` does it with the PC
functions: 3 seeds, 13,380 values, 0 different calls to script, sounds, scenes left open and wishes for keys or a pause.
Later the same bench with whole steps of time, while the list of scenes changes: 5 seeds, 32,704 values, 0 different.
`tools/ui_tree_bench/draw.py`: order and opacity of what is drawn, 6 seeds, 6,034 values, 0 different.
`tools/ui_tree_bench/bench.py`: the first opening of nine scenes, for one player and four, the ties given by scripts, the
state handed to the children and another size of the screen (540 of them, bit for bit): 0 different.

## Limits and reuse
READ, not in the bench: the copy of a scene, and the script variables that take the widget of their name.
`TdMenuContent` must be loaded: the scripts look for the next scene in it. Operations of the sequences that wait for
their code are named by the tool (`unwritten`). There is no world on the host, so starting a level is not tested.
