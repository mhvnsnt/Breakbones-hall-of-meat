---
title: Bind navigation fields per search and group walking sweeps
kind: perf
scope: engine-in-game-file
status: vita-measured
commits: [81e6fa7c, 764f282b, 74bc91ce]
files: [src/core/me_navigation.h, src/core/me_navigation.cpp, src/core/me_trace.h, src/core/actor_collision.cpp, src/core/me_path.cpp, src/core/me_path_fields.h, tests/unit/test_me_sp01_kismet_ai.cpp, src/vita/me_main.cpp, tools/me_pad_bench.cpp]
games: [Mirror's Edge]
---
## Problem

One controller can retry a blocked route and walk probe every tick.

## Cause

The search resolves the same property names across the whole navigation list. Each walk sweep rechecks every mover pose.

## Change

Bind one layout per node or reach-spec class per search, with a smaller layout for nearby anchors. Reuse the row for every field on that object. The inlined cost calculation reads live values, including the old path, limits and traffic. Each walk groups mover sweeps and takes one ordered list of blocking actor shapes on its first cast. The stack-owned batch ends with the walk. path_slow.flag selects named access, separate sweeps and the original 64-row table.

## Why it is safe

Keep every search and every sweep. No script runs between the walk sweeps. Binding never interns optional names. Missing fields take the same named access on first use. Direct stores cover scalar navigation links, ints and search flags. Changed bits call World::stored. References into the class table survive growth. The route and users are always read live. The pawn and trace policy stay fixed during a walk. Every cast still checks the exact shape intersection and component flags in the original order, including first-hit ties. Projectile and ordinary movement traces do not use this batch.

## Proof

ME_CHECK_PATH=1 saves the original node bytes, runs the named search, restores and compares the selected node and every written node block after the bound search. The retail directed route test passed including transient cost consumption. The randomized test also compares 1,500 routes and 4,500 reachability probes, including moved doors. Both modes matched all 3,930 frames against aeb0ff5f with ME_CHECK_BINDINGS=1 and byte comparisons of draws, trace and props. Vita cross-build passed.

Two SP01 regression tests isolate the actor list and link class checks. Moving the player cylinder into and out of a clear walk catches a blocker list retained across walks. Allowing the two networks to connect and making link 7953 otherwise walkable catches a search that ignores `ProscribedReachSpec`.

## Gain

Host Plaza 796–899, medians of three alternating runs of me_pad_bench with ME_TIMERS=1. The first implementation reduced search from 143 to 106 µs and walk from 152 to 135.5 µs. Independent review measured 137 to 101 and 147 to 132 respectively. That left most of the tail cost.

Five alternating runs against 6e64211e on a shared host, same tape and timers. The median of each run's frame medians fell from 197.5 to 139 µs for search and 147.5 to 106.5 µs for walk. With the larger memo and class rows already in place, walk alone fell from 142 to 106.5 µs when batching blockers. The largest observed Plaza walk batch used eight reserved entries for five actors, 448 bytes on this host. Layout rows live only during the call. Compiler load varied, so compare builds within a run series.

A second five-run comparison pinned to cores 4, 12 and 14 gave 197.5 to 142 µs for search and 166 to 127 µs for walk. The batch alone measured 139.5 to 127 µs. To isolate it from load changes, a temporary host build alternated just the blocker batch on adjacent frames, swapping parity in three pairs of runs. Each frame in the tail made one probe. The median of the six within-run savings was 17 µs. Pairing adjacent frames gave 17.75 µs. All six replays matched the frame hashes.

Vita, build c7990c4d, Plaza replay, 900 frames, three passes each with and without `path_slow.flag`, same path, draws and triangles in every pass. Medians:

| | `path_slow.flag` | Default |
|---|---|---|
| Frames 796–899, mean interval | 39.6 ms | 33.4 ms |
| Frames 796–899, longest | 44.9 ms | 37.2 ms |
| Lost vblanks, whole run | 48 | 10 |
| Shown frames per second | 29.19 | 29.80 |
| `path` and `walk` per frame | 1.06 and 0.90 ms | 0.38 and 0.49 ms |

## Limits and reuse

The `path_slow.flag` switch restores the original 64-row table for all short sweeps, including player movement. Use the `path` and `walk` timer columns to judge navigation because the total tick also includes those player sweeps.

The replay map has no node with `SpecialMoveCost`, so the replays do not cover the special-move cost calculation.

The field bindings and actor list expire at the end of each call. If the walk ever dispatches script, split the batch there. Re-cook after core changes.
