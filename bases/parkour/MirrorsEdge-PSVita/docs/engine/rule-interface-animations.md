---
title: Animations of the interface change opacity and colour as on the PC
kind: rule
scope: engine
status: host-proven
commits: [d8d70925]
files: [src/core/ui/base_animation.cpp, tools/ui_tree_bench/anim.py]
games: [Mirror's Edge]
---
## Problem
The logo, the stars of a race and the picture of the pad fade and flash by small animations of the engine.

## Cause
The function that moves them on was missing.

## Change
A widget keeps a stack of running animations. Each step finds the two keys around the time, mixes them, and gives the
result to the opacity or the colour (0x00C5AFE0, 0x00C5B090, 0x00FCAB60). The end is told to the script.

## Why it is safe
Only the widgets that asked for it are visited, and no scene is open in the present game.

## Proof
MEASURED: `amr_me_ui <dir> anim` makes random animations and `tools/ui_tree_bench/anim.py` runs the PC functions on them:
3 seeds, 900 widgets, 8,983 values, the same bits.

## Limits and reuse
The four animations of the game use opacity and colour. The engine has other tracks (position, rotation, visibility):
the tool names them when one is met, and they do nothing.
