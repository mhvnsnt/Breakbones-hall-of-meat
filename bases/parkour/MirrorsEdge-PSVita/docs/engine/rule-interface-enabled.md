---
title: No widget is enabled below a disabled one
kind: rule
scope: engine
status: host-proven
commits: [1a88d55b, 2e283284, 57bca335]
files: [src/core/ui/base_natives.cpp, src/core/ui/base_scene.cpp, src/core/ui/widget_lists.cpp, src/host/amr_me_ui.cpp, tools/ui_tree_bench/bench.py]
games: [Mirror's Edge]
---
## Problem
A script that asked if a widget can be used heard yes for a button on a disabled panel. A script that asked for a sound heard yes
for a name that the skin does not have.

## Cause
`UIScreenObject.IsEnabled` has two arguments: the player, and a place where the function writes the index of the state. Ours took the
second one for the wish to ask the owners, and did not ask them. `IsFocused` left the same index unwritten.

## Change
- `IsEnabled` (0x00c63650) always asks every owner up to the scene (0x00c5a050), and gives the place of the state in the stack.
- `IsFocused` (0x00c63770) gives that place too.
- `PlaySceneSound` (0x00c55410) and `PlayUISound` (0x00c30bd0) answer if the skin has the name of the sound.

## Why it is safe
The three functions only answer. Nothing asks them each tick.

## Proof
MEASURED: `amr_me_ui <dir> drive` asks a widget of any depth after each order, and `tools/ui_tree_bench/bench.py` runs both functions of
the PC whole, up to the scene: 3 seeds, 13,500 answers, 0 different, 3,292 times not enabled. With the old rule the case stops at 41 differences.
The answer about a sound was read, not run.

`57bca335` is the same change as `1a88d55b` on another branch.

## Limits and reuse
Generic. The same runs show other differences that were there before: 6 more changes of style of a label button, and with other seeds
the repeat of a stick.
