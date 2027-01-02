---
title: Keep the reflection file open and project both sky coordinates together
kind: perf
scope: engine
status: host-proven
commits: [276a8df50620274bfea81afecf87fbb5e0d72fc3]
files: [src/vita/mirror_file.h, src/vita/level_resident.cpp, src/vita/me_main.cpp, src/vita/render_reflections.cpp, src/vita/render.cpp, src/vita/render_second.cpp, src/vita/scene_draw_order.h, shaders/tex_reflection_f.cg, tests/unit/test_me_reflections.cpp, tests/unit/test_mepak_vfs.cpp, tests/render/surfaces.cpp, tests/render/test_surfaces.py]
games: [Mirror's Edge]
---
## Problem
With reflections enabled on g27, device loading went from 2.1 to 8.6 seconds in Flight and
3.8 to 16.8 seconds in chapter 2. The reported Office GPU median rose from 13.7 to 21.8 ms
over frames 4171–4471. These observations predate this change.

## Cause
The level worker reopened the sidecar through buffered stdio for every participating level.
A new file at the same path could supply frames for the preceding file's material tables.
The [six fragment programs](rule-reflection-from-the-material.md) all computed the octahedral
sum and difference separately. Stable sorting also requested scratch space during submission.

## Change
Vita keeps the baked mean by default. Use `reflections.flag` to load the reflection sidecar.
Add `reflections_strong.flag` to filter materials. The planar mirror is independent.

Keep the VFS entry that supplied the tables. Publish it for positional reads only after loading
the skies and checking the complete frame extent. Look up the directory's character array by
string view. The resident worker reads into the claimed vertex span with no shared seek cursor.
The render thread only binds the resident stream.

Compute the two UV lanes as `p.xx + p.yy * float2(1, -1)` before scaling and biasing.
Keep the reciprocal, sky square, mean subtraction and fitted response in float.
Reject reflection programs with discard so opaque surfaces remain eligible for
[hidden surface removal](perf-opaque-hidden-surface.md). Sort in place using the original
draw index and then the wearer to resolve ties in both views. Glass stays back to front.
For fixed-scene qualification without LOD, size the visibility mask and distance array
when uploading the scene. Each frame sorts only the prefix that passed the frustum test.

## Why it is safe
The VMR4 format and the source digest check are unchanged. Missing resources or a failed
read retain the base draw. The loader owns one VFS reference until reset. Packed readers
survive unmount and a loose override. Failed extent checks cannot expose a partial stream.

Multiplication by either sign is exact. Making the BC1 half sample explicit produced identical
GXP bytes to the vector projection with an implicit sample. The sample widens before squaring.
Office glass uses a material exponent of 3. The fifth power in the floor highlight is baked.
A test specialization for a fifth power used just as many instruction words as the dynamic
power. Over 1,048,577 host inputs from 0 to 1, direct multiplication for the fifth power
changed 535,242 float results, even though rounding that power alone to UNORM8 hid the differences.
Keep the material exponent and the original power operation.

## Proof
Run `amr_unit_tests me_mirror_`, `amr_unit_tests mepak_vfs_mirror` and
`amr_unit_tests level_resident` with the [private scene and pack inputs](rule-reflection-from-the-material.md).
Before the fix, replacing the file returned 42 instead of 127 and a truncated file still served
its first level after a failed load. The tests now cover both cases and an unmounted two-block pack.
The projection test compares 4,202,500 coordinate pairs bit for bit, including both diagonals.
`python3 -B tests/render/test_surfaces.py` checks sort order, heap calls and compiled budgets.

A local host probe used the five cameras in `tools/image_check/flight_office.tsv` and an E2
scene cooked with `--shared-textures --streamed --mirrors`. At 960 × 544, the host rasterizer
interpolated the reflected directions from the cooked frames and sampled the top BC1 level
bilinearly with clamped coordinates. Comparing the old projection and stable order against
the vector projection and in-place order changed **0 of 2,611,200 linear RGB pixels**.
The probe used static geometry and the host lighting model. It did not execute GPU microcode.

Sorting opaque draws by increasing centroid distance instead reduced the number of reflective
fragments passing an immediate depth test from 4,341,272 to 3,231,191. After resolving hidden
surfaces the number shaded, including glass, stayed at 3,334,278. Five pixels changed.
Keep the state sort and the existing less-or-equal depth test with depth writes enabled.

## Gain
Host, warm Mac filesystem, 14 levels of a single-zone pack, 5,306,424 frame bytes in reverse
directory order. Reuse an output buffer and supply names as C strings. Timings are the median
of seven alternating runs, each the median of 51 groups of ten sweeps, divided by ten.
Count stdio read callbacks and positional reads separately from timing.

| Per sweep | g28 | This change |
|---|---:|---:|
| Time in microseconds | 413.92 | 214.26 |
| File opens / closes | 14 / 14 | 0 / 0 |
| Read calls | 28 | 14 |
| C++ heap allocations | 2 | 0 |

Two host sorts of 8,192 entries each went from two temporary allocations to zero.
The host test also checks that changing from an empty frustum to a populated one
does not allocate when ranking the qualification draws.
The offline firmware compiler under Vita3K rebuilt 183 programs. Only six fragments changed.
Combined primary and secondary instruction words from `tools/gxp_cost.py` follow.

| Lighting | Sampled alpha | Fresnel alpha | Texture reads |
|---|---:|---:|---:|
| Linear atlas | 33 → 32 | 45 → 44 | 3 |
| sRGB atlas | 42 → 41 | 53 → 52 | 3 |
| Vertex light | 40 → 39 | 51 → 50 | 2 |

Each variant saves one instruction word. The dependent sky read remains. The effect on
Vita GPU time and loading times is unmeasured for this build.

## Limits and reuse
The I/O counts exclude opening the tables and the separate level pack. The allocation counts
cover frame lookup and sorting populated lists. They do not cover the whole renderer.
Before considering a change to the default, compare Vita runs with and without `reflections.flag`.
Measure Office GPU time over frames 4171–4471 and repeat the Flight and chapter 2 loading runs.
