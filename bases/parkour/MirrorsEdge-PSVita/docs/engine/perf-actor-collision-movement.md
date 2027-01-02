---
title: Skip empty BSP levels and defer unused actor and floor reads
kind: perf
scope: engine
status: host-proven
commits: [9ca47fb812]
files: [src/core/actor_collision.cpp, src/core/level_collision.cpp, src/core/level_collision.h, src/core/movement.cpp, tests/actor_move_replay.cpp, tests/unit/test_actor_collision.cpp, tests/unit/test_level_collision.cpp]
games: [Mirror's Edge]
---

## Problem

Short traces revisit empty BSP trees and read coordinates they never use.
In 120 playable ticks per chapter with actor broadphase on, SP01a, Heat and
Mall made 2,953 / 1,162 / 1,329 level traces, 9,218 / 249 / 1,866 cylinder
checks and 120 / 120 / 637 pawn ticks. No weapon melee tick ran.

## Cause

Each BSP query rebuilt global triangle offsets. Cylinder rejection copied
three axes even on an X miss. Walking read two positions and the relative
offset even when a step already supplied the support.

## Change

Link eligible levels by index and cache triangle bases when updating level
statistics. Read cylinder axes in order with four-byte copies. Copy the
previous contact only when walking into the floor and defer the offset
comparison until testing reuse of stationary world geometry support.

## Why it is safe

The chain skips only the zero-leaf case already rejected by near_tree.
It includes every entry for mixed data, counts every triangle, retains
activation order and rebuilds on level changes. Both cylinder sizes are
validated before testing X. Comparisons, rounding order, contact tie breaks
and the StepUp normal stay unchanged. No new allocation site or shared scratch.

## Proof

Compare 34b4f1e2 with 68b6e4400. Link tests/actor_move_replay.cpp against
each Release core using its compile definitions. Pass DATA TABLE CHAPTER
STAGE OUTPUT with a private zone copy. Compare output files byte for byte.
All 360 forward ticks at 30 Hz matched on world and ordered collision digests
across SP01a, SP03 and SP05, including 46,080 deterministic ray/box probes
around the pawn, 16,558 contacts, 5,760 actor sweeps and 5,760 point checks.
The host loaded local cooked packages and ALC geometry. AMB1 revision
mismatches used the ordinary package fallback.

Six mutants each exited 1, covering triangle bases, leaf selection, secondary
radius and height, and Y/Z addressing. The unmutated collision suite then
passed 118/118 including removal, aliasing, tangency, zero length and nonfinite
inputs. Both the host default and explicit broadphase On produced identical files.
Targeted CTest Release passed 12/12. Strict Clang ASan+UBSan with leak
detection passed 6/12, including the collision group and movement fuzz.
Both runs skipped zero. Four walking and two weapon groups stopped in
instance.cpp read_words calling Reader::bytes with a null destination
(stream.h line 83). The baseline loader reproduced this in walking and
melee. With UBSan recovery all six completed with the same diagnostic.
The sanitizer gate remains red.

## Gain

Host SP01a, five ABBA blocks pinned to CPU 8. Use OUTPUT '-' for broadphase
on without hashing, ME_COUNT_HEAP and GNU ld wraps for malloc/calloc/realloc.
Medians of per-run p50/p95/p99 and calling-thread allocation calls including
ordinary new/new[] follow. Each run has 120 ticks and 15,360 extra BSP probes.

| Work, after builds finished | Before | After | Allocations per run |
| --- | ---: | ---: | ---: |
| Tick, µs | 388.92 / 754.52 / 1,238.65 | 388.54 / 728.25 / 996.94 | 14,975.5 → 14,955 |
| BSP probe, ns | 66 / 109 / 189 | 54 / 65 / 108 | 0 → 0 |

An earlier five blocks during compilation gave 989 / 11,194 / 12,522 →
767 / 11,583 / 12,487 µs per tick and 104 / 123 / 274 → 65 / 75 / 167 ns
per BSP probe. Tick p95 rose 3.3% under load. Whole-tick allocation counts
vary between runs. Neither timing series proves a whole-game speedup.

Vita hardware time remains unknown. Unicorn 2.1.4 Cortex-A9, VitaSDK GCC
15.2 -O3 -marm -mfpu=neon -mfloat-abi=hard -ffp-contract=off, totals over
the three chapters. Each row matched its original output on every input.

| ARM replay | Calls | Instructions before → after | Reads | Writes |
| --- | ---: | ---: | ---: | ---: |
| BSP trace | 1,728 | 1,253,370 → 607,126 | 317,849 → 131,207 | 108,864 → 105,408 |
| Cylinder clear | 11,333 | 623,793 → 568,130 | 214,046 → 197,986 | 48,180 → 32,120 |
| Support decision | 702 | 67,388 → 59,234 | 23,749 → 19,987 | 14,040 → 10,599 |

## Limits and reuse

All captured BSP traces missed the tree boxes. Compare the 96-byte result,
excluding three identical external memcpy calls per trace. Cylinder replay
uses the actual predicate in an isolated caller. The support branch uses
recorded getter results and compares the three-way decision. These counts
exclude an entire tick's remaining work. Reprofile before extending this
to weapon_contact. ARM32 adds two size_t fields per reserved level and one
per world in CPU storage, with no CDRAM change expected. GCC and Clang
-O2/-O3 scans of all four units found zero fused multiply-add/subtract
instructions and zero WaveOut symbols. Existing warnings including vm.h
required -Wno-error. No original executable or console comparison was run.
