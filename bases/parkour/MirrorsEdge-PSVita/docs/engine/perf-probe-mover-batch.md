---
title: Share one mover list between the casts of a native probe
kind: perf
scope: engine
status: host-proven
commits: [cc63e380]
files: [src/core/movement.h, src/core/movement.cpp, src/core/me_parkour.h, src/core/me_parkour.cpp, src/core/me_player.cpp, src/core/me_navigation.cpp, src/core/collision.cpp, src/core/collision.h, src/vita/me_main.cpp]
games: [Mirror's Edge]
---
## Problem
A ledge probe, two hands on a wall or a bot's test of a point cast several times in a few units. Each cast read the
pose of every mover of nine levels. A hand on a wall cost about 100,000 instructions.

## Cause
Only the [walking step](perf-walking-mover-window.md) passed a sweep batch. The native probes did not.

## Change
Give each probe a batch of its own, and let CheckLedge continue the batch of the step that called it. When a cast leaves
the window of its batch, build the window again there instead of returning to the full list. ME_PROBE_BATCH_SLOW on the
host or probe_batch_slow.flag selects the old path.

## Why it is safe
No script and no native event runs between the casts of one probe, so no mover can move. The step's batch is cleared
before any script call. The window keeps the order, the live filters and the narrow test.

## Proof
Every actor is the same on all 56,093 ticks from Start to Plaza, seeds 1 to 3, and with the switch on seeds 1 and 2.
ME_CHECK_MOVERS repeated 5,842,651 casts against all movers, 0 differences.

## Gain
Host, millions of instructions per tick, mean of seeds 1 to 3. Office collision: median 1.374 to 1.292, p95 2.701 to
2.580, mean 1.498 to 1.406. Avenue: 1.113 to 1.039, 1.983 to 1.877, 1.095 to 1.020. Modelled L1 misses of the Office
collision 60,577 to 52,407 per tick. A hand on a wall now costs about 32,000 instructions, with the
[wide windows](perf-wide-trace-windows.md). No memory.

Vita: not measured yet.

## Limits and reuse
A probe that starts to call script between its casts must take a new batch after the call.
