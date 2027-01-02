---
title: A body that gets no model, or the model it has, keeps its animation
kind: rule
scope: game
status: host-proven
commits: [c3ffa0df, da10087c]
files: [src/core/natives_anim.cpp, src/core/animtree.cpp, tools/pc_function_bench/cases_scene.py]
games: [Mirror's Edge]
---
## Problem
`SetSkeletalMesh` with the model that a body already has started its animation tree again. With no model at all, the body
lost its model.

## Cause
Our native stored the argument and dropped the tree each time. It also read three arguments, the function of this game has
two: a call from our own code would have failed.

## Change
- 0x00d23ff0: no model, or the one that is there, changes nothing. Another one starts the tree again, as before.
- The native reads two arguments in Mirror's Edge.
- 0x00cf5cf0: when a profile of an aim node names a bone twice, the first part counts. Ours took the last one.

## Why it is safe
Another model takes the same way as before. The tree of the PC keeps its nodes in that case, and so does ours: they are the
objects in `Animations`. The other games keep the old way.

## Proof
Function bench, 4,000 inputs each, MEASURED:
- `set_model`: 1,363 differed before the change, now none.
- `set_no_model`: 4,000 differed, now none.
- `aim_bones`: 1,052 differed, now none.

## Gain
Host: a result equal to the PC. No time was measured.
Vita: not run.

## Limits and reuse
- Whether a level ever gives a body the model it has, or none, was not looked for: how often a player meets the
  difference is not known. `SetupTemplate` of a policeman tests for an empty model itself.
- The rule of the aim node does not show in the game: none of the 17 profiles in the five `AT_` packages of the
  characters names a bone twice.
- The PC starts the tree inside the call, ours at its next use.
