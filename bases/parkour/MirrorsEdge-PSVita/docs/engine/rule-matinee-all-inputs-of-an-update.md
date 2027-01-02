---
title: A Matinee reads all its inputs together, and has no scene when Stop or Pause wakes it
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [1c2f1e40, 14c1ca92, 7bb2d55d]
files: [src/core/kismet.cpp, src/core/matinee.cpp, src/core/matinee.h]
games: [Mirror's Edge]
---
## Problem
A Stop or a Pause sent to a door that slept made it send "Reversed" or "Completed", and what hangs on that output ran.
This changes the game and nobody has played it yet.

## Cause
Random sequences with a Matinee, run by the original program and by ours, showed three differences:
1. An action that runs got a new activation for each input. The original only takes the input (0x00E11D1C).
2. Only the first of several inputs of one tick arrived.
3. The activation (0x00E52070) looks for the InterpData only for Play, Reverse and Change Dir. The end (0x00E3FB20) forgets it.

## Change
- `activate_all` hands over all the inputs of an update and clears them.
- `no_scene` marks an action that Stop or Pause woke. Until its end it does not move (0x00E51DD0, 0x00E3C340) and it sends
  no output (0x00E44F80). A Play that comes before that end does not start it either, as in the original.

## Why it is safe
Only Mirror's Edge uses it. All 2,554 Matinees of the game have an InterpData linked and none saves the field.
The mark uses a free bit of the saved state: an old save reads as "has its scene".

## Proof
`tools/kismet_bench/graphs.py`, Matinees without tracks, 520 random sequences: no difference. In the first 120, 87 differed
with the code before, 15 after the first commit, 2 after the second.
The real sequences of the 94 maps with their InterpData, 1,048 sequences, 11,251,453 values: no difference to the original
program. With the code before, 23 maps differ.
A Play sent to a Matinee that stands at its end without bRewindOnPlay ends in the same update: in Escape_St1_Spt the old code
played it again for its whole length, so what hangs on its end came late.
`matinee_me_inputs_go_on_from_the_present_position` expected an output from a Pause on a sleeping action. The function
bench behind that number had filled in the InterpData by hand; the expected value is corrected.

## Limits and reuse
The tracks and the keys that fire events are not in these sequences; an action that the bench does not have is replaced on
both sides by one without an effect. The rules are those of the engine and fit another game after its own check.
Cost: five more looks at the links for each input. Not measured on the console.
