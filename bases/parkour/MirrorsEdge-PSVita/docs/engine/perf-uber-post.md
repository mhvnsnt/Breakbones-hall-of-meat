---
title: Combine the low resolution light passes and fold the scope and fall into the last draw
kind: perf
scope: engine
status: proposed
commits: [6a28ed51a]
files: [src/vita/added_light.h, src/vita/me_main.cpp, src/vita/render.cpp, src/vita/render.h, src/vita/render_cheap.cpp, src/vita/render_flare.cpp, src/vita/render_light.cpp, src/vita/render_over.cpp, src/vita/render_uber.cpp, src/vita/gpu_scenes.h, tools/uber_shaders.py, tools/gpu_scenes.py, tests/unit/test_me_transfer.cpp, tests/unit/test_me_flare.cpp]
games: [Mirror's Edge]
---
## Problem
The small light pictures still travel through memory between scenes. Bloom alone can make the
renderer store a whole frame of depth to tell the sky from the world.

## Cause
The PC adds the haze before the glare so that bright haze glows too. Fog and the slow time flash
also depend on earlier light. Separate Vita draws kept those intermediate results in textures.
A scope or a long fall could then draw over the finished picture a second time.

## Change
With `uber_post.flag`, skip the flush immediately before ending the world scene. When bloom is
the only depth reader, two complementary depth tests write the sky and world mask to alpha.
Keep the depth store if another effect needs it or `keep_depth.flag` requests it.

Select a straight-line shader for the active haze, glow join, fog layers and flash. Draw wide
additive flare veils covering more than a quarter of the screen in the same 240 by 136 scene.
Read the direct light table in Morton order and fold the fall or scope into the last draw when
the direct program is available. The switch also selects the cheap effects and last table.

## Why it is safe
The switch defaults to off. Original light programs, table layout, flare batches and overlay draws
remain available. If the haze mesh cannot represent the view, the separate passes still run.
Speed, hit, death and fade retain their own last programs. With screen effects off, the first
scope request loads its asset and uses the separate scope draw if there is no combined program.

Only the enabled path adds 64 KiB each to the patcher buffer and fragment USSE pool.
If any optional shader fails, free the partially patched programs and use the separate passes.
They retain the direct shader variants that match the already allocated Morton table.

Material reflections shade the world before the mask. Only alpha is writable in the mask draws.
The planar mirror has its own earlier scene. Neither reflection switch depends on the post switch.

## Proof
`me_transfer_light_table_morton_parity` checks all 16,384 entries against the linear table.
`me_flare_uber_separates_same_texture_veils` checks the batches and the unchanged index order.
The shader build compiled 49 new programs. The timing reader accepts scene 23 in the existing
232-byte record, with space for 16 scenes.

## Gain
Host checks cover the table layout and draw selection. The direct table payload shrinks from
128 KiB to 64 KiB. At 960 by 544 a skipped 32-bit depth store represents 2,088,960 bytes
before padding.

Vita frame time, peak patcher use and actual bandwidth remain unmeasured.

## Limits and reuse
Keep this opt-in until console captures check exposure, sky edges, veils, reflections and scopes.
The table comparison covers stored values. It cannot verify sampler rounding or the final pixels.
