---
title: Keep sampled scene depth and all light table versions in video memory
kind: perf
scope: engine
status: host-proven
commits: [647b5806afa38a430a415773d0eeede6e9cc7bea, 27d61bed524ffe5a5a22376217f9ca45da254bb8]
files: [src/vita/light_storage.h, src/vita/render.h, src/vita/render.cpp, src/vita/render_light.cpp, src/vita/render_cheap.cpp, src/vita/render_uber.cpp, src/vita/render_pipeline.cpp, src/vita/scene_app.cpp, tests/unit/test_gpu_scenes.cpp]
games: [Mirror's Edge]
---
## Problem
Cheap bloom and sun haze make the GPU store scene depth and sample tables that can share main memory with the tick.
The g25 device report gave +0.34 ms per tick and −1.52 points held on Avenue, +0.33 ms per tick in Office.
Those observations motivate the change. They do not establish its cause.

## Cause
**READ** at `75f361991`. The [cheap effects](perf-cheap-screen-effects.md) already put both colour targets and
the first version of each light table in CDRAM. The two spare versions of each, the mesh and both depth
buffers used `USER_RW_UNCACHE`. The 464 KiB estimate includes 80 KiB for the separate plain post table.
That table has no sampler in `grade_light_direct_f`.

**COMPUTED** for 960 × 544, visible mesh haze, bloom and `effects_cheap`, without Uber, distortion, hit, fog,
flash, speed, death or fade. Counts below are shader texture instructions and logical output pixels per
frame, assuming full coverage. A filtered sample is one instruction. Cache misses, tile compression, bus
transactions and driver-owned memory cannot be counted from these sources.

| Block in g27 | Pool and allocation in KiB | GPU work in this frame |
|---|---|---|
| `amr_scene` | CDRAM 2,048 | One scene output of 522,240 pixels. Glow reads 130,560 and grade reads 522,240 |
| `amr_display` | CDRAM 2,048 per buffer | Grade writes 522,240 to one back buffer before overlays |
| `amr_scene_depth` | User 2,040 | One forced packed S8D24 store, 522,240 samples. Haze and glow each sample depth 32,640 times |
| `amr_depth` | User 2,040 | Idle in serial post. Replaces scene depth every other frame in the pipeline |
| `amr_scene_stencil`, `amr_stencil` | User 2,040 each | Separate pointers supplied to GXM, no shader reads. S8D24 is packed. No independent stencil transfer assumed |
| `me_added_light` | CDRAM 512 | Three 127.5 KiB pictures, each written 32,640 times. Read counts for joined, gathered and haze are 522,240, 40,800 and 32,640. The 64 KiB full table and 256-byte black texture are idle |
| `me_cheap_light` | CDRAM 256 | Blur writes 8,160 pixels to 31.875 KiB. Join reads 32,640. Direct table slot 0 occupies 128 KiB |
| `me_glow_slots` | User 256 | Two further 128 KiB direct slots. Grade reads exactly **one** of the three versions 1,566,720 times, no GPU writes |
| `me_light_slots` | User 128 | Two further 64 KiB full slots. Idle on direct grade. A full grade instead selects one full slot for three reads per pixel |
| `me_haze_mesh` | User 20 | One indexed draw, 558 vertices of 24 bytes and 3,060 indices of two bytes. Vertex fetch count depends on reuse |
| `postLut` | User 116 | Three 38 KiB strides rounded together to 4 KiB pages. No reads on direct light grade. CPU updates on colour changes |
| `amr_ui` | User 124 | Glow, blur, join and grade each submit four quad vertices and six indices. Other UI work varies |
| `me_pipeline` when enabled | CDRAM 2,048 and 512 | Alternate colour and light pictures replace the primary ones on odd banks. Same per-frame work |

The shared command and shader allocations are unchanged. `amr_vdm`, `amr_vring`, `amr_fring` and
`amr_fusse` use 128, 2,048, 512 and 16 KiB of user memory. `amr_patch`, `amr_patch_v` and
`amr_patch_f` use 128, 64 and 128 KiB, with 16 KiB more on each end for reflections and 64 KiB more
on each end for Uber. Five draws consume these resources here. GXM determines their actual traffic.

Without visible haze, bloom still needs the far test in `glow_f`. It draws glow, root and grade.
Root still takes 40,800 reads. Grade reads its 120 × 68 output directly. With haze alone the two
draws are haze and grade. Haze writes picture 0. Invisible haze alone needs neither draw nor a light
depth store. Independent readers and `keep_depth` can still require depth. Ordinary post sets no
force-load. Distortion already stores opaque depth, loads it twice and disables the accumulation
store. Uber can use the existing sky mask if no reader requires depth and `depth_when_read` allows it.

## Change
`LightStorage` places the pictures, full slots, black texels, direct slots, blur and mesh in one
allocation. Each table uses the existing three-slot rotation. The mesh is absent without haze.
Blur storage and its target are absent without bloom. Bloom alone can omit picture 2 unless Uber
may borrow it. The optional second bank has its own lifetime and holds pictures only.

Use `USER_CDRAM_RW` first for the block, sampled scene depth and the alternating depth of streamed
pipeline rendering. On allocation or mapping failure, free any obtained UID and try mapped
`USER_RW_UNCACHE` with the same offsets and access flags. Log the actual pool and rounded size.
Neither flag requests any bytes when off. Fog and slow-time flash can independently request the
shared light pass. The plain post table, display, scene and stencil allocations have their own users.

## Why it is safe
No change to the shader programs, sampling positions, target resolution, depth policy or order of
draws. The GXM colour and texture descriptors switch together. The original slot guards remain.
Only the owner frees the packed memory. The two submission error paths drain the GPU in the same
cold function before throwing, separate from normal retirement.

## Proof
**MEASURED** on host. `gpu_scenes_light_storage_one_block_and_depth_budget` checks offsets, alignment
and sizes across 32 combinations. `gpu_scenes_light_storage_off_and_mapped_fallback` injects success
and failure for each pool, including both failing. `me_transfer_post_slots_guard_both_previous_bindings`
checks slot reuse. Run `tests/test_post_waits.py` with `ME_RENDER_OBJECTS` set to the Release ARM objects.

## Gain
Host tests verify the layout and fallback choices. Vita timing has not been measured.

**COMPUTED** with both effects and successful video allocations. The primary block contains
391,680 + 196,608 + 256 + 393,216 + 32,640 + 19,512 = **1,033,912 bytes**.
It takes 1,048,576 bytes in one kernel block, four 256 KiB units, up from three units.
Mapped fallback takes 1,036,288 bytes. Haze alone takes three video units and bloom alone four.
Each migrated depth replaces 2,088,960 bytes in user memory with 2,097,152 bytes in video memory.

| Change from g27 | Main memory released | Extra CDRAM | Extra 256 KiB units |
|---|---:|---:|---:|
| Light tables and mesh, including old padding | 413,696 B | 262,144 B | 1 |
| Total with one depth | 2,502,656 B | 2,359,296 B | 9 |
| Total with alternating depths | 4,591,616 B | 4,456,448 B | 17 |

## Limits and reuse
These are allocation deltas. There is no g28 device timing or pixel comparison here. Check the
reported pools and remaining CDRAM on each chapter, then compare frame probes and pixels on the
same Avenue and Office routes with the same pipeline settings. Record pass counts. A fallback or
a tighter texture budget can change performance.
