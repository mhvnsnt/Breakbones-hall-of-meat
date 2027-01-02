---
title: Look up music banks in linker slot order
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [28a65baa]
files: [src/core/kismet.cpp, src/core/kismet.h, src/vita/me_sp01_vita.cpp, tests/unit/test_kismet.cpp]
games: [Mirror's Edge]
---
## Problem

Crossfades intermittently stall the game thread while resolving a named music bank.

## Cause

An unlinked track name fell back to visiting every object. An initial index built at Kismet construction was invalidated before the first crossfade.

## Change

Build the ordered bank slots during character loading after checkpoint selection. On ordinary links inspect only holes and appended slots, ordering reused slots before the new tail. Rebuild on unload and detached relink.

## Why it is safe

The linker advances its binding revision when packages change. Removal and detached relink also advance the generation. Other additions only append or fill holes. VM-created objects are outside this table. Keep explicit variable links first, read VarName and the property block live and use the first matching slot.

## Proof

ME_CHECK_MUSIC=1 compared every indexed result to the original full scan. Five replays matched aeb0ff5f with ME_CHECK_BINDINGS=1, including draw, audio trace and prop bytes. The music bank unit test covers renamed duplicates, holes, reuse and appends. Vita cross-build passed.

## Gain

Host medians of three alternating runs, total music lookup µs per tape. Rooftop 1403 to 2, Plaza 1390 to 3, move30 1427 to 3, Paper 2559 to 4. E3 had no fallback lookup.

Not isolated on the Vita. Between builds 36b2457a and c7990c4d, which differ by other changes too, the longest frame of the rooftop replay fell from 449 to 323 ms and that of move30 from 445 to 321 ms.

## Limits and reuse

A lookup after unloading can still need a rebuild. The index relies on linked class layouts remaining fixed. Re-cook after core edits.
