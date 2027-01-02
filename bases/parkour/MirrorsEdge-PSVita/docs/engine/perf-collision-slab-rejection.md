---
title: Reject missed collision boxes before visiting their meshes
kind: perf
scope: engine
status: host-proven
commits: [9ca47fb812]
files: [src/core/collision.cpp, tests/collision_sweeps.cpp]
games: [Mirror's Edge]
---
## Problem
On the 600 measured ticks of the Tutorial jump and slide replay at `34b4f1e2`, the trace path spent
more time visiting instance candidates than checking triangles. Timers inside the original functions
gave these inclusive costs on the Windows host. Nested rows overlap and include instrumentation overhead.

| Scope | Calls/tick | µs/tick |
|---|---:|---:|
| LevelCollisionWorld::trace | 29.328 | 142.691 |
| CollisionGeometry::query_instanced | 62.638 | 57.767 |
| Instance visitor | 83.602 | 33.040 |
| Bounds test | 288.690 | 10.116 |
| trace_group_enabled | 51.858 | 6.463 |
| box_triangle_check | 7.978 | 1.149 |

## Cause
Every static candidate entered the mesh visitor before the bounds check. Expanding all three axes
also did work for axes that could never change a miss. Deep sweeps rebuilt temporary vectors to
decide whether the box could leave an enclosing convex hull.

## Change
Test each static candidate at the call site in both the instance tree and cached window. Clip each
axis in X, Y, Z order, expanding only the axes reached. Reuse per-thread vectors for the ordinal map,
unpaired edges, face indices and transformed faces in the callback-free part of a deep sweep.
Read packed vectors, matrices and index triples with `memcpy` and check array descriptor alignment
in debug builds.

## Why it is safe
Keep the same candidate order, window slots, mover poses, hit collector and tie rules. Relative
blocking bounds still subtract the origin before applying the extent. Other bounds apply the extent
first. Keep ordered comparisons, the original parallel threshold and the existing inverse.
Each search resets the live ranges and retains only indices and values. The visitor that calls out
to other code keeps a separate local hull, so a recursive trace cannot overwrite its state.

## Proof
Build the same `tests/collision_sweeps.cpp` twice, linking against each revision of `amr_core` with
the host target's defines, generated headers and compression libraries. Use the same compiler and
ABI. Run `collision_sweeps DATA SP01_STAGE OUTPUT` with the game data root and the prepared SP01a
zone directory containing `plain` and the cooked level directories. Compare both binary outputs.
Leave both world hash skip variables unset.

* The 120 playable ticks after the intro supplied 122,880 deterministic queries across three seeds,
  including rays, boxes, cylinders, stationary and multi-hit queries. There were 44,207 hits and
  623 queries with multiple contacts. Another 1,512 checks covered exact tangencies and adjacent
  floats, zero and inverted extents, signed zero, subnormals, aliased endpoints, infinities and NaNs.
* All 10,271,131 bytes matched in release and ASan + UBSan builds. The SHA-256 was
  `8509601d7f5905be688b414528dc14b2b0f7e679272fedaa9c2cbe183ab7d15e`.
  The witness writes hit fields individually, including raw time, location, normal, stable object
  identities, material data and ordered contacts.
* Separate gameplay runs recorded level traces and point checks, ray-blocking answers and the full
  world hash at every tick. Tutorial matched for 600 ticks and 17,597 contact records, with aggregate
  `795e461683e24210`. SP01a matched for 120 ticks and 2,953 records, with aggregate `da32fdc466b7aa85`.
* The hostile witness rejected a strict parallel boundary, a reversed near/far exchange and a wrong
  upper extent sign before the clean comparison passed. Retaining one stale transformed face also
  failed the SP01a witness with five extra hits despite an unchanged world hash.
* Regenerating collision data produced byte-identical ALC files for Tutorial (8) and SP01a
  zones 0 and 2 (21 and 6).
* Targeted Windows CTest runs with ASan + UBSan and `--no-skip` passed 102 case executions (100 distinct) in 42 groups,
  including collision, world, parkour and live replay. Local host adapters supplied POSIX test
  helpers. LeakSanitizer was unavailable on this host.

## Gain
Host timings use Clang 23.1.8 x64, `-O3 -ffp-contract=off -fno-fast-math`, one logical CPU and
five ABBA blocks. Pass `-` as OUTPUT to time only the 122,880 individual level queries in each run.
The table reports median per-run percentiles and throughput over ten runs per revision, with the
largest individual sample across all runs. Timings include clock overhead and scheduler interruptions.

| SP01a | p50 µs | p95 µs | p99 µs | Max µs | Queries/s |
|---|---:|---:|---:|---:|---:|
| Base | 1.80 | 9.05 | 24.50 | 3,712.8 | 317,379.5 |
| Changed | 1.70 | 8.40 | 23.15 | 2,550.1 | 338,290.5 |

Median throughput increased 6.59% in this workload. An earlier ABBA run during concurrent builds
gave 224,257 and 236,435 queries/s. Scheduling makes the maximum particularly noisy.

With caller storage reserved, repeating each query immediately reduced counted allocations from
8,384 to zero over 122,880 repeats. First calls went from 9,342 to 975. The probe wrapped new,
malloc, calloc, realloc, fopen and fclose with a positive control. File opens and closes were zero
on both passes. Storage can still grow when a new high-water mark is reached.

Vita Cortex-A9 latency remains unmeasured. These are static instruction counts for the full
`collision.cpp` object from ARMv7 disassembly, with NEON hard float and FP contraction disabled.

| Compiler | Base | Changed |
|---|---:|---:|
| GCC 15.2 O2 | 67,507 | 67,537 |
| GCC 15.2 O3 | 90,769 | 91,230 |
| Clang 23.1.8 O2 | 73,208 | 73,652 |
| Clang 23.1.8 O3 | 81,200 | 81,623 |

All four changed objects passed `-Wall -Wextra -Wcast-align -Werror`. The base required allowing
warnings for the comparison. Disassembly contained no VFMA, VFMS, VFNMA, VFNMS or WaveOut.
Host test executables were also checked for WaveOut imports.

## Limits and reuse
Apply the bounds check before entering a costly visitor only when it preserves traversal and
side-effect order. Keep the per-thread buffers away from callback paths. Their capacity contributes
to normal CPU memory until thread teardown. The code allocates no CDRAM and changes no GPU resources.
These measurements establish parity with the stated port revision on these inputs. Hardware frame
time, memory high-water marks and retail gameplay parity require separate measurements.
