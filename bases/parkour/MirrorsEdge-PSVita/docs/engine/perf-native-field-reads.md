---
title: Bind repeated movement and firing reads by class
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [764f282b, ea0e0f01]
files: [src/core/bound_reads.h, src/core/movement.cpp, src/core/movement.h, src/core/me_ai.cpp, src/vita/me_main.cpp]
games: [Mirror's Edge]
---
## Problem
Walking, velocity integration and bot fire decisions repeatedly resolve the
same field names on the same pawn or controller.

## Cause
Even hits in the world property cache require a generation check, a hash,
a string comparison and a class scan. Multiple movement substeps and firing
checks repeat that work on each bot.

## Change
Bind typed fields once per concrete class. Select the row at entry to pawn
physics or the fire decision. Keep reads of other objects, optional missing
fields and all writes on their original named paths. Keep the row alive across
nested calls. Validate the provider, linker generation and binding revision
on entry, as the world property cache does.

## Why it is safe
A field stores the descriptor and the spelling of the key. It reads the live
property buffer at each use, including after callbacks. Boolean bit masks and
component references use the same rules as World. Binding never interns an
optional name. Named setters retain touch invalidation, boolean notifications
and Matinee base handling.

## Proof
The synthetic test uses GroundSpeed on two classes at different offsets,
changes a value between reads, then removes a level and verifies a fresh
binding. It failed when both classes shared a row and when the cache ignored
the unload. Fast, slow and checked replays matched d0f1c149 on every frame of
Flight (16,488) and Office with two deaths (10,362). Compared exact position
bits, heading, movement, checkpoints, death state, input, VM steps, calls and
gameplay report rows.

## Gain
### Host measurements
Across 51 Office ticks starting at frame 7000, the host review measured
267.06 million instructions with ME_NAMES_SLOW=1 and 262.37 million with
bound reads (1.8% fewer). The count covers only the tick with the touch
audit disabled. ME_CHECK_NAMES=1 found zero differences in 3,248,150
Flight reads and 2,177,913 Office reads. Vita timing is pending.
Compare the same Office fight with and without names_slow.flag and check
names_slow in boot.log.

## Limits and reuse
ME_NAMES_SLOW=1 selects named getters on the host. A row is for one concrete
class during one native call. A new receiver needs its own row. This change
covers the movement solver and bot fire checks only. The test exercises level
unload and two classes with different offsets. Reusing the address of an
unloaded class for a new class remains untested.
