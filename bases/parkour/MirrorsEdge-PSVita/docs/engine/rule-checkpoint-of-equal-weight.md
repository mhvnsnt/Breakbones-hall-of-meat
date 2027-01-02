---
title: A checkpoint of the same weight replaces the active one
kind: rule
scope: game
status: host-proven
commits: [8d99ce48]
files: [src/core/me_campaign.cpp]
games: [Mirror's Edge]
---

## Problem
A start from the last checkpoint of the first chapter, `SWAT_Response2`, kept that checkpoint active. The table of the chapter
gave it the weight 41. The map gives it 40, the weight of `SWAT_Response`.

## Cause
The level names `SWAT_Response` again when `SWAT_Response2` loads: checkpoint loaded, input off, then the checkpoint action.
The weight 41 was put there to refuse it. The script of the game refuses a new checkpoint only when its weight is lower.

## Change
The table holds the weight of the map. `SWAT_Response` becomes active as soon as the level names it.

## Why it is safe
This changes the game: after a death there, she comes back at `SWAT_Response`, 17 units beside. No other checkpoint of the
table differs from its map: a test compares them all.

## Proof
Read in the links of the map and in the script (`OnTdCheckpoint`, `ShouldDoCheckpoint`, `SetNewCheckpoint`).
Recorded in the PC program: a start from `SWAT_Response2` stands at y 4149.45; after a death there she comes back at y 4166.45,
the place of `SWAT_Response`. Tests: `me_sp01_vita_continue_story` and the test of the weights.

## Limits and reuse
The handler of the action already reached the script since each linked target runs its handler, so the active checkpoint had
changed before this commit. This commit takes the wrong weight away.

Cost: none.
