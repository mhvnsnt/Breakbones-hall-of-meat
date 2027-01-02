---
title: Which levels are loaded at the start and how volumes select them
kind: rule
scope: engine
status: host-proven
commits: [0481f5c8, 2dedf53f, 467cf5ce]
files: [src/core/streaming.cpp, src/core/streaming.h, src/core/checkpoint.cpp]
games: [Alice, Mirror's Edge]
---
## Problem
Starting at the map's `PlayerStart` loads the wrong rooms, and some levels never load.

## Cause
Three sources request levels, and only the volumes are visible in the map: `LevelStreamingVolume`, Kismet actions, and
the flags in a checkpoint save. On a "Continue", the save decides, and it can hold a level that no volume covers.

## Change
- All sources write the same two flags of the streaming object, load and visible. A level loads if one source wants it.
- The point tested against volumes is the **camera**, not the pawn; before a player exists, the saved view.
- A volume is the union of its convex parts. Taking all planes as one shape makes a volume of several parts contain
  nothing.
- One package loads at a time, in the order of `WorldInfo.StreamingLevels`.
- Actions that wait for a level finish only when it is loaded **and** visible.
- The Kismet of a streamed level gets output 0 of `SeqEvent_LevelLoaded` only; "Beginning of level" is for the levels
  present at the start.

## Why it is safe
A level that fails is reported once, and the action that waits for it is completed so the sequence is not blocked.

## Proof
Save file and list of files opened by the original Alice game: 15 saved levels, the same 15 opened, in the same order
([GROUND_TRUTH.md](../GROUND_TRUTH.md), [STREAMING.md](../STREAMING.md)). Volumes: a five-part volume now contains its
checkpoint.

## Limits and reuse
Engine rules. Loading time is simulated in frames from the package size (30 Hz, 4 MiB per frame) to stay repeatable.
The original's exact unload and garbage collection moments are not known.
