---
title: Skin story characters from one 32-byte vertex
kind: perf
scope: engine
status: vita-measured
commits: [45cc5fec, 4ecee0d3]
files: [src/vita/skin_kernel.h, src/vita/skin_kernel.cpp, src/vita/alice_file.h, src/vita/alice_file.cpp, src/vita/me_skin.h, src/vita/me_sp01_vita.h, src/vita/me_sp01_vita.cpp, src/vita/me_characters.h, src/vita/me_characters.cpp, src/vita/me_main.cpp, tools/skin_kernel_proof.cpp, tools/me_route_draws.h, tests/unit/test_me_skin_perf.cpp]
games: [Mirror's Edge]
---
## Problem

With three guards in view, skinning took 25.6 ms per frame on the Vita (median, E3, 22 December, no switch) against 7.2 ms with none. It is the largest cost of the render thread in a fight.

## Cause

Each vertex was read from two arrays, 48 bytes of packed vertex and 4 bytes of bind normal, so it touched two or three cache lines. The blend always read four weights, and each vertex paid the test for a short normal, which is true about once in 9,000 vertices. A row also kept a CPU copy of its result, 24 bytes per vertex.

## Change

`SkinLine` holds everything the kernel reads in one aligned 32-byte cache line: position, bind normal, influence count, four bones, four weights, texture coordinates and the length of the run of rigid vertices that starts there. `alice_prepare_skin_lines` builds the lines at load and frees the bind normals.

The kernel has three paths. A run of four or more vertices on one bone is transformed four at a time. A single influence skips the blend. Two to four influences read only the weights they use. `SkinPalette` places both matrices of a bone in 128 bytes and proves once per pose that no bone shrinks a normal under the short limit, so rigid vertices skip that test.

No loop reads a value back from a vector register to the core, which would stop a Cortex-A9 until the vector unit is done. The first version read one flag per blended vertex. The loop now gathers those tests, reads them once at the end of a range of at most 256 vertices, and writes the range again in the rare case where a normal is near the short limit.

The CPU copy of a drawn row is gone. A row whose pose did not change is still not touched. If it needs another stream, it is skinned again from its saved bones.

`split_skin.flag` at the data root restores the old layout, kernel and copies. SP00 and Alice keep the old layout.

## Why it is safe

The new kernel does the same multiplications and additions in the same order, with the two roundings of `vmla` on the Cortex-A9. The full weight multiplies by exactly one. A bone translation of −0 becomes +0, which gives the result of the old addition to zero. `alice_prepare_skin_lines` refuses a mesh whose weights do not total 0 or 255.

Lines live in `AliceMesh` beside the vertices. They are built and freed at the same moments, when a session loads or ends.

## Proof

`skin_kernel_proof CHARACTERS_DIR POSES` runs both kernels on every palette that `me_auto_player` recorded on `flight.route` with `ME_SPLIT_SKIN=1 ME_ROUTE_POSES=FILE`, then on every clip of the folder at 30 poses a second, for the 38 cooked meshes of Flight.

| Build | Vertices compared | Different bytes |
| --- | --- | --- |
| x86-64, scalar path | 216,832,547 | 0 |
| ARMv7, both kernels built by the console compiler with the console flags, qemu Cortex-A9 | 216,832,547 | 0 |

21 meshes appear on the route. The clips cover the 17 others.

`flight.route` from Start to Plaza with both layouts (16,514 frames): the same 75,743 drawn rows with the same hash of every row, the same checkpoint table and the same log.

The table holds for both versions, before and after the read of the flag left the loop. In 1 pose out of 15, 0.4 % of the vertices were written twice. The compiled loops hold no `vmov` to a core register and no `vmrs`.

Three wrong ARMv7 kernels were all seen on one pose in 30: another weight order (3,134,145 vertices), no short normal test (780) and another rounding of the normal weights (21). Real data never has the −0 case, so `me_skin_lines_match_the_split_kernel` builds it, with runs of every length and alignment, blends that cancel and crushed bones.

## Gain

| Scene | Host | Vita |
| --- | --- | --- |
| 4-vertex rigid loop, llvm-mca Cortex-A9 | 32.8 cycles per vertex | not measured |
| Render thread, three guards, a third thread busy as in the game | not measured | 36.28 → 20.69 ms |
| of which skinning | not measured | 26.47 → 10.95 ms |
| Render thread, three guards, nothing else running | not measured | 28.09 → 18.96 ms |
| Render thread, two guards, nothing else running | not measured | 22.66 → 18.61 ms |
| Render thread, one guard, nothing else running | not measured | 18.20 → 18.22 ms |

Vita, 22 December 2026, 21:05, build c2bc2f55, clocks 444/222/222/166, no vertical sync: medians of the skinning bench of `me/gpu-skinning` (`tools/gpu_skin_bench.py`), kernels run there and back in one launch. The guards stand in the Office with a SCAR-L each. It is a fixed scene, not a played fight.

With one guard the frame gains nothing, because the thread then waits 7 ms for the GPU. With three it no longer waits on either side: the frame is near the 18.7 ms that the GPU needs. The review predicted −4 ms.

The bench held the first version of the kernel (45cc5fec). The second one (4ecee0d3), which gives the same bytes without the read of the flag, was not timed alone.

Heap peak per zone on `flight.route`, `ME_ROUTE_LIMIT=measure`, in MiB of the console estimate of `docs/FLIGHT_HEAP.md`. "Exchange" is the peak while the next zone loads.

| Zone | Play, old | Play, new | Exchange, old | Exchange, new |
| --- | --- | --- | --- | --- |
| E0 | 164.3 | 162.9 | 206.1 | 204.8 |
| E2 | 193.7 | 192.1 | 201.3 | 199.9 |
| E3 | 197.0 | 194.4 | 205.1 | 202.7 |
| E4 | 195.6 | 193.9 | 198.6 | 197.1 |
| E5 | 200.8 | 199.3 | 203.5 | 202.0 |
| E6 | 205.7 | 204.2 | 227.9 | 226.2 |
| E7 | 226.9 | 224.8 | 238.7 | 236.5 |
| E8 | 239.3 | 236.7 | none | none |

Video memory does not change: the output is still `AliceDrawVertex`, and `render.cpp` and `skin_ring.cpp` are untouched.

## Limits and reuse

Each mesh loses 20 bytes per vertex and each bone of a live row gains 28 bytes. The kernel file is built with `-fno-schedule-insns` on the console: with it, GCC 15 keeps the palette in registers (113 instead of 124 instructions in the four-vertex loop). Check the disassembly after a compiler change. On the console, the pictures of the two kernels differ by more than 8 of 255 on 111 pixels, all in the green counter that lies over the picture, top left ("12" against "2").
