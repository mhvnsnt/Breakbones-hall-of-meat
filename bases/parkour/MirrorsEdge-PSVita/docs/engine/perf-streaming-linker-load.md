---
title: Build streamed package paths in place and reserve their index entries
kind: perf
scope: engine
status: host-proven
commits: [9ca47fb812]
files: [src/core/linker.cpp, src/core/linker.h, src/core/package.cpp, src/core/package_path.h, src/core/streaming.cpp, src/core/stream.h]
games: [Mirror's Edge]
---
## Problem
Linking Edge_Pt1_Art after the six script packages made 41,268 C++ allocations, including 26,606 in export path construction.

## Cause
Each numbered name built its own string. Each parent rebuilt the import path.
The first insertion after compaction doubled the live entry array. A private linker grew from empty.

## Change
Append views and decimal suffixes directly, retaining the original ASCII fold.
Reserve entries only when the live array is full and has no reusable holes. Size
the private arrays for a root, exports and possible synthetic imports. Empty arrays
still check the loaded prefix but never call memcpy with a null destination.

## Why it is safe
The import walk keeps the 64-hop cap, drops only empty leaves and preserves
empty parents. The high bit alone means suffix 2147483647. The object walk
still suppresses leading separators. The hash, insertion order, duplicate lists,
free IDs and file layout are unchanged.

## Proof
Compare 34b4f1e2 with 48bb48345 using [the Linux harness](../../tests/bench/streaming_linker/load.cpp).
Across B_Vista, Cranes_Puzz_Art, Edge_Pt1_Art and Mall_HW_Art, 50,539,336 bytes
of canonical name, table, path, object and binding records matched. Flight and
Jacknife zone 0 [actor and level records](../../tests/bench/streaming_linker/world.cpp)
matched at SHA-256 `5cd86126f3d814fa03296a875bd81a2610b4cb02e3cdac0e89f36b75eb087969`.
The package test rejects five mutations covering the depth cap, both suffix rules,
empty leaves and the separator. SP00 also exercises a zero-length array under UBSan.

## Gain
Host Linux x86-64, GCC 13 -O3, 50 [ABBA](../../tests/bench/streaming_linker/abba.py)
blocks per file, one fresh process per sample after warmup. Timed from stream
open through link_package, excluding script startup, snapshots and asset probes.
Peak and live bytes count incremental ordinary C++ allocations, excluding malloc,
alignment overhead and the script graph. The PC ran concurrent builds.

| UPK | p50 ms | p95 ms | p99 ms | Calls | Peak bytes | Live bytes, both |
|---|---:|---:|---:|---:|---:|---:|
| B_Vista | 4.567 → 4.263 | 13.101 → 13.433 | 15.891 → 14.911 | 4946 → 2406 | 4379771 → 2458379 | 459995 |
| Cranes_Puzz_Art | 6.524 → 6.412 | 8.559 → 9.345 | 13.729 → 12.230 | 19777 → 7481 | 5282809 → 3433465 | 1363033 |
| Edge_Pt1_Art | 14.635 → 12.775 | 22.180 → 19.227 | 25.027 → 21.235 | 46323 → 18460 | 7538253 → 5872533 | 3618477 |
| Mall_HW_Art | 13.260 → 11.856 | 22.314 → 20.940 | 27.563 → 24.991 | 43050 → 17213 | 7198715 → 5508515 | 3278939 |

The p95 rose on B_Vista and Cranes. Vita elapsed time and USER memory remain
unmeasured. No CDRAM allocation changed.

[ARM replay](../../tests/bench/streaming_linker/replay.cpp), VitaSDK GCC 15.2 -O3 hard float,
Unicorn 2.1.4 Cortex-A9. The loop spells every import and export and inserts export
keys into an empty index. Setup runs outside the counters. Both builds use the
same RAM allocator, SDK string template compiled in ARM mode and portable memory
operations in place of firmware. Every emitted path must match the host bytes.

| UPK | Instructions | Reads | Writes | Allocations |
|---|---:|---:|---:|---:|
| B_Vista | 2940455 → 2475596 | 663987 → 556231 | 362261 → 275488 | 2625 → 74 |
| Cranes_Puzz_Art | 11685894 → 9524585 | 2576420 → 2068092 | 1424477 → 995833 | 12878 → 571 |
| Edge_Pt1_Art | 29911977 → 24665763 | 6599100 → 5388770 | 3618970 → 2582536 | 28677 → 802 |
| Mall_HW_Art | 27247922 → 22375198 | 6026186 → 4899177 | 3331639 → 2367067 | 26683 → 834 |

## Limits and reuse
The replay excludes file IO, private publication, meshes, texture decoding and
firmware timing. The world records cover actor order, identity, transforms,
visibility and streaming flags. They do not measure rendered images.
Keep the corpus and generated records outside the repository.


To repeat the targeted host suite, build amr_core at each revision. Configure
[the standalone tests](../../tests/bench/streaming_linker/CMakeLists.txt) with
`-Dcore_build=<absolute build> -Dcorpus=<scratch>` and the matching compiler
and sanitizer flags. Place the UPKs in data/ and Core, Engine, GameFramework,
Ts, Tp and TdGame in scripts/ under scratch. Run CTest with ME_SP00_DATA,
ME_SP01_DATA, ME_CAMPAIGN_PLAIN and ME_STORY_TABLE (including the SP08 assets).
Compare the .bin files with cmp. From scratch, run abba.py with the two load_upk
executables. Put the baseline .bin files in data/ and run
[arm.sh](../../tests/bench/streaming_linker/arm.sh) with both source roots,
the VitaSDK bin directory on PATH, pyelftools and Unicorn 2.1.4.
