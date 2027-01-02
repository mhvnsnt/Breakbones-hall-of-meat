---
title: The fade of the camera is a part of the colour table, and costs the GPU nothing
kind: rule
scope: engine
status: host-proven
commits: [c0ad98fc]
files: [src/vita/post_lut.h, src/vita/pc_post_math.h, src/core/me_exposure.h, src/core/me_runtime.cpp, src/vita/render.h, src/core/me_world.cpp, tools/me_texture_sample.h, tools/me_path_view.cpp]
games: [Mirror's Edge]
---
## Problem
The world gives the fade of the camera (`rule-scene-camera-fade`), and no code drew it. The end of the canals and the end
of the convoy chase showed the scene where the PC shows a black picture.

## Cause
A black sheet over the finished picture is not what the PC does. The PC mixes the fade in its tone mapping (0x012d64e0,
colour from 0x00b40670): `saturate(L (1 - amount) + FadeColor / 255 amount)` on the linear light, after the levels, before
the display gamma and the colour curves. A sheet would darken the middle tones too fast.

## Change
- `PostLut::rebuild_me` mixes the fade at that place in the colour table that each pixel already reads.
- The SM3 program at file offset `0x6a061c8` also saturates the exposed scene **before** levels.
  It applies inverse highlights, subtracts shadows and takes the absolute value before the power.
  With identity levels, a half fade to black takes twice white to 0.5 before gamma.
  The existing storage scale still leaves room for effects that read the scene before grading.
- PC source texture RGB uses the sRGB transfer before filtering. The cooked graph retains its PWL encoding.
  The exposure feedback routine at RVA `0x00ed0780` bounds both roots before taking its quadratic step.
- A fade makes a new table in each frame. Above entry 256 it computes every eighth entry and fills the others by lines, but where
  a channel gets cut at black or at white.

## Why it is safe
The grade still uses the existing 4096 entries. The table is replaced after
`sceGxmFinish`, as for each change of the exposure or of the volume.

## Proof
`me_transfer_camera_fade_is_in_the_colour_table` covers three colours, seven amounts and 2001 lights.
The largest difference from the direct formula was 0.940 of 255.
`decomp/g30-p1-color` compares the compiled code with the real x86 routine and the SM3 tokens.
The shader differential uses affine curves and no overlay. See `decomp/g30-p1-color-rules.tsv` for hashes.

There is no extra GPU pass. During a fade the CPU evaluates about 740 entries per frame.
Time on the console is unmeasured.

## Limits and reuse
Any game whose PC program fades in the tone mapping can use it. The wound, the taser and the flash are drawn on the
display colours after the table, as on the PC. The host comparison fixes exposure to the PC capture.
The 144-sample console reduction and the full rendered picture still differ from the PC pipeline.
