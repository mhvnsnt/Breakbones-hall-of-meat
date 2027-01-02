---
title: Reuse material state across adjacent main-view draws
kind: perf
scope: engine
status: host-proven
commits: [9ca47fb812]
files: [src/vita/render.cpp, tests/render/main_trace.cpp, tests/render/main_trace.py]
games: [Mirror's Edge]
---
## Problem
Opaque and masked draws repeat the same material work even when their GXM bindings stay unchanged.

## Cause
At the first cooked view, classification, sorting and submission averaged 6.2, 4.6 and 14.0 µs on Heat and 14.3, 10.3 and 37.0 µs on Mall. The program and sampler caches still left tint, emission, program selection and mover matrices in the inner loop.

## Change
Walk adjacent draws of one material in the existing order. Keep the stream, lightmap, mirror visit and draw per entry. Reuse an uploaded vertex block only for consecutive copies of the same mover in that run.

## Why it is safe
A key can describe several materials. Compare the material index and check each entry for lamps and reflections. Leave motion, screen fades, depth emission and exceptional floating-point values on the original path. Static geometry breaks mover reuse. Failed reservations or uniform writes cannot start it. Classification, sorting, blended draws, shaders and LOD selection are unchanged.

## Proof
Build amr_unit_tests on macOS with Ninja and VitaSDK headers. Run
`python3 tests/render/main_trace.py build HEAT.vsc MALL.vsc --route HEAT.cams 4 --route MALL.cams 6`.
Use `--sanitize --check-only` with a matching ASan/UBSan build. Without scenes the test runs the hostile cases alone.

The host compares 34b4f1e2 with the checkout. All three lists, mirror rows, programs including blend, streams, indices, counts, samplers, raster state and uniform bytes matched at every draw. Each route uses 900 recorded camera poses and the production LOD stream. Whole scenes also exercise legacy shaders, shared sampler units and synthetic lamps. Hostile inputs include equal keys, glass decals, changing lightmaps, failed binds and failed uploads.

## Gain
Host process CPU time per replay in µs, median of 24 legs per version. Each of 12 ABBA rounds runs 12 repetitions per leg, over 75 consecutive poses on routes or a fixed full list. Counts include draws, reservations and setters, once per pose or full list. Timing excludes LOD selection and tracing.

| Workload | Draws compared | GXM calls before → after | CPU before → after (µs) |
| --- | ---: | ---: | ---: |
| Heat E4 route | 170,498 | 688,363 → 684,763 | 17.802 → 16.774 |
| Mall E6 route | 457,815 | 2,394,477 → 2,384,765 | 55.630 → 52.638 |
| Heat full | 4,483 | 10,266 → 10,262 | 475.250 → 372.708 |
| Mall full | 6,422 | 18,422 → 17,751 | 783.958 → 648.292 |

Vita timing is unmeasured. Both routes improved in 12 of 12 host rounds. No new CDRAM storage or heap allocation. A separate counter saw zero calls to operator new or new[] during either replay after preparation.

## Limits and reuse
GXM sinks use program tokens and shared geometry. Movers have fixed transforms. External passes, actual mirror targets and gameplay lighting are outside the timing. These measurements cover the world submission path, without GPU execution or whole-frame timing.

ARMv7 Thumb-2, Cortex-A9, hard float, -O3, FP contraction off. Static sizes and instruction counts below are for the named symbols in render.o. Both compilers produce larger draw_frame bodies. Neither object contains fused multiply-add instructions or WaveOut references.

| Compiler | draw_frame bytes | Instructions | set_vertex_matrix bytes | Instructions |
| --- | ---: | ---: | ---: | ---: |
| VitaSDK GCC 15.2 | 27,700 → 30,004 | 9,120 → 9,903 | 134 → 156 | 52 → 60 |
| Apple Clang 21 | 17,232 → 17,972 | 5,936 → 6,232 | 134 → 128 | 53 → 51 |
