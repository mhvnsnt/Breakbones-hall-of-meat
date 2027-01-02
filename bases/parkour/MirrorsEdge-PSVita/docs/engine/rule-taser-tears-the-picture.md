---
title: A taser tears the picture with two layers of clouds in the last pass
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [1d045469]
files: [src/vita/taser_picture.h, src/vita/render_hit.cpp, src/vita/hit_picture.h, src/core/me_fade.cpp, shaders/hit_taser_v.cg, shaders/grade_hit_taser_f.cg, tools/me_cook_ui.cpp, tools/me_path_view.cpp]
games: [Mirror's Edge]
---
## Problem
A taser or an electric fence hurts Faith. On the PC the whole picture then tears and pulses, with a blue light from the bottom.
Ours only blurred. The strength was ready in `MeHitPicture::taser`, nobody drew it.

## Cause
The material M_FX_FullScreenFX_TaserHit_01 of Startup_INT needs three pictures that no cook wrote, and it moves the picture:
the grid of rule-hit-pictures can only take colour away.

## Change
READ in the material: two layers of clouds move over the screen (repeat 1.75 x .75 at speed 2, 1 and 2 x 1 at speed -.75, -1.2), both times a
ramp that jumps with the time, once a second. They shift the place where the picture is read, by .2 of the place. On top come
(0, .5, 1) x 5 x light x (clouds + (0, 0, .25)) and (0, .02, .2), where "light" is a round picture at the bottom. All of it is mixed in by five times
the strength, at most one. It stands after the wound in the chain, so on the colours of the screen.
- `me_cook_ui` writes `ui/taser.fx`, 17 KB, from `Effects/FX_TextureGeneric.upk`: the clouds at 128x128 in linear light, the round light at
  the 561 corners of the grid, and the 128 steps of the ramp.
- The CPU reads the ramp once a frame, and the clouds at the corners when a wound shows, so its dark border moves too. The corners hold the round light in their free fourth byte. The vertex program makes all that needs no
  cloud. The pixel program reads the clouds twice, then the scene at the shifted place.
- Part of the key `hit_pictures.flag`. Without `taser.fx` boot.log says so, and a taser changes nothing, as before.

## Why it is safe
A frame without a taser runs the same programs with the same numbers as before. The two new programs are only loaded with the key and the file.

## Proof
- `me_transfer_taser_matches_the_material_of_the_pc`: the file, the ramp, the movement, the shift and the light of one spot.
- `me_path_view --hit taser=1,time=T --taser taser.fx`, two views of the first zone, four times: 0.3 to 0.4 of 255 from the formula of the PC. The taser itself
  moves the picture by 17 to 44. With a wound of half her health: 0.4 and 1.1 (5.4 while the dark border stood still).
- The clouds at 128 in place of 512 move the shift by 1.05 pixels (rms); the shift is 27 pixels in the mean and moves by 18.
- Cost, COMPUTED from the compiled programs: 26 instructions and 6 reads, against 18 and 5 for another hit and 13 and 4 without one. 1.2 ms more than another hit,
  2 ms more than no hit, only while the taser shows. 16 KB of video memory.

## Limits and reuse
- No picture of the PC with a taser was compared: the formula and its place in the chain are READ. Not seen on a console.
- In the last fifth of its strength the PC mixes a still and a torn picture, so edges are double. Ours goes back to its place instead: 3 to 9 of 255 there. A second
  scene with its colours would cost about .9 ms.
- The dark border of a wound tears with the picture only at the corners of the grid. During a fade or a death the taser is not drawn.
- The cloud of particles before the eye (0x01262550) is another function.
