---
title: Events of the interface run their operations at the next step of time, as on the PC
kind: rule
scope: engine
status: host-proven
commits: [5ff7a16d, 967f18fa]
files: [src/core/ui/base_sequence.cpp, src/core/ui/base_scene.cpp, tools/ui_tree_bench/sequences.py, src/core/ui/base.h, tools/ui_tree_bench/actions.py]
games: [Mirror's Edge]
---
## Problem
What hangs on a click ran inside the click. A script could then see the result one frame before the PC shows it.

## Cause
We ran every event at once. The PC program does so only for the event of a widget that has just been made, or when a
script asks for it (0x00C634B0, 0x00E6CA60).

## Change
The other events wait in the sequence of the widget until the next step of time. Four more differences went away: a
delayed operation goes behind the ones that wait, a sequence that turns on itself stops after 999 operations, the action
that gives the focus takes widgets only and the first player, and a sequence that is not enabled stands still.
`event_variables` writes what an event tells the variables linked to it, before it runs: who caused it, the player and the
pad (0x00e5fee0), the state when the event is one of a state and has an owner (0x00e60090), and the old and the new index of an
option (0x0126c520). Ours did not write the two indexes, and gave a state for any event of a state.

## Why it is safe
No scene is open in the present game.

## Proof
MEASURED: `amr_me_ui <dir> sequences` makes random sequences with delays, closed links and loops, and
`tools/ui_tree_bench/sequences.py` runs the PC functions on them: 4 seeds, 240 sequences, 363,765 values, 0 different.
MEASURED: `tools/ui_tree_bench/actions.py` runs 0x00e60090 and 0x0126c520 on 900 random events with five links each, seeds 21
to 23: 0 different. 0x00e5fee0 runs in the bench of the sequences, seed 31, 65,726 values: 0 different.

## Limits and reuse
READ, not run by the bench: the enabled flag, the time between two turns of an event, and the
actions on real targets.
