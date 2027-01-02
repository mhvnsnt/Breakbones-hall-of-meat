---
title: Give a moving mesh the lights of its channels at cook time
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [3a3f2750, 69a25140]
files: [tools/me_mover_light.h, tools/me_sp01_cook.cpp, tools/me_lightmaps.h]
games: [Mirror's Edge]
---
## Problem
Doors, lifts, cars and cameras were drawn at full brightness: a white door shone in a dark corridor.

## Cause
A mesh that moves has no light map. The PC lights it while it runs, and we had no such light.

## Change
The cook adds the lights the level places and writes the sum on the vertices, through the existing vertex light path. No
new shader and no work for the console.

| Question | Answer of the original engine |
|---|---|
| Which light meets which mesh? | a common lighting channel; the art gives a door a channel and two lights of its own |
| With a light environment (`bEnabled`) | `CompositeDynamic` stands for `Dynamic`; strength and direction are taken once, at the middle of the actor, and a wall in between hides the light |
| A light that moves (`PointLightMovable`, the lamp of a lift) | it stays out of that sum: plain channels, and each point is lit by itself |
| Without one | plain channels, and each point is lit by itself |
| The environment has an `AmbientGlow` | linear light from every side, added to the sum; the art can use it in place of a lamp |
| It has neither `bSynthesizePointLight` nor `bSynthesizeSHLight` | only the mean of its light is left (glow, half a sky, a quarter of a lamp), given out like a sky: `mean * (1/2 + 1/2 n.z)` |
| Strength | `(1 - d^2 / r^2) ^ falloff`, cone squared for a spot, times colour (sRGB) and brightness |
| Sky light | upper and lower colour, mixed by the height of the normal |

`movers.tsv` and `lights.tsv` beside the scene list each mesh, its light and the lights. The column `environment` is 0
for none, 1 for a full one and 2 for one that keeps only the mean.

### Streaming zones

A zone swap used to change the vertex light on the same actor. A light or a wall could belong to a
neighbouring level that only one of the two scenes contained. For each mover, use the union of the
levels in all authored zones containing its level. Visit each source map once in its first valid
restore. Use the same ordered sources for lights and shadow tests, including for a single-zone cook.
This keeps unrelated sky lights on reused channels out of the sum. A chapter scene cook therefore
needs the plain packages of the chapter, including the zones outside the requested output set.
A survey can report a failed lighting pass and continue with local lighting for diagnostics only.

### Glow and mean

The left lift of the Office hall was black: its lamp has a brightness of 0, and the art lights the two doors with
`AmbientGlow` (.859 .828 .482). 53 moving meshes of Flight have a glow. The police cars and the lift doors at the end
of Flight also turn both kinds of synthesised light off.

## Why it is safe
Only meshes that move, have no light map and use an opaque or masked material change. Shapes, textures and draws stay.

## Proof
Unit test `me_transfer_moving_door_is_lit_by_its_own_channel`. Captures of the PC game, see the numbers in
[tools/image_check](../../tools/image_check/README.md).

The Mac cook of Flight changed 17 of 429 mover sections between zones before the fix and none after.
`me_scene_flight_mover_vertices_match_across_zones` compares the actual vertex bytes of repeated bound
sections (172,651 vertices across nine zones). `me_scene_mover_neighbours_do_not_count_a_light_twice`
checks shared and unrelated levels. The two PC comparison reports stayed identical, including their
existing exceptions. At camera `r1_door1`, the door of the corridor has 5,489 pixels. Substituting
the old E7 vertex colours in the E6 view turned it black and raised its error from 0.151 to 0.277.
Both zones now use the E6 result. The cameras do not see all affected actors.

Glow and mean, on the pixels that changed, through the grade, mean distance to the PC game at the same camera (0 to 1).
The two office rows also hold the light beams of [the beam rule](rule-light-beams.md):

| Surface | Before | After |
|---|---:|---:|
| Left lift door of the Office hall | 0.916 | 0.061 |
| Security camera on the wall of the office | 0.915 | 0.199 |

The rule for the mean was read from a police car (`car25_90`): three normals and three channels fit glow and sky. Its
mean colour is .20 .19 .29, and .19 .18 .27 on the PC. With the glow alone the image check was red (.163).

## Limits and reuse
- The light is the one of the place where the level puts the mesh. A car that drives from shade to sun keeps its shade.
- Lights switched by a script are read as the level stores them.
- The lift doors at the end of Flight (`M_ElevatorFrame_01`) went from .88 to .48. No picture confirms that number: in
  the PC capture `r1_lift` the lift is open, and the check compares our shut doors with its red back wall.
- The 10% of bounced light of the PC light environment is left out.
- The quarter of a lamp in a mean follows from the average over all directions. Only glow and sky were measured.
