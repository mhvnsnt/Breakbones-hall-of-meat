---
title: Reuse the particle table index for the interpolation fraction
kind: perf
scope: engine
status: host-proven
commits: [9ca47fb812]
files: [src/core/particle_program.cpp, src/core/particle_program.h, tests/unit/test_particle_visual.cpp, tests/unit/test_particle_look.cpp]
games: [Mirror's Edge]
---
## Problem
In 60 steps at 30 Hz for each of 1,000 retail particle systems, the picture simulation evaluated 2,719,423 tables. Of those, 2,338,194 used simple interpolation.

## Cause
`Distribution::value` converted the scaled time to an unsigned index, computed two wide offsets and called `floorf` on ARM to recover the same integer part.

## Change
Below 2²⁴, convert the index back to float and subtract it from the scaled time. Use 32-bit offsets and clamp each independently. Keep the wide calculation for larger inputs and unordered comparisons.

## Why it is safe
After the lower clamp the conversion truncates toward zero, which equals floor. Every such index is exact in binary32. The second offset is at most 2 + 255 × 2²⁴, below 2³². Both signed zeros give a positive zero fraction. The draws, axis locks and order of floating-point interpolation stay in place. No layout, file or CDRAM change.

## Proof
Windows [BENCH-ONLY], base `34b4f1e2`. Expand the five package prefixes below, load the retail looks and shapes, and use the eight script packages from `test_particle_read.cpp`. For each prefix separately, load levels in name order, walk linked ParticleSystems from those packages and activate each decoded visual program alone (component 1, origin X = 400, default view). Compare every tick's stats, live samples without padding and all vertices. All 630,566,232 bytes matched, including 704,764 live particle observations and 27,202,204 vertices.

Record every 47th table call starting with the first per prefix, including the table, parameters, time and incoming seed. Replay these inputs through the uninstrumented evaluator and store XYZ plus outgoing seed. All 57,863 records matched on Windows and ARM, SHA-256 `7f4bbf3e3bd8cd95d973fb5d175059c3e4181a44feb6dc8e8d872ae4a618a48d` in alphabetical prefix order.

The two `particle_table_` tests cover wide strides, rounding boundaries, zero and infinite durations, empty and duplicate curves, a capped burst, kill and respawn. Five separate mutations to the header offset, neighbour, fraction, saturation and random draw each failed with exit 1. Both tests then passed. Another 10,836 adversarial replays matched before and after on each architecture. Only NaN encodings differed across architectures. Unicorn counting hooks changed three hostile results identically on both revisions. Unhooked runs confirmed parity, and hooks changed no retail result.

All 95 individual cases passed with `--no-skip` in a dedicated CTest project in Release and ASan+UBSan. Repeat them together in one process. Inputs include nine recorded PC tapes and the Alice W1 packages, APT1 images and fight manifest (68 deterministic templates). Use native LLVM-MinGW, `-fno-strict-aliasing` for the visual simulator, and LF for the temporary look list.

## Gain
Unicorn 2.1.4 Cortex-A9, VitaSDK GCC 15.2 Thumb `-O3 -mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard -ffp-contract=off -fno-fast-math`. Dynamic counts include the same replay loop. Reads and writes count memory events. Allocation entry points trap outside the mapping and were never reached.

| Prefix | Calls | Instructions before → after | Reads | Writes |
|---|---:|---:|---:|---:|
| Tutorial | 1,087 | 168,114 → 128,545 | 40,935 → 33,706 | 29,826 → 24,391 |
| Edge | 7,416 | 1,154,230 → 882,884 | 280,263 → 231,232 | 203,986 → 166,906 |
| Escape | 23,605 | 3,667,785 → 2,805,736 | 891,378 → 734,951 | 648,710 → 530,685 |
| Cranes | 9,105 | 1,415,468 → 1,082,118 | 343,687 → 283,466 | 250,224 → 204,699 |
| Mall | 16,650 | 2,587,385 → 1,978,932 | 628,516 → 518,320 | 457,528 → 374,278 |
| Total | 57,863 | 8,992,982 → 6,878,215 | 2,184,779 → 1,801,675 | 1,590,274 → 1,300,959 |

Host Clang 23.1.8 `-O3`, one logical CPU, eight ABBA rounds, 384 samples per build. Each sample averages eight replays after four warm-up samples per process. Wall time in ms per replay under concurrent load, p50 12.145 → 10.884, p95 27.791 → 20.927, p99 34.991 → 31.979. Zero C++ allocations in either replay. GCC 15.2 and Clang ARMv7 at O2 and O3 had no fused multiply-add or WaveOut references.

## Limits and reuse
Vita frame time remains unmeasured. The standalone systems exercise retail data under a fixed schedule. The full host simulation still made 209,732 allocations in advance and 8,421 in build on both revisions. The saving is confined to lookup arithmetic. A discarded variant unrolled simple vector interpolation. It changed one NaN payload on Windows and its host p99 rose from 22.503 to 23.776 ms under load.
