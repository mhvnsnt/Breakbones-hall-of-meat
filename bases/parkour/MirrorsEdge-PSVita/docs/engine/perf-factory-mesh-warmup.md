---
title: Warm resident bot meshes during character loading
kind: perf
scope: game
status: host-proven
commits: [0c82aec8]
files: [src/vita/me_sp01_vita.cpp, tests/unit/test_me_sp01_vita.cpp, tools/me_pad_bench.cpp]
games: [Mirror's Edge]
---
## Problem

The first patrol or assault bot pays for its skeletal mesh inside a live factory tick.

## Cause

The bot template selects the mesh by asset path. The animation cache previously waited until the component needed it.

## Change

Walk the checkpoint's sequence objects during character loading. Resolve the factory's template override or default, and decode its resident primary and additional meshes through the animation cache.

## Why it is safe

No package loads, object creation, template setup or random selection. Missing paths and released bodies without retained data keep their normal demand load.

## Proof

The Rooftop_Action test failed before warming and passed after. Reading the patrol mesh caused no further decode. Linker slot count and actors were unchanged. ME_CHECK_BINDINGS=1 and the path, teleport and music checks passed on all five tapes with matching aeb0ff5f hashes, draws, traces and props. Vita cross-build passed.

## Gain

Host medians of three alternating runs with ME_TIMERS=1. The memory delta counts decoded mesh storage using animtree_asset_memory. Times are milliseconds.

| Route | Tick mesh before → after | Character load before → after | Extra decoded bytes at boot | Vita |
| --- | --- | --- | --- | --- |
| Rooftop | 1.15 → 0 | 6.49 → 10.02 | 1,108,842 | not measured |
| E3 | 2.14 → 0 | 9.71 → 12.10 | 484,950 | not measured |
| Plaza | 1.92 → 0 | 9.58 → 13.64 | 1,081,304 | not measured |
| move30 | 1.37 → 0 | 6.61 → 10.55 | 1,108,842 | not measured |
| Paper | 0 → 0 | 9.11 → 10.86 | 484,950 | not measured |

## Limits and reuse

Factories may never fire during a tape. Their resident meshes use memory earlier, including on Paper. The estimate excludes allocator overhead and bone-name tables. Measure boot time and free memory on hardware.
