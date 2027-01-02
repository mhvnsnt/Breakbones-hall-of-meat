---
title: What is brighter than white glows, behind a key
kind: rule
scope: engine
status: host-proven
commits: [fcfaee2e]
files: [src/vita/added_light.h, src/vita/render_light.cpp, src/vita/post_lut.h, shaders/glare_gather_f.cg, shaders/glare_across_f.cg, shaders/glare_down_f.cg]
games: [Mirror's Edge]
---
## Problem
Lamps, windows and sunlit walls had hard edges, and thin dark frames in front of them stayed too dark.

## Cause
The PC adds the glare of DOFAndBloomEffect. We had none, and our 8-bit scene stops at white.

## Change
It is on by default since g31 HD; `bloom_off.flag` turns it off. Pixels above 1 before the exposure and nearer than 60,000 units go into the
small picture of [the haze](rule-added-light-haze.md), are blurred both ways and added at .15. The haze comes first, so it can lift a
wall above white. With the key on, the scene is stored low enough to reach 1.06 at any exposure (`PostLut::room`), and the colour table
makes up for it. Without that, nothing glowed where the exposure is above 1.

The alpha byte of the scene is free. It could hold how far above white a pixel is, but each material program would need three or four
more instructions on the whole screen.

## Why it is safe
Off, `room` is 0 and the table, the exposure and the programs are the ones of before.

## Proof
34 pairs with the PC, where it glows, of 255: 31.3 without, 29.9 as the console does it, 29.1 with exact numbers. Elsewhere the picture keeps
its colour (`me_transfer_room_above_white_for_the_glare`).

Storing lower makes the steps of the 8 bits wider, so dark walls and the sky were checked for bands on the 22 views with an exposure above 1:
false steps of 3 or more of 255 go from 1.1 to 1.3 % of the dark pixels and from 0.2 to 1.1 % of the others (worst view, j13: 0.8 to
3.0 %). Drawn three times brighter side by side, the four dark views show no band. It starts at an exposure of 0.91, not at 1: white
needs the 6 % of room there too, and a start at 1 would make the glare jump in.

## Limits and reuse
Cost, COMPUTED: 1.2 ms alone, 1.55 ms with the haze. MEASURED on the console only among the [five switches together](perf-cheap-screen-effects.md#gain). Memory: 512 KB. The size of the picture that the PC blurs, a
quarter of the screen, is a GUESS. Light far above 1 counts as 1.06. Glass shows no glow of its own depth: the depth is the one of what
lies behind it.
