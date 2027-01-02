---
title: The death of a crowd member, and the state of a film on a screen
kind: rule
scope: engine-in-game-file
status: proposed
commits: [e05d61f4]
files: [src/core/me_training.cpp, tools/pc_function_bench/cases_level.py]
games: [Mirror's Edge, Alice]
---
## Problem
`CrowdAgent.TakeDamage` calls `PlayDeath` when the health is gone, and takes the collision away after it. The native was
missing, so the script stopped between the two. The crowds of all the chapters are made of these agents.
`TextureMovie.Play` and `Pause` were missing too: two level scripts of chapter 6 call them for the screens of the arena.

## Cause
None of the four had been written. `Stop` was a stub that only made a note.

## Change
- `PlayDeath` (0x00fbca90): one of the death animations of the spawner by chance, played once and blended in over
  `ActionBlendTime`. The agent takes no other action afterwards.
- `Play` clears `Paused` and `Stopped` (0x00f3e060), `Pause` sets the first (0x00f3e140), `Stop` the second (0x00f3e200).

## Why it is safe
The four calls failed before, or did nothing.

## Proof
MEASURED on the function bench, 4000 inputs each, all the bits of the PC: `crowd_death`, `movie_play`, `movie_pause`,
`movie_stop`. Red when the first animation is always taken, when `Play` leaves `Stopped` as it was, and when `Pause` and
`Stop` write the flag of the other.

## Gain
Changes the game, not played yet: a shot crowd member no longer stands in the way.

## Limits and reuse
- Our spawner does not give an agent its `ActionSeqNode` and `ActionBlendNode` (READ). Without them neither the PC nor ours
  plays an animation, so our agents lose their collision and nothing else is seen.
- The films themselves are in `rule-films-on-surfaces.md`.
