---
title: States, focus, navigation and keys of the interface follow the PC
kind: rule
scope: engine
status: host-proven
commits: [f9d5c9b6, b5f424ff, a70aee81, e0ab1f17, ef727559, cdce631f]
files: [src/core/ui/base_state.cpp, src/core/ui/base_navigation.cpp, src/core/ui/base_input.cpp, tools/ui_tree_bench/bench.py]
games: [Mirror's Edge]
---
## Problem
The scripts of the real menus expect the engine to say which widget has the focus, where a direction leads, and which
widget hears a key.

## Cause
Our premade menus have their own list and their own key code, unknown to the scripts.

## Change
Each widget has its stack of states with priorities and player masks. The focus goes down to a child and is told to the
owners. The neighbours come from the positions, or from the ones that the scene forces. A key goes from the interaction
(0x00C31420, a stick 0x00C32550) to the client, the scene and the subscribers; the class of the widget gives it a
meaning from the alias table of the player's configuration. The address of the PC function stands beside each of ours.

## Why it is safe
Nothing runs while no scene is open, and the present menus do not call it.

## Proof
MEASURED: `amr_me_ui <dir> drive` writes random orders, and `tools/ui_tree_bench` gives them to the functions of the PC
program in an emulator: 9 scenes, 200 orders each, several seeds, 0 different states, focus entries, neighbours, script
calls and subscribers. The bench found four faults of ours, now fixed: the question asked before a widget takes the
focus, keys registered before the ones of the owners, a missing sound, and two exchanged times.

## Limits and reuse
Not run by the bench: the previous control (Shift and Tab), the key function of a scene, the actions tied to a key
(none in these scenes), the loading of an alias class. Tool tips and context menus are left out. One player.
