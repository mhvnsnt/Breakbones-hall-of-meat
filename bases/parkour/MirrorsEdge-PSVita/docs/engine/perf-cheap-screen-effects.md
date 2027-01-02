---
title: Glare, sun haze, hits, taser and speed blur have a cheap way
kind: perf
scope: engine
status: host-proven
commits: [d859a245, 6d5ac4a8, e24df15e, ddbf570a]
files: [src/vita/render_cheap.cpp, src/vita/render_cheap_grade.cpp, src/vita/added_light.h, src/vita/speed_mesh.h, tools/me_path_view.cpp, src/vita/post_lut.h, src/vita/post_slots.h, src/vita/render.cpp, src/vita/render_light.cpp, src/vita/scene_lod_stream.cpp, src/vita/level_resident.cpp, src/vita/scene_app.cpp, tools/me_light_cpu.cpp]
games: [Mirror's Edge]
---
## Problem
These effects compete for frame time. Mirror's Edge enables [sun haze](rule-added-light-haze.md) by default.

## Cause
They do their work once per pixel of the display or of a picture of 240x136, and the last pass scales the colour again.

## Change
Each effect that is on is drawn in a cheaper way, by default since g31 HD. `effects_cheap_off.flag` brings the full way back. The flags of the effects stay as they are.

- **Haze:** a mesh over the screen carries the slow terms; the pixel only reads the depth and mixes.
- **Glare:** gathered into a picture of 120x68, and blurred both ways at once with five reads.
- **Hit, taser:** the last pass reads the table of 256 levels. The blur of a hit is one small picture. The clouds that tear the
  picture for a taser are put in a small picture first.
- **Speed blur:** a ring of the mesh takes as many reads as its line is long, one in the middle of the screen.

## Why it is safe
With `effects_cheap_off.flag` none of the programs is loaded and no memory is taken. If one part fails, the full way stays. A fade, the
picture of a death and a scene of another size than the display keep the full way.

## Proof
Host, 5 real views of chapter 1 (packages E0, E2, E6, E8), cheap against full, in steps of 255:

| Effect | Mean, worst view | 1 value in 1000 is over | Largest |
|---|---|---|---|
| Haze and glare | .22 | 13 | 29 |
| Hit: grey, red, melee, fall | .013 | 1 | 1 |
| Blur of a hit | 2.2 | 40 | 66 |
| Taser | .86 | 70 | 194 |
| Speed blur, full | .16 | 13 | 117 |
| Speed blur, weak (.2) | .35 | 33 | 83 |

The large values are thin edges that land a pixel aside; there the effect itself changes the picture by up to 250. Against the
way of the PC the cheap way is at most .4 further away in the mean than the full one.
All 20 programs come from the compiler of the console. The renderer passes the syntax check of the console compiler.

### CPU work during volume transitions

On `d963ad136` the live render owner already retires the previous frame after skinning,
LOD selection and particles. A changed grade then calls `sceGxmFinish` again before
the post upload. A visible light with a stale table can call it once more. Both calls
come **after** the recorded wait. They cannot directly account for that interval,
which includes the display queue, GPU retirement, timing collection and HUD/menu
flush. A costly draw can affect the next frame.

Each table now has three versions. Keep the two last bindings even across frames
that use the same colours. On a write, try the frame slot and skip any still in use.
Plain, full light and cheap light track their bindings separately so a fade or hit
can return to an unchanged version. The original CDRAM allocation stays in place in this version.
For cheap bloom the additional mapped user memory is 80 KiB for the post table,
128 KiB for full light and 256 KiB for cheap light. GPU reads from the spare
versions can cost more than reads from CDRAM. The [later allocation layout](perf-light-cdram.md)
puts all six light table slots and the haze mesh in one video block and moves sampled depth as well.

When the three channels share levels, the render owner caches the 4096 gamma
inputs to the piecewise curve. A change to peak, gamma, highlights, shadows or
midtones replaces them. Tints, fades and separate channels keep the general path.
The cache takes 16 KiB plus its key. The 144 exposure samples still read exactly
the same pixels in the same order. For an unfogged direct light, byte tables
replace repeated decoding and the light coordinates use 16 column and 9 row
divisions. The direct colour table evaluates each duplicated pair once.

On streamed levels, generate index ranges, flatten the draw list and remap levels
before the shared buffer barrier. Queue up to 128 KiB of indices and 1024 ranges
in cached memory. At either limit retire once, copy the queued ranges and write
the rest directly. The GPU still owns all index bytes until retirement. The
previous scene and light samples, flare results, HUD and menu also require this
barrier. The extra copy can cost time when there is no GPU work left to overlap.

#### Checks and measurement

* `me_transfer_post_slots_guard_both_previous_bindings` covers 4096 write schedules.
  `me_transfer_post_level_cache_bit_exact` checks all 65536 decoder inputs and
  compares every row on transitions, invalidation and fallback. The real LOD
  camera turn test compares the staged and immediate buffers before and after
  retirement. For a Release Vita build, set `ME_RENDER_OBJECTS` to its
  `CMakeFiles/me_vita.dir/src/vita` folder and run `python3 tests/test_post_waits.py`.
* The Flight route was replayed on host from Avenue and Office_AfterCS for 1110
  ticks each at 30 Hz, seed 1. Camera, settings and fades came from the live session.
  The host used neutral luminance 0.25 without GPU readback. The colour table changed
  on 216 and 92 ticks respectively, both with bloom and without. In zero-based Avenue
  ticks 420–426 and 1034–1060 there were 4 and 20 changes. Gains and table hashes
  matched the base across 4440 comparisons. Console timing and luminance can shift
  these windows.
* Frame probe flag bits 16 and 32 mark a colour update and a light table build.
  Bit 64 marks at least 1 ms inside the main GPU finish. The reader counts how
  often this follows an update on the immediately preceding submission.
* Build `tools/me_light_cpu.cpp` with C++17, `-O3 -ffp-contract=off -Isrc`
  and the host core library and its compression dependencies. For the baseline
  use the same source with `-DME_LIGHT_BASE` and the base headers. Median of nine
  batches on an ARM64 Mac, in microseconds per operation in cached RAM:

| Operation | Base | Changed |
|---|---:|---:|
| Exposure with haze and bloom | 0.677 | 0.273 |
| Direct post rows | 11.35 | 2.89 |
| Direct light table | 42.34 | 8.53 |
| Slope transition including both tables | 166.18 | 47.00 |

The benchmark excludes device memory writes, driver calls and rasterization.
The rate on the console is under Gain. The pixels of the console are not compared with a program.

## Gain
- Host: not a matter of the host; computed from the programs, .13 ms for one instruction or read on 960x544. Glare and haze
  together about .5 ms, against about 1.4 ms. A hit at most .4 ms, .9 ms with its blur. A taser about 1.8 ms while it lasts.
- Vita: MEASURED on 2026-12-28 with the g29b program and its packages, not yet with those of g31. Five switches together against none:
  `last_table`, `scene_half`, `bloom`, `effects_cheap` and `moving_surfaces`. Twelve plays of 75 s, two a side in crossed order.
  No death, no script error, no refused allocation. The two numbers of a cell are the two plays.

| Place | Switches | Frames per second | Late frames, % | Held, mean of 20 shifts, % |
|---|---|---|---|---|
| Mall | none | 29.62 / 29.65 | 19.46 / 18.44 | 91.2 / 91.7 |
| Mall | five | 29.69 / 29.67 | 18.57 / 18.53 | 92.0 / 92.6 |
| Avenue | none | 29.80 / 29.79 | 8.71 / 9.07 | 95.8 / 95.8 |
| Avenue | five | 29.79 / 29.80 | 9.29 / 9.29 | 95.6 / 95.6 |
| Office | none | 29.70 / 29.73 | 10.84 / 10.62 | 94.3 / 94.8 |
| Office | five | 29.71 / 29.71 | 11.07 / 10.76 | 94.9 / 94.0 |

  Held is the share of whole seconds that keep the rate. It depends on where a second starts, so the table takes the mean of 20
  starts. With one fixed start the Mall reads 93.2 / 93.2 without and 89.2 / 90.5 with the five.
  The GPU takes 2 to 4 ms less, glare included. The frames that are still late wait for the CPU, so the rate stays the same.
  Memory of the Mall is the same with and without: 81,788,928 / 27,262,976 / 54,525,952 bytes of video, contiguous and main memory
  before the pools, and 2,097,152 / 2,097,152 / 1,048,576 at the lowest. The gain of one switch alone is not measured.
  The store of the depth (`keep_depth.flag`) comes on top.

## Limits and reuse
The near focus of the lens has no cheap way and stays off. Any UE3 game with these effects can use it.
