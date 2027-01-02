---
title: Reuse GXM bindings within a secondary view
kind: perf
scope: engine
status: host-proven
commits: [9ca47fb812]
files: [src/vita/render_second.cpp]
games: [Mirror's Edge]
---
## Problem
Secondary views repeatedly submitted identical culling, textures and vertex constants.

## Cause
Only mirrors remembered program bindings. Even adjacent static draws with the same vertex program uploaded the entire projection.

## Change
Keep the last programs, cull mode, diffuse and lightmap bindings on the stack. Reuse a static vertex block only with the same program and bitwise identical emission. Keep fragment constants and vertex streams per draw.

## Why it is safe
Each target starts empty after its clear. Reset at every material pass, people, haze and added light. A mover, decal, vertex program change or failed reservation prevents static reuse. A failed texture bind leaves the slot unknown. Aliased units track the last write. No sorting, geometry, shader, depth or blending changes.

## Proof
Run `python3 tests/render/second_trace.py build HEAT.vsc MALL.vsc` after building amr_unit_tests on macOS with Homebrew libraries. Use a sanitized build and `--sanitize` for the second run. Each scene needs its .views and VTX1 textures.

The test compiles both submission loops from Git base 34b4f1e2 and the checkout. It compares draw arguments, streams, shader and blend identities, two samplers, uniform bytes, cull, depth writes and target per draw. Heat E4 and Mall E6 matched on 8,972 and 12,852 events including six simulated people draws each. A second replay exercises legacy shaders and a shared sampler. Removing pass invalidation, freezing texture or cull state, reversing transparent order and marking a new program's matrix valid each broke the comparison.

## Gain
Host measurements use median Mac process CPU time per pair of targets, 12 ABBA rounds of 12 replays per leg. Calls count program, cull, stream, texture, depth-write and uniform setters in the sink.

| Scene | Calls before | Calls after | Before (µs) | After (µs) |
| --- | ---: | ---: | ---: | ---: |
| Heat E4 | 77,369 | 34,244 | 450.8 | 404.8 |
| Mall E6 | 108,755 | 49,818 | 707.5 | 599.1 |

Vita timing is unmeasured.

## Limits and reuse
This stress replay submits the whole cooked draw list twice with the first camera pose at two aspect ratios. Movers use a fixed translation. Programs, external passes and GXM are simulated. The result covers the secondary submission loop only. It cannot establish full-frame parity, hardware time or how often either target is active. The GCC 15.2 ARM submission lambda grows from 1,944 to 2,230 bytes. No new heap or CDRAM storage.
