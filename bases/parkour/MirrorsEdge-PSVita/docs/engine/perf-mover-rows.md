---
title: Scan movers in 64-byte rows and share their common pose words
kind: perf
scope: engine
status: host-proven
commits: [f417a420, cc63e380]
files: [src/core/collision.h, src/core/collision.cpp, src/vita/me_main.cpp, tests/unit/test_level_collision.cpp]
games: [Mirror's Edge]
---
## Problem
The Office has 221 moving meshes. A new list of nearby movers compares the live pose of each one with the pose of its
last projection. That scan caused most of the L1 misses of the collision.

## Cause
The scan read a large record per mover, then the actor, the component and their two property blocks. 68 of the
92 pose bytes are scales, pivots and offsets that are the same for nearly every mover of a level, and each mover had
its own copy.

## Change
Keep one row per mover in one array: the two objects, the binding of the flags, the 24 bytes of place and turn and the
box. A row is 64 bytes on the Vita. The 68 other bytes, the classes and the layout go to a shared record. At most 32
such records exist per level, and a mover that finds the pool full keeps the old path. The scan still reads the live
bytes of the actor and of the component. ME_MOVER_ROWS_SLOW on the host or mover_rows_slow.flag selects the old path.

## Why it is safe
A write counter [misses raw writes](rejected-mover-pose-counter.md), so the scan compares the same live bytes as before,
and any difference takes the old path, which projects the mover again and rewrites its row. The order of the movers and
the narrow test are unchanged. Removing objects shifts the rows with the movers.

## Proof
Every actor is the same on all 56,093 ticks from Start to Plaza, seeds 1 to 3, and with the switch on seeds 1 and 2.
ME_CHECK_POSE compared 93,821,190 probes with the whole pose, 0 differences. The test
alc3_mover_rows_see_each_live_word_and_follow_removal writes each live word of the actor and the component in turn,
then removes a mover. A scan that skips the component and rows left unshifted both fail it.

## Gain
Host: for the modelled misses see the [object order](perf-object-cache-line.md). Instructions rise by about 23,000 per Office tick.
Memory, computed: 72 bytes per mover and at most 32 records of about 100 bytes per level, 19 KB for the Office.

Vita: not measured yet.

## Limits and reuse
The test does not catch a row that is not reset when the pool of 32 is full. No level of the route fills it.
