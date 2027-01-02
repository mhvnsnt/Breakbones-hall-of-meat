---
title: The flares of the lens are drawn, behind a key
kind: rule
scope: engine
status: host-proven
commits: [5844a626, beb47eff, 3a2d88f0]
files: [src/core/me_flare.cpp, src/vita/flare_picture.h, src/vita/render_flare.cpp, tools/me_flare_cook.h, shaders/tex_flare_f.cg, shaders/tex_flare_two_f.cg]
games: [Mirror's Edge]
---
## Problem
On the PC the sun has rays and small coloured reflections, and lamps glare. We drew none of the `LensFlareSource` actors.

## Cause
Nothing read these actors or their LensFlare objects.

## Change
`lens_flares.flag` turns them on; they are off by default. `me_cook_ui` writes every LensFlare of the game with its
materials to `ui/flares.fx` (`--effects` writes only the effects). A material is taken apart by its graph: what is the same
in the whole square becomes a list of steps for the CPU, the rest one or two small pictures. No material name is looked at.

Each frame the game gives all active sources of the level. Rules of the PC: place and size of an element 0x010a0230,
its values by distance 0x0109efc0, cone and reach 0x0109f450. The elements lie on the line through the middle of the
screen, are added to the light of the scene and are over everything: no depth test.

What hides a flare (0x0109ec50, 0x0103acf0): the box around the source is drawn against the depth, its pixels are counted, near
and far sides both, and their share of the screen gives the strength by `ScreenPercentageMap`. The console does the same
with the visibility counters of the GPU, on depth alone. It sees all that is drawn, also what has no collision. The number
is one frame old, two at most.

A square is cut where its picture is too dark to change a colour. At most 32 sources and 1.6 screens of pixels, the source
that looks largest first.

## Why it is safe
Off: no memory, no program, no pass, and no actor is read. A missing or broken file, or memory that the console refuses, gives
the picture without flares and a line in the log.

## Proof
Two views of the roofs toward the sun against the PC (host). Light that the PC has and we had not, in a ring around the
sun, of 255, PC / now: 30 to 45 pixels 112 118 86 / 110 113 78 and 106 120 93 / 102 110 82; 60 to 80 pixels 48 46 32 /
44 41 25 and 61 65 54 / 40 38 26. Unit tests `me_flare_*`. The programs are compiled by the console's compiler: 29
instructions for a pixel, with one or two reads.

## Limits and reuse
Not run on a console; the counters of the GPU above all have to be seen there. COMPUTED, 29 instructions at the best rate of
the GPU, 1.9 ms for one full screen of 640x368: a sun near the edge 0.4 screens, 0.8 ms; a sun in the middle has a veil over
the whole picture, 1.55 screens, 3 ms; most lamps 0.001 to 0.1 screens; one lamp of a train, a boat or a work light 0.4
to 1.2. Memory: 55 KB of pictures and 2 x 64 KB. The fog in front of a source does not weaken its flare, as it does on
the PC. Glass does not hide a source. The lamps, and the veil when the sun is in the
middle, were not compared with a picture of the PC.
