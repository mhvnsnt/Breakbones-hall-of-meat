---
title: A grid of actors for swept traces
kind: rejected
scope: engine
status: reverted
commits: []
files: [src/core/actor_collision.cpp]
games: [Mirror's Edge]
---
## Problem
Each trace of the player tests the list of actors that may move, about 13 after filtering.

## Cause
A linear list looks like the classic case for a grid.

## Change
A grid of actor boxes was kept up to date by comparing memory words, as for [touches](perf-touch-broadphase.md), and each
trace asked the grid first.

## Why it is safe
Results were the same; it was refused for its cost.

## Proof
Measured with `me_sim_perf` (`docs/ME_SIM_PERF.md`, pass 2).

## Gain
A loss on the host: collision 0.22 to 0.24 ms per tick, for about 0.10 ms without the grid. Vita not measured.

## Limits and reuse
Checking the words costs more than testing 13 actors, and brushes had to stay in an always-tested list. Try again only
with hundreds of moving actors. The filter that works is [motion candidates](perf-motion-candidates.md).
