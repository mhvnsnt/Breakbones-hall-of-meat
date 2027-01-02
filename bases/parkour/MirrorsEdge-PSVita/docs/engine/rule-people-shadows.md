---
title: Shadows of people on the floor
kind: rule
scope: engine
status: proposed
commits: [c0e1857e8, 7973c3ccb, 65b7be624, ce2c61664]
files: [src/core/character_light.h, src/core/character_light.cpp, src/vita/body_shadow.h, src/vita/body_shadow.cpp, src/vita/me_sp01_vita.cpp, src/vita/render.cpp, src/vita/scene_app.cpp, tests/unit/test_body_shadow.cpp, tools/me_people_picture.h]
games: [Mirror's Edge]
---
## Problem
People have no shadow. They seem to float above the floor.

## Cause
Nothing drew one. The PC makes one shadow for each light environment (read at 0x00ff3e50):

- A second sphere sums only the lamps with `bCastCompositeShadow`, plus `AmbientShadowColor` (.15) from above
  (0x00ff58ce). Directional lamps and skies have that flag by default, point and spot lamps only when the map sets it.
- The shadow comes from the main direction of that sphere. Its lamp stands `LightDistance` (8) radii of the body away and
  ends `LightDistance + ShadowDistance + 2` (11) radii away, with a falloff of .5.
- What stays of the light of the floor is, for each colour, rest / (rest + lamp), with the rest of the same sphere.
- The shadow gets weaker with the distance: ((size - 32) / 992) ^ .2, where the size is twice the radius in pixels. At 32
  there is none, about 30 m for a man.
- An environment with `bCastShadows` off has none: the crowd, and the people that a map marks.

## Change
Off by default. `people_shadows.flag` on the console and `ME_PEOPLE_SHADOWS` on the host switch it on. It needs the light
of the levels too (`level_light.flag`, `ME_LEVEL_LIGHT`), for the lamps that make the shadow.

`CharacterLights` keeps the second sphere beside the first. A ray finds the floor under the nearest four. It
runs at the end of the tick of the world, the level in one tick and the movers in the next, in place of the ray to a lamp.
The third tick belongs to the lamps. The vertices that are skinned already are drawn twice more, pressed onto that plane by the matrix alone,
with a list of at most 1,000 triangles that keeps the outline:

1. The plane 4 units lower, depth greater or equal, no fragment program. It marks one bit of the stencil.
2. The plane 4 units higher, depth less or equal, only where the bit is set, which it clears. The picture is multiplied
   by the square root of what stays, because the picture holds the square root of the light, near enough.

Both cover the same pixels, since only the depth differs. So a wall in front, a step and the drop behind the edge of a roof
stay as they are, and each pixel is darkened once. Bodies carry another bit, and no shadow falls on them. The shadows
come after the opaque surfaces, their light maps and the marks of bullets, before everything blended. Nothing else uses the stencil.

## Why it is safe
With the flag off, no sphere is summed, no ray is asked, no list is made and no state of the GPU changes. The ray only reads
the collision, so no actor changes either way.

## Proof
`tests/unit/test_body_shadow.cpp`, five cases: the strength against the two steps of the PC, the distances of the PC table,
the pressed vertex against a ray worked out by hand (at most .0008 pixels away), the depth tests for surfaces from 3,000
units below to 40 above, and the outline of 26 meshes (at least .844 of it, with at most 987 triangles).

`character_light_floor_takes_its_turn`: a slope under somebody, never two rays in one tick, and the lamps get their turn while
somebody asks for the floor in every tick. `character_light_floor_can_be_a_mover`: the nearer of a lift and the level, also after
the lift has moved. Ten wrong programs are red in the two.

Six wrong programs are red in the five: the lift the other way, the plane forgotten, the rest counted twice, no end, no root, any
vertex of a box.

Two routes on the Mac, the Flight (17,384 ticks) and the office (8,547 ticks), end each tick in the same state and with the same skin,
with both flags on and with both off. Not done: a picture beside the PC, and the price on the console.

Price of the light's part of the tick on the office route, COMPUTED from instructions on the Mac for the Vita: mean .048 ms and 31
ticks over .3 ms with the shadows, .042 ms and 27 ticks without them. With both halves of the ray in one tick it was 282.

## Limits and reuse
- The shadow lies on one plane. It is not bent up a wall or over stairs, and its edge is hard.
- On a floor brighter than white the shadow is darker than on the PC, which multiplies the light before it cuts it at white.
  `reports/ragdoll-pc/parapet-rest.png` of the PC shows such a roof, with a pale shadow. Not compared yet.
- The fade along the shadow is one number for each person. That the PC fades it with the falloff of the lamp is a guess:
  its pixel shader is not read.
- Faith, the prologue, weapons on the ground, and the picture in a mirror have none yet.
- No video memory. About 6 KB of ordinary memory for each mesh. GPU, COMPUTED: .8 ms for four people, the console decides.
  The lists are made while a zone loads: 27 ms for the 59 meshes of the Flight on the Mac, MEASURED.
- It fits any game with this component. Another renderer needs a stencil and the same two tests of the depth.
