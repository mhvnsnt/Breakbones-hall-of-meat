---
title: Measure the whole arrival tick with exclusive streaming timers
kind: perf
scope: engine
status: host-proven
commits: [f2296b50]
files: [src/core/arrival_timing.h, src/core/streaming.cpp, src/core/me_sp01.cpp, src/core/world.cpp, src/core/linker.cpp, src/core/package.cpp, src/core/body_blob.cpp, src/core/level_collision.cpp, tools/arrival_timing.py]
games: [Mirror's Edge]
---
## Problem
The frame that makes a level visible can take seconds, and a separate stall can occur several frames earlier.

## Cause
Batch activation registers sequences after actor adoption. The old per-level timer misses this work.
Packages containing fields also bypass the ordinary collection diagnostic. The presentation loop prints
all earlier activations on each swap, including startup and earlier collections.

## Change
Put an ArrivalTick around the game update and an ArrivalZone around each phase. A phase charges elapsed
microseconds to its predecessor on entry and restores that predecessor on exit. This excludes nested reads
and decoding from link and instance costs. Emit one sample per tick with membership or visibility changes.
Use [the log reader](../../tools/arrival_timing.py) to add the scene loop remainder to other.
A respawn prints the same phases twice: `script levels reloaded ... drop` for the levels that leave and `... load` for
their return. `detach_us` is the question which objects of a level with classes stay.

## Why it is safe
Each thread has its own pointer. Scopes restore it on exceptions. Scheduling, callbacks and data ownership
never depend on a time sample.

## Proof
The test `streaming_arrival_accounts_nested_reads_once_and_restores_owner` checks nested phases on a fixed
timeline and restores the outer scope after an exception. `tests/test_arrival_timing.py` checks cumulative
reports, missing rows, double counting and negative remainders. The staged game test
`me_flight_lift_arrival_accounting` checks both streaming samples and their sums. Injecting one extra
microsecond in each total failed both checks. See [the replay measurements](../ME_FLIGHT_STREAMING.md).

## Gain
Host and Vita get the same accounting. This is diagnostic work and makes no speed claim.

## Limits and reuse
Use the scene join only for complete logs of swaps caused by an event on that tick.
[Activation timers](../ACTIVATION_TIMERS.md) defines the columns. Worker execution and later display
preparation are outside the owner clock. The timer measures wall time, including preemption.
