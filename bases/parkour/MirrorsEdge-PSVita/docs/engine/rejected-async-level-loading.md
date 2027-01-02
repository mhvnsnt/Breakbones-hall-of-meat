---
title: Prepare streamed levels on a worker thread during play
kind: rejected
scope: engine
status: rejected
commits: [38a111e4, 97b66c7d, ea1f3480, 2c6ba3db]
files: [src/core/async_level_loader.cpp, src/core/async_package_loader.cpp, src/core/activation_bundle.cpp, src/core/scenario.h]
games: [Alice]
---
## Problem
Loading a level during play stops the game while the package is read, linked and started.

## Cause
All steps run on the game thread.

## Change
Three options, in the code and off by default:
- `async_load 1`: the collision file is read and checked by a worker;
- `async_load 2`: package tables and first bytes of objects too, with a private table of names;
- `load_bundle 1`: one file per level with these bytes in order, LZ4 or zstd.

## Why it is safe
The worker sees no live object. The game thread takes the result at a fixed tick and waits if it is late, so replays give
the same states.

## Proof
L1 and W1: same 240 state hashes in all modes, also with a delay added to the worker (97b66c7d).

## Gain
Bundles, W1 start: 3,618 -> 30 reads and 24.5 -> 2.3 MB for the packages (host). Vita: no result found.

## Limits and reuse
Not accepted because creating objects, `BeginPlay` and Kismet stay on the game thread and take more than the 2 ms that were
the goal. The part to reuse is the private name table and reader state of the worker. Mirror's Edge took another way:
[read the next zone early](perf-scene-prefetch.md) and switch at a story moment.
Detail: [ASYNC_LOADING.md](../ASYNC_LOADING.md), [LOADER_STAGE2.md](../LOADER_STAGE2.md).
