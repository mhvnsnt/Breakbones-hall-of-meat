---
title: Directional haze also lights nearby surfaces
kind: rule
scope: engine
status: host-proven
commits: [45e46a7d, fcfaee2e]
files: [src/vita/me_main.cpp, tests/unit/test_me_transfer.cpp, src/vita/added_light.h, src/vita/render_light.cpp, src/vita/render.cpp, src/vita/post_lut.h, shaders/sun_haze_f.cg, shaders/grade_light_f.cg]
games: [Mirror's Edge]
---
## Problem
Toward the sun the PC fills the air with light. Our picture stayed clear.

## Cause
The game reads [the level values](rule-haze-and-speed-blur-values.md). Even after the pass was implemented,
Mirror's Edge skipped it by default. This also lost the violet light on nearby plaster inside the office.

## Change
Mirror's Edge now enables the pass by default. Use `sun_haze_off.flag` to isolate its contribution.
The haze (pixel shader of 0x012cd960) goes into a picture of 240x136 that
holds the square root of the light to add. The colour table gets a second side for that light, so the last pass adds it in
linear light with one more read. The exposure measures the scene with this light, as the PC measures after its haze.

A camera that sees no haze runs the old pass. The depth is kept only in the frames that need it.

## Why it is safe
Off, no memory is taken, and the programs, the table and the exposure are the ones of before. If the console refuses the
memory or a program, the game goes on without the haze and the log says so.

## Proof
Against pictures of the PC, where the haze falls, of 255 (host): 21.7 to 4.2, 24.7 to 12.3, 34.4 to 15.9, 23.5 to 16.1.
The small picture and the table against the exact formula, 38 pictures: 0.51 of 255. `me_transfer_added_light_*` hold the
formula, the table without light and the exposure. The four programs compile with the compiler of the console.

At `st1_office` (10144, 49750, 4240), the 90,248 pixels of `M_OfficePlasterWall_05` average
(.052, .026, .064) without haze and (.099, .046, .098) with it. The PC reference gives (.096, .046, .099).
The host runs use the same scene, camera, exposure and colour grade. The underlying light stays (.008, .011, .003).
The 17,184 pixels of `M_Bamboo_01_White_Foliage` move from (.048, .027, .060) to (.096, .048, .096).
The PC gives (.099, .047, .097). Against the full 640 by 360 PC frame, RGB PSNR increases from
26.90 to 36.10 dB. The comparison still flags local hue differences on the door, frame and a small
patch of plaster (draws 2074, 1591 and 579). Their combined flagged pixels fall from 1,904 to 1,615.
This isolates the missing contribution in a still frame. It does not measure exposure over the last half-second
of motion or establish which diagnostic flags were present on a particular device.

## Limits and reuse
Not run on a console. Cost, COMPUTED from 43 instructions on 1/16 of the screen, 2 more instructions and a read in the last pass: 0.75 ms, without
the write of the depth. Memory: 256 KB. The scene must be a multiple of 32 pixels both ways.
