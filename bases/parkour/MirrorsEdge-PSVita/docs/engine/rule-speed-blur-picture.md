---
title: The blur of a fast run is drawn, behind a key
kind: rule
scope: engine
status: host-proven
commits: [39420d07]
files: [src/vita/speed_mesh.h, src/vita/render_light.cpp, src/core/me_world.cpp, shaders/speed_v.cg, shaders/grade_speed_f.cg]
games: [Mirror's Edge]
---
## Problem
Above 400 units a second the PC blurs the border of the picture. Ours stayed sharp.

## Cause
[The values](rule-haze-and-speed-blur-values.md) had no caller and no program.

## Change
`speed_blur.flag` turns it on; it is off by default. The values move once per frame with the camera. The colour pass is cut in an ellipse,
where the blur has no length, and three rings around it. The corners of the rings hold the length of the line, so the pixel program
only reads: four places, each between two of the eight of the PC. As on the PC, the line goes the same way across and down, by the
height of the pixel alone (0x012d42a0 hands over a direction, and the program ignores it).

## Why it is safe
Off, the values are not computed and the pass is one quad with the old program. A fade and the picture of a death show without the blur.

## Proof
On three pictures of the PC, eight places by its formula against ours: 0.08 to 0.40 of 255 apart at full speed, where the blur itself changes 1.8 to 3.9.
`me_transfer_mesh_of_the_speed_blur_covers_the_screen_once`. The values are in the function bench (`speed_blur`).

## Limits and reuse
Not run on a console, and no picture of the PC at full speed was compared. Cost, COMPUTED: 0.85 ms while it shows, 0 below 400 units a second.
ActivateForcedMotionBlur of the scripts is not linked.
