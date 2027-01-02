---
title: Light-mapped pixels computed in half, one program per kind of image
kind: perf
scope: engine
status: host-proven
commits: [e034afbf]
files: [shaders/tex_lit_half_f.cg, shaders/tex_lit_half_srgb_f.cg, src/vita/render.h, src/vita/render.cpp, src/vita/me_main.cpp, tests/unit/test_me_transfer.cpp]
games: [Mirror's Edge]
---
## Problem
Most of the screen is drawn by one program, `tex_lit_f_post_opaque`. It takes 33 instructions per pixel.

## Cause
All its sums are in 32 bits, for a picture of 8 bits. It also computes the curve of an sRGB image for every image and then
picks one of the two values, and it carries the choice of the audit views (light map off), which no player sees.

## Change
Two new programs: `tex_lit_half_srgb_f` with the curve, `tex_lit_half_f` without. All sums are in half. `Renderer::choose_lit`
picks one per draw from the flag of the image; the audit views keep the old program. Draws were already sorted by that flag, so
the number of program changes grows by about one per picture. It is on by default since g31 HD; `scene_half_off.flag` turns it off.

Masked things, things lit per vertex and characters keep their programs.

## Why it is safe
Both programs have the same samplers and the same inputs as the old one. If one is missing or refused, the log says so and the
old one draws.

## Proof
Unit case `me_transfer_scene_in_half_gives_the_same_picture`: each operation is rounded to half, then the pixel to 8 bits, for all
256 levels of an image, tints from 1/16 to 16, light from 1/512 to 32, with and without emitted light, 2.2 million pixels. No pixel
is more than one step of 255 away, 10 % are one step away. The case is a model of the sums; the pictures of the real chip have not
been compared. The console files pass the syntax check of the console compiler.

## Gain
- Host: none, these are pixel programs of the console.
- Vita: not measured alone, only the [five switches together](perf-cheap-screen-effects.md#gain). Instructions counted in the compiled programs: 33 before, 21 with the curve, 13 without. Computed from
  that, at most 1.6 ms (curve) to 2.6 ms (no curve) for a full screen at 960 x 544. A frame that waits for the CPU gains nothing.

## Limits and reuse
Only for the way with the grade after the scene (`_post`). A recook could mark images that have no light map or no emitted light and
save a little more; not done. Any game with baked light can use both programs.
