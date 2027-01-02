---
title: Separate display cadence and ten nested costs in MEFP version 3
kind: format
scope: engine-in-game-file
status: host-proven
commits: [cf4ebe43, cd691b7c]
files: [src/core/frame_timers.h, src/core/me_path.cpp, src/core/me_navigation.cpp, src/core/actor_collision.cpp, src/core/kismet.cpp, src/core/skelmesh.cpp, src/vita/frame_probe.h, src/vita/frame_probe.cpp, src/vita/scene_app.cpp, src/vita/me_sp01_vita.cpp, tests/unit/test_frame_probe.cpp, tools/frame_probe.py, tests/test_frame_probe.py, tools/me_pad_bench.cpp]
games: [Mirror's Edge]
---
## Problem

A long tick can be absorbed by the display queue. The original totals also hid individual spawn and snapshot stalls.

## Cause

Game loop intervals measure work submission. Only consecutive presentation samples show how many vblanks a frame occupied.

## Change

Keep late intervals and report the matching log's display FPS, intervals over two vblanks and excess vblanks. Append ten inclusive microsecond counters to the v2 record. Tick covers path search, walk probe, both destination scans together, factory, mesh load and music lookup. Snapshot covers camera lookup, bound sync, full sync and wait for the binding lane. Flag 4 marks a bound miss. The high byte of the flags holds the number of NPC bodies drawn, which the vertex count stops giving once levels of detail exist. It is zero in older files, and the reader then divides the vertices.

## Why it is safe

Each timer unwinds on return and exception. The worker writes only its bound counter and the game thread tests the result after the join. The reader selects 96, 128 or 168 bytes per chunk and skips gaps in display logs.

## Proof

All 15 recorded passes matched the review counts. Mixed reader tests and four frame_probe tests passed. ME_TIMERS=1 and ME_CHECK_BINDINGS=1 on the five host tapes reproduced every frame hash, draw, trace and prop byte against aeb0ff5f. The forced binding misses ran full sync. Vita cross-build passed.

## Gain

Host median of seven alternating million-call loops at -O3 was 1.45 ns per disabled scope and 43.19 ns enabled. Vita not measured.

## Limits and reuse

The fixed ring now reserves 5.25 MiB. These counters are inclusive. A nested teleport contributes to destination twice. The tick timer binding lasts through the end of the loop body, so mesh loads during snapshot can appear in the tick mesh column. Do not sum the counters or subtract them from tick. Sub-microsecond calls round down. The host bench does not run the live camera. Cadence covers the whole matching log, including intervals absent from the game loop summary.
