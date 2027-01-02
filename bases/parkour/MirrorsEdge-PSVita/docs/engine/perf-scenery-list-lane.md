---
title: Build the scenery list on the second skinning lane
kind: perf
scope: engine
status: host-proven
commits: [f2800822]
files: [src/vita/me_sp01_vita.h, src/vita/me_sp01_vita.cpp, src/vita/scene_app.h, src/vita/scene_app.cpp, src/vita/me_main.cpp, tests/unit/test_scene_lod_stream.cpp]
games: [Mirror's Edge]
---
## Problem

After the skin, the render thread chose the visible scenery clusters alone: 6 to 10 ms per frame in E3 (median, 22 December, no switch).

## Cause

The skin worker is idle at that moment. It wakes for the skin, joins, then waits for the next frame.

## Change

`Sp01SkinBatch::run` takes one extra job. The worker runs it before its first chunk of vertices. If the worker has not started when the render thread has no chunk left, the render thread runs it. An atomic flag gives the job to one lane only. `scene_app` passes `Renderer::prepare_lod` as that job.

`serial_list.flag` at the data root restores the old order. SP00 keeps the old order: its skin does not use this batch.

## Why it is safe

`prepare_lod` reads the camera copy of the frame and writes only the list of the renderer. The skin reads and writes none of it. `run_auxiliary` joins the worker before it returns, also after an exception. The list is then uploaded by `draw_frame`, as before.

A mesh or a scenery that a zone change replaces cannot be read by the second lane. Meshes are loaded only by `Sp01VitaCharacters::load`, before a scene starts. `run_scene_app` leaves its loop, waits for the render owner, then returns. The render owner is declared after the renderer, so every other exit joins it first. The worker never works outside a frame of that owner.

The worker has a 64 KiB stack. The list walks a tree that halves the clusters at each level, down to eight, so its recursion stays short.

## Proof

- `lod_stream_on_a_skin_lane_matches_the_serial_order`: 128 cameras with one and two lanes, with no vertex, 64 and 20,000. Same clusters, draws, indices and skin bytes as the serial order, and one call per frame. One lane covers a worker that never comes.
- `lod_stream_failure_on_a_skin_lane_reaches_the_caller`: the skin is still complete, and the pool still works.
- `lod_stream_on_a_skin_lane_is_joined_before_a_zone_change`: 400 frames, the zone freed and replaced every five.
- ThreadSanitizer on the Mac: 0 warnings on these three, on `frame_pipeline`, `me_sp01_skin` and `me_skin_lines`. The same test without the wait gives 17 warnings.

## Gain

| Scene | Host | Vita |
| --- | --- | --- |
| E3, three guards | not measured | not measured |

The review predicts −3.5 ms on skin plus list. That is a model, not a measure.

## Limits and reuse

In the frame probe, `skin` now holds both jobs and `prepare` is close to zero. Compare `skin` plus `prepare`, which `tools/frame_probe.py` prints as `skin+list`. Give this job only work that shares nothing with the skin.
