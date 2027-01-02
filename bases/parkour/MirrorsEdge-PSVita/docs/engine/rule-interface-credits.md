---
title: The credits read their names a few blocks at a time and move them with the clock
kind: rule
scope: game
status: host-proven
commits: [9d66940e]
files: [src/core/ui/widget_credits.cpp, src/core/ui/widget_credits.h, src/host/ui_action_bench.cpp, tools/ui_tree_bench/actions.py]
games: [Mirror's Edge]
---
## Problem
The scene of the credits opened with its logo and its line, without a name.

## Cause
The PC program draws the names itself. No widget holds them.

## Change
The scene reads the first blocks of names from the text file of the language, draws them with its three fonts, and
replaces the first block by the next one when it has left the screen. At the end it starts again, or tells its script that
the last credits are over. A part of a block can be for one machine: the PC ones are shown, as on the PC.

## Why it is safe
Only this scene runs it. Six blocks at most are in memory, and they go when the scene closes.

## Proof
MEASURED on the host: `amr_me_ui <dir> actions <seed> <count>` rolls random blocks and `tools/ui_tree_bench/actions.py` runs
the PC functions beside it: which line, where, in which font, and the state of the scene. Seeds 21 to 25, 22,875 states,
0 different. A picture of the scene shows the names. Not seen on the console.

## Limits and reuse
The scene, its text file and the mark of the machine belong to this game. The parts for the PS3 stay hidden, as on the PC.
