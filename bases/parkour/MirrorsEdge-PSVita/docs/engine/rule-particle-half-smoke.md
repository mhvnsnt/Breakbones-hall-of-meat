---
title: Broad smoke is drawn at half its size, one quad for the sprites that lie over each other
kind: rule
scope: engine
status: proposed
commits: [2c1b286b3, 7a1625686, 7c8e0d99c]
files: [src/core/particle_half.h, src/vita/particle_render.cpp, src/vita/render.cpp, shaders/particle_smoke_f.cg, shaders/particle_smoke2_f.cg, shaders/particle_join_v.cg, shaders/particle_join_f.cg, shaders/particle_clear_f.cg]
games: [Mirror's Edge]
---
## Problem
The sprites of a smoke lie over each other, and each reads and writes the frame again. COUNTED on the host in chapter 1: 5.15
covered screens at the 95th percent of the pictures in Chase.

## Cause
The cost follows the pixels, not the sprites. Smoke has no fine detail, so a quarter of the pixels shows the same.

## Change
- A batch that covers at least an eighth of the screen is sorted from far to near and cut into parts. A part reaches at most 50
  units, or a tenth of its distance, in depth.
- Before the world, each part is drawn into a rectangle of a picture of 512 x 512, at half the size. The picture holds the colours of
  the sprites over each other and how much there is of the smoke, before any light. So the light behind, which half of the smokes of
  the game read, is not needed there.
- In the world, one quad at the middle depth of the part makes the light of it with the frame behind, as `particle_look_f` does for
  one sprite, at the turn that the batch has among the glass.
- A batch stays at full size when it has a cut edge, when the colour of the particle goes into the light behind but not into its own
  picture, when it finds no room, or when the two steps together cost more than 0.7 of the pixels of before.

## Why it is safe
Without broad smoke in view there is no additional scene. When the picture or a program is not there, all is drawn as before.
`particles.flag` with 3 draws all at full size, to compare.

## Proof
`particle_half_size_smoke_covers_its_sprites`: each sprite is inside its rectangle, rectangles do not touch, all sprites are kept.
`particle_half_size_smoke_has_the_colours_of_the_whole`: five kinds of look, three lights behind. One sprite: the same light within
1e-5. Ten over each other: within 3.2 percent (MEASURED on the host) of sprites that all read the frame from before the effect, which is what
one draw of the PC does.
Not compared on the console yet.

## Gain
COUNTED on the host in covered screens, all effects on, 95th percent and highest picture, before -> after:

| Part | 95 % | highest | pictures above 2 |
|---|---|---|---|
| Chase | 6.10 -> 5.04 | 13.11 -> 11.58 | 17.2 % -> 14.8 % |
| Tunnels | 1.65 -> 1.64 | 8.69 -> 4.14 | 4.3 % -> 3.5 % |
| Chapter 2, second canal | 3.40 -> 2.51 | 10.72 -> 7.68 | 24.2 % -> 15.0 % |
| Chapter 2, waterfall | 4.59 -> 2.79 | 10.31 -> 9.05 | 9.1 % -> 8.5 % |

It is not enough by itself in Chase. No time on the console was measured yet.

## Limits and reuse
- A wall that stands inside a part cuts it at one depth, not sprite by sprite.
- The sprites of a part are drawn from far to near, those of the PC in the order that the emitter keeps.
- At full size a sprite reads the frame with the sprites before it already in it, so a dense effect that multiplies the light behind
  gets brighter than on the PC (COMPUTED: a splash four sprites deep, 2.5 times). The small picture does not have this fault. Effects
  under an eighth of the screen still do.
- The sprites and the places on the screen take the axes of the camera with its roll. The first version left the roll out: in a wall run
  the rectangles would not have lain where the sprites are. READ in a review, not seen on the console.
- The eighth, the 50 units, the tenth and the 0.7 are choices. The memory is 1 MiB of video memory, only when particles are on.
