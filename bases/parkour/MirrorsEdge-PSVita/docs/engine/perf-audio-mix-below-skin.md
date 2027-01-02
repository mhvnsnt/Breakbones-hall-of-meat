---
title: Mix the sound below the threads that draw
kind: perf
scope: engine
status: proposed
commits: [295ebd7b]
files: [src/vita/me_audio_bridge.h, src/vita/me_audio_bridge.cpp, src/vita/scene_app.cpp, src/vita/me_main.cpp, tests/unit/test_me_vita_glue.cpp]
games: [Mirror's Edge]
---
## Problem

The second skinning lane often starts late. With the player alone, the skin took 3.5 ms in some frames and 7.1 ms in others (Vita, E3, 22 December).

## Cause

Deduced, not measured. The mixer gets its block at the end of the tick, just before the skin starts. It runs at priority 0x58, above every thread that draws, and it also decodes the music. Three threads then want the two cores that the game leaves.

## Change

With `audio_low.flag` at the data root, the mixer thread lowers itself to 0x10000108 while it mixes and decodes a block, then returns to 0x58 before it gives the block to the port. That is below the game, render and skin threads (0x10000100) and above the loaders (0x10000110). Without the flag nothing changes: this is the only one of the skinning changes that is off by default.

The thread that feeds the port stays at 0x40. Mirror's Edge has no separate music decoder thread.

The log now says, at each checkpoint and where a sound gap happens (at most every five seconds):

    SP01 audio reserve frame=N underruns=N shortage=N reprime=N dropped=N queued=N lowest=N

`lowest` is the fewest frames the port had left when the mixer woke, since the previous line. 48 frames are 1 ms, and the full reserve is 8,192. The line at the end of a scene adds `low_mixes` and `low_error`, the first refusal of the new priority (0 if accepted).

## Why it is safe

The mixer holds no lock shared with the game while its priority is low: the queue is taken before and released after, at 0x58. The game waits for the mixer only when the queue is full.

A mix that waits for a core uses the reserve, 171 ms. When the mixer thread fails to lower itself, it keeps its old priority and says so.

## Proof

`me_vita_glue_audio_mix_below_the_skin_keeps_the_same_frames`: same number of frames with and without the flag, one lowered block per tick once the port plays, and the usual priority again after each block. The host has no thread priorities. Only the console can prove that no gap appears.

## Gain

| Scene | Host | Vita |
| --- | --- | --- |
| E3, player alone | not measurable | not measured |

The review predicts −2.1 ms. That is a model, not a measure.

## Limits and reuse

Drop it at the first underrun or shortage that the old order does not have. A mix that throws leaves the thread low, but its sound is already lost then. `VorbisPrefetch` (0x60) belongs to Alice and is not changed.
