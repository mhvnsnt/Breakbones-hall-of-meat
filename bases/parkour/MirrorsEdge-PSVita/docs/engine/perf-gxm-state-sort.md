---
title: Sort opaque draws by GPU state and skip repeated binds
kind: perf
scope: engine
status: host-proven
commits: [48a60052]
files: [src/vita/render.cpp, src/vita/render.h, src/vita/render_second.cpp, src/vita/scene_draw_order.h]
games: [Mirror's Edge]
---
## Problem
A large scene has thousands of draws, 4,310 in one zone of Mirror's Edge, and each one set its programs, textures and
uniforms again.

## Cause
The cooked scene is in actor order, so two neighbours rarely share a material.

## Change
Visible draws are put in three lists. Opaque and masked draws get a 64-bit key: masked, vertex lit, two-sided, sRGB,
special tint, other flags, light map, texture. They are sorted by key, and a bind equal to the current one is skipped.
Blended draws are sorted by distance, far to near.

Reserve room for each list at scene upload and after publishing the streamed level draws.
Allow for several wearers per binding and material changes between buckets. Keep the qualification
mask and distance list with the renderer. The HSR path selects its program before building the
table of legacy programs.

## Why it is safe
Both view classifiers append in increasing draw index and, within a draw, increasing mover index.
Filtering only removes entries. Comparing these two indices on a tie therefore reproduces the old
stable ordering with an in-place sort. This also preserves coplanar draws, equal blend distances
and decals at positive infinity. Keep the traversal invariant if the classifier changes.
The cache of the current state is reset at each scene start and after any pass that binds by itself.

## Proof
The two `me_scene_order_matches` tests compare every entry with a stable sort. The
[host probe](../../reports/g30-gpu-gxm-strset/README.md) compares ordered program, texture,
uniform, stream, state and draw commands from 360 primary scene views. A separate
`--pixels` run feeds these draw lists to the host software rasterizer in submission order.
Both checks exclude other passes. The ARM object test in `tests/test_post_waits.py`
checks direct allocator and file-open calls in `draw_frame`.

## Gain
| Scene | Host | Vita |
|---|---|---|
| Four primary scene samples | No C++ allocation observed during the measured submissions | not measured |

## Limits and reuse
Generic. On this GPU, sorting opaque draws from front to back has no use: hidden surfaces are removed by the hardware
([entry](perf-opaque-hidden-surface.md)).
