---
title: Retire streamed GPU submissions by bank
kind: perf
scope: engine
status: proposed
commits: []
files: [src/vita/gpu_pipeline.h, src/vita/render_pipeline.cpp, src/vita/render.cpp, src/vita/render.h, src/vita/scene_app.cpp, src/vita/skin_ring.cpp, src/vita/render_second.cpp, src/vita/render_mirror.cpp, src/vita/me_hud_gxm.cpp, src/vita/me_ui_gxm.cpp, src/vita/particle_render.cpp, src/vita/post_lut.h, src/vita/scene_lod_stream.cpp, src/vita/scene_lod_stream.h, tests/unit/test_gpu_pipeline.cpp]
games: [Mirror's Edge]
---
## Problem
The render owner already overlaps skinning and LOD selection with the preceding picture. A full
context wait before publishing indices prevents the next submission from overlapping the remaining
fragment work. The frame probe's wait column also includes work on the CPU.

## Cause
Indices, HUD and menu vertices, secondary views and post surfaces each have a single writable copy.
The camera reads back the last scene and light. The timing observer also waits for its last submission
before starting another measurement.

## Change
`gpu_pipeline.flag` requests two banks for streamed play at native resolution with 16-bit LOD and LUT
grading. Queue retirement, the scene profiler and incompatible configurations keep the original path.
An allocation failure during surface setup releases the partial banks. Check the activation line in the log.
The flag is absent by default.

For submission N+1, the owner waits for the fragment notification of N−1 before starting skin jobs.
The two final vertex/fragment pairs occupy words 2–5 of the GXM notification region. Per-scene profiling
is mutually exclusive and the single-frame timing observer stays idle. Only a successful final EndScene
publishes a serial. Failed waits or untracked submissions use a full drain.

The previous draw list marks index pages of 256 bytes. A dirty range that could overlap N waits for N's
final vertex notification before publishing. Staging overflow takes the same wait before the first direct
write. Unchanged bytes stay in one index arena. The NPC cache follows the selected skin bank. A cached
HUD and a half-rate mirror switch banks on writes, preserving their last picture across skipped updates.
The display's unused depth pair serves as alternate depth only in the full-size post path.

The camera samples N−1 before overwriting that bank. It uses the original gain, tint, light dimensions
and fog mode. There is one extra frame of exposure latency. The first two submissions use neutral samples.

## Why it is safe
A full context drain precedes destructive level updates, including cancellation and reuse of hidden chunks.
The existing restore, cast reset, atlas release, film teardown, menu and shutdown barriers remain.
A screen film waits before handing the former front to its worker. Particle eviction excludes unretired
readers. Hits, half-resolution smoke and distortion still wait for the preceding reader when needed.
The display queue retains its own sync objects. A fragment notification does not release a scanout buffer.
After early snapshot release, a failed display submission drains GXM and throws. Presentation collection
waits for the next synchronized point because the game thread can already update the zone timing queue.

## Proof
The six `gpu_pipeline_` host cases exercise bank reuse, repeated table bindings, exposure metadata, legacy
gain and LUT parity, eviction, and dirty index ranges including overflow. A separate 512-picture host
comparison against 065ca7db0 produced identical gain, vertex gain and LUT bytes with the pipeline off.
The LOD, HUD, menu, level-residency, secondary view, skin and post-process groups ran alongside them.
Matching zone digests and the two comparisons against the original level chunks still need a full cook.

## Gain
Host tests check ownership and numerical output. They cannot predict GPU throughput.
Vita qualification requires paired passes with the same route, graphics settings and clock rates. Compare
the logged count, total and maximum microseconds for context finish, notification wait, LOD copies,
HUD/menu flush and display queue submission. Check free memory before the pools open and after publication.

## Limits and reuse
With the flag absent no second GPU allocation is requested. At 960×544 with bloom, cheap effects and
a streamed 272-line mirror, additional mapped memory is 2,048 KiB of scene colour, 512 KiB of packed light
and 512 KiB of mirror colour in CDRAM. Main memory gains 2,128 KiB for HUD, 540 KiB of mirror depth and
384 KiB of mirror indices, plus 120 KiB while the menu is open. The small view costs another 104 KiB.
The optional trail adds one 4 KiB-rounded mask. A 368-line mirror adds 420 KiB main and 512 KiB CDRAM
over the 272-line case. Separate fog or charged images can increase the light block. The CPU page mask
needs four bytes per started 8,192 index bytes. A 7,114,276-byte index pool needs 3,476 bytes, in
addition to the 716-byte pipeline object in the ARM build. The log reports both sizes separately.
Pool spill, allocator overhead and driver stalls depend on the scene and must be checked on hardware.
Exercise cancellation, Continue, menus, films and chapter changes before enabling this in a release.
