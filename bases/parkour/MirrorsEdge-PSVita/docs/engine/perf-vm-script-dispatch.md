---
title: Release VM locals and dispatch input predicates with smaller ARM frames
kind: perf
scope: engine
status: host-proven
commits: [9ca47fb812]
files: [src/core/props.cpp, src/core/props.h, src/core/vm.h, src/core/vm_fastpath.cpp, tests/bench/vm_script.cpp, tests/bench/vm_script_arm.py]
games: [Mirror's Edge]
---
## Problem
Destroying script locals saved registers for a recursive walk even for empty arrays and scalars. Three verified input queries also paid for larger script bodies.

## Cause
[DIAG] On 180 playable SP01 Edge ticks, the base executed 517,574 steps, 28,316 calls and 83,756 natives. The profile counted 35,975 decoded JumpIfNot dispatches, 20,888 native finishes, 5,507 array and 1,889 string destructions. The button, move and look predicates ran 540, 180 and 180 times. GCC Thumb-2 saved nine registers on entry to the shared body.

## Change
Keep recursive destruction out of the scalar path. Skip the element walk for non-owning types and clear a single descriptor once. Check alignment in debug builds. Split the three input predicates from larger bodies, reducing the entry save to two registers.

## Why it is safe
The linker still supplies the stride and ownership flags. A live array of owning elements still reads its length and storage each iteration. Fixed arrays and padded descriptors retain full clearing. Predicate fingerprints and eligibility, result, last property, optional flag, instruction pointer and 64-bit counts are unchanged.

## Proof
[BENCH-ONLY] Base `34b4f1e2`. Link [the bench](../../tests/bench/vm_script.cpp) with Release amr_core. Set ME_SP01_DATA and ME_SP01_STAGE, pass `-nosound`. Use `ME_VM_TRACE` and `ME_VM_TRACE_WORLD=5000` in a separate run. All 39,106 call records including seven world samples matched byte for byte (SHA-256 `2fa04343d186b45d9cd876d6ce76f1df036caf68407a09a2691f4af6aac192ba`).

Run `python tests/bench/vm_script_arm.py prepare <private-dir>`. Link the three generated sources against the base host library and write stdout to a private UTF-8 trace. Compile the two uninstrumented translation units at both revisions with `-std=c++17 -D__vita__ -DME_VITA -DNDEBUG -Isrc -Isrc/core -mcpu=cortex-a9 -mthumb -mfpu=neon -mfloat-abi=hard -ffp-contract=off -fno-fast-math -ffunction-sections -fdata-sections`. Run `compare <sdk> <trace> --before <vm_fastpath.o> <props.o> --after <vm_fastpath.o> <props.o>` with the [same script](../../tests/bench/vm_script_arm.py), Unicorn 2.1.4 and pyelftools.

All 643 distinct cases matched including guard bytes and non-null frees. No per-case increase on any metric. No fused instructions or WaveOut references in the eight candidate objects. Release and ASan+UBSan each passed five focused CTests with --no-skip (114 grouped cases). Five mutants failed before the clean reruns (capacity, fixed dimension, comparison, instruction pointer, owner). The native state test now uses the interned spelling for the log and exact Name identity for the state.

## Gain
[BENCH-ONLY] Dynamic instructions and memory access events on emulated Cortex-A9, weighted by the 11,279 captured occurrences.

| Compiler | Instructions | Reads | Writes |
|---|---:|---:|---:|
| VitaSDK GCC 15.2 -O3 | 864941 -> 439408 | 227219 -> 77781 | 210751 -> 48849 |
| VitaSDK GCC 15.2 -O2 | 836374 -> 455623 | 229153 -> 108736 | 189670 -> 79804 |
| Clang 20.1.3 -O2 and -O3 | 1041447 -> 445268 | 307878 -> 94918 | 271287 -> 73292 |

Host ABBA (Clang 23.1.8 Release, Windows, 180 playable ticks per process, trace off). The tick thread made 9,020 heap calls per run on both sides with `-DVM_WRAP_HEAP -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc`. The first three ticks share 1,863 calls with variable distribution. Counts matched per tick thereafter. Gameplay SHA-256 `c1db009be1b4927b8f5fed6cef967fcd7c6bdbdedb6b9fb5e0d228fa5989798a` covers steps, calls, native calls and pawn position/velocity bits (last nine columns, single spaces, LF).

| Host wall time (ms) | p50 | p95 | p99 |
|---|---:|---:|---:|
| Same compile and link order, 2 ABBA | 2.222 -> 2.445 | 8.224 -> 9.267 | 16.866 -> 14.403 |
| Initial, 3 ABBA | 1.477 -> 2.008 | 4.057 -> 6.589 | 9.664 -> 17.647 |
| Fixed CPU, 1 ABBA | 1.557 -> 1.623 | 6.183 -> 11.382 | 11.782 -> 19.228 |

Host timings varied under load (100% CPU observed). The initial and fixed-CPU comparisons linked the base from the archive and supplied the two candidate objects separately. The fixed-CPU thread recorded 5.487 -> 5.815 million cycles at p50. No host speedup established.

Vita timing unmeasured. No CDRAM allocation or layout change.

## Limits and reuse
ARM replay covers 900 verified predicates and 10,379 destruction calls. It rebases pointer widths, observes free at the allocator boundary and leaves owning structs and populated arrays of structs to the host suite. LeakSanitizer is unavailable for this Windows target. The Windows host uses real v536 packages with the normal cache-miss path. This measures a CPU change against the base port on one route. It gives no retail EXE, visual or console verdict.
