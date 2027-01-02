---
title: The fog of a level is drawn, behind a key
kind: rule
scope: engine
status: host-proven
commits: [d1b76c73, 120f64df]
files: [src/core/me_post.h, src/core/me_runtime.cpp, src/core/me_screen_light.cpp, src/vita/added_light.h, src/vita/render_cheap.cpp, src/vita/render_light.cpp, shaders/fog_f.cg, shaders/fog2_f.cg, shaders/fog4_f.cg, shaders/grade_light_fog_f.cg, tools/me_path_view.cpp]
games: [Mirror's Edge]
---
## Problem
A level can hold `HeightFog` actors: air under a height that dims what lies behind it and gives its own light. Chapter 1
is paler far away on the PC, and the bottom of the shaft of chapter 2 is lost in black. Ours showed all of it, clear.

## Cause
Nobody read `HeightFogComponent`. `SetEnabled` of that component had no native either.

## Change
`height_fog.flag` turns it on. It is off by default and needs the cheap way of the effects, which is on by default.
- `MeHeightFog` holds the layers of the levels that show, the highest first, four at most (0x00bc3900), with the values of
  0x0101d970: the height is the place of the actor, the colour a power of 2.2. `terms` makes the constants of 0x0104d0e0 and
  their order: from the lowest layer up to the eye, then from the highest down.
- `HeightFogTerms` drops the layers that cannot change a step of the picture of this camera. With none left, the frame
  runs the programs of before.
- One more step in 240x136 after the haze and the glare, with the depth that they read. It adds the light of the fog, and
  its alpha holds the number by which the last pass multiplies the stored scene. A hit, a fade, a death and the blur of speed
  do the same.
- That number is the smaller of the root of what is left and 2.1 times what is left. The scene is stored near a root of its
  light, but its darkest part is a straight line. With the root alone, the middle of the shaft was 33 where the PC has 16.
  The two meet at .23 left: the roofs, where more is left, have the numbers of the root.
- The exposure measures the scene under the fog, as on the PC, where the fog belongs to the scene.
- `HeightFogComponent.SetEnabled` is the native of 0x00fe1b90; `HeightFog.OnToggle` calls it.

## Why it is safe
Off, the actors are not asked, no memory is taken, and the programs without fog are the same files. Four programs that a
fade, a death or a hit uses got one product with an alpha that is 1 without fog. If the console refuses the picture or a
program, the game goes on without fog and the log says so.

## Proof
Ours is compared with the PC, by a program, on 35 views of chapter 1 captured twice, with the fog and without
(`me_path_view --captures DIR --fog DIR`; mean change of a view, in steps of 255, MEASURED):

| View | PC | Ours | Mean difference, pixel by pixel |
| --- | --- | --- | --- |
| Start | 2.96 | 3.34 | 1.16 |
| roof 01 | 2.10 | 2.16 | 1.03 |
| roof 06 | 1.15 | 1.19 | 0.27 |
| roof 00 | 0.52 | 0.43 | 0.48 |
| roof 02 | 0.55 | 0.55 | 0.74 |

Inside, all is nearer than the start of the fog (15000) and ours changes nothing. The PC shots of these places still differ
by 0 to 3 steps, and once by 6: the two captures have another exposure or another moment. Roof 04 is left out, its camera
moved between the two captures. The programs of the console are 0.01 to 0.91 step from the formula of each pixel in these
views, more only at edges.

`me_transfer_fog_*`: the terms and their order against the formula, the layers that cannot be seen, the product with the
stored scene, and the shaft of chapter 2. No PC picture looks down that shaft, so its proof is the formula with the values
of the level. A wall of 120 of 255, seen from 6000 under zero:

| Depth below the eye | Formula of the PC | Ours |
| --- | --- | --- |
| 2000 | 120 | 120 |
| 3000 | 104 | 102 |
| 4000 | 73 | 73 |
| 6000 | 16 | 18 |
| 9000 | 2 | 2 |
| 14000 | 1 | 2 |

From 7200 under zero the widest gap is at 4000: 46 on the PC, 51 in ours.

## Gain
A picture nearer to the PC. Cost on the graphics chip, COMPUTED at 0.13 ms for an instruction on the full screen: one layer
0.57 ms, two 0.77 ms, none seen 0. Memory: 128 KB.

## Limits and reuse
- Why it is off: MEASURED on the console on 2026-12-28 in the Mall, its picture takes a block of 256 KiB of video memory and the
  counter falls by one MiB. The last page of light then goes to main memory, whose free count fell to -2 MiB in play. It can be on once
  the pools split that page.
- One product for a curve of four lines is not exact: 2 steps of 255 on average where more than .7 is left, 4.5 over all.
  It is set for a middle grey. A white surface of which little is left is up to 30 steps too dark.
- An edge of the picture is as wide as four pixels in the fog. Glass and smoke get the fog of what lies behind them. The
  glare is measured before the fog. Volumes of fog (`FogVolumeDensityInfo`) are not drawn.
- Three or four layers in one view cost about 0.9 ms (COMPUTED); only chapter 2 has so many.
