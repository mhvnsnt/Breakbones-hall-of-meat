---
title: Give casts of up to 224 units wider windows of their own
kind: perf
scope: engine
status: host-proven
commits: [6b2aaea8, 4350a846]
files: [src/core/level_collision.h, src/core/level_collision.cpp, src/core/collision.h, src/core/collision.cpp, src/vita/me_main.cpp, tests/unit/test_level_collision.cpp]
games: [Mirror's Edge]
---
## Problem
Hands, ledge probes and tests of a point are longer than a walking step. They did not fit the
[windows of nearby leaves](perf-trace-window-leaves.md) and walked the trees of every level each time.

## Cause
The windows accept short casts only. One larger size for all would put more triangles in front of every floor check,
and long casts would push out the windows that the steps use.

## Change
Keep eight more windows of 256 by 256 by 224 units, used only by casts of up to 224 units that do not fit the near ones.
ME_WIDE_WINDOW_SLOW on the host or wide_window_slow.flag turns them off.

## Why it is safe
The containment test, the margins, the order and the exact test are those of the near windows. A cast that leaves its
window takes the whole tree.

## Proof
Every actor is the same on all 56,093 ticks from Start to Plaza, seeds 1 to 3, and with the switch on seeds 1 and 2.
ME_CHECK_WINDOWS repeated 678,320 casts on the whole tree, 0 differences. The test
alc3_wide_windows_give_what_the_full_tree_gives fails when the accepted reach is larger than the window.

## Gain
Host, millions of instructions per tick, mean of seeds 1 to 3. Office collision: median 1.292 to 1.190, p95 2.580 to
2.445, mean 1.406 to 1.306. Avenue: 1.039 to 0.958, 1.877 to 1.760, 1.020 to 0.944. Plaza: no change. Memory, measured on
the host: at most 49 KB, next to 148 KB for the near windows.

Vita: not measured yet.

## Limits and reuse
The sizes come from the lengths of the casts on this route.
