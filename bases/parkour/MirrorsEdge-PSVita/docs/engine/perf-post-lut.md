---
title: Do the colour grade with a small one-dimensional table
kind: perf
scope: engine
status: vita-measured
commits: [3d8be9f2, 95f556df]
files: [src/vita/game_app.h, src/core/post_grade.h, src/vita/post_lut.h, src/vita/render.cpp]
games: [Alice]
---
## Problem
The last pass applies the PC colour grade to every pixel of the screen, with 43 shader instructions.

## Cause
The UE3 grade (shadows, highlights, midtones, desaturation) uses powers and an exponential per channel.

## Change
The part that depends on one channel only is read from a 4096 x 1 half-float texture with linear filter. Luminance mix,
desaturation and final gamma stay in the shader. The program goes from 43 to 28 instructions, with three more texture
reads. The table is rebuilt only when the gamma setting changes, after the GPU is done with the old one.

## Why it is safe
A small 3D table was refused because it loses precision in the dark. Host comparison: greatest error 1/255.

## Proof
`amr_post_lut_proof` renders both versions.

## Gain
Alice, console run of 2026-11-16, fragment completion, median.

| Scene | Host | Vita |
|---|---|---|
| W1, view 0 | not measured | 38.41 -> 36.44 ms |
| W1, view 1 | not measured | 17.08 -> 16.66 ms (limit of one vblank) |
| L1 | not measured | 16.66 -> 16.66 ms |

## Limits and reuse
The top of [POST_LUT.md](../POST_LUT.md) says the default is `math`; the end of the document and the code say `lut`.
Mirror's Edge has other grade rules (`src/core/me_post.h`).
