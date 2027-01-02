---
title: Show the scene in the mirrors of a level
kind: rule
scope: engine
status: host-proven
commits: [11602bf9, 6281baf6, 41d5d014]
files: [src/core/me_mirror.h, tools/me_mirror_material.h, tools/me_diffuse_material.h, tools/me_sp01_cook.cpp, src/vita/render_mirror.cpp, src/vita/render_second.cpp, src/vita/second_view.h, src/vita/npc_cull.h, src/vita/me_scene_material.h, shaders/tex_mirror_f.cg, tools/me_mirror_view.cpp]
games: [Mirror's Edge]
---
## Problem
A level can place an actor that reflects the scene into a texture, and a material that shows the texture where it stands
on the screen. The cook had no value for such a texture, so the surface was a flat grey.

## Cause
The picture does not exist before the frame that shows it: it needs a second view (rule-second-view-of-the-scene).

## Change
**What the PC does (READ).** The actor holds the plane of the mirror. No picture is drawn when the eye is more than 100
units behind the plane, further from the actor than its largest distance, when no surface in the picture shows it, or when
the box of its volume is out of the picture. A rate of 0 means one picture for ever. The picture is lit, without dynamic
shadows, fog or effects, on black, up to the far distance of the actor (10000 when it says nothing).

**The cook.** It finds the reflecting actors of every map, and the materials that read their textures. It works out what the
texture is multiplied by in the material, as an image of its own (`mirrors::part`). It accepts only a material in which the
texture is a factor: sums and products. For the others it prints why, and the surface stays as it was. The surface has two
new looks: `UNDER`, without the mean highlight that stands for the reflection when there is none, and `MIRROR=` with the
numbers of the actor.

**The renderer.** `mirror.flag` turns it on: 480 by 272, or 640 by 368 when the file says `368`. The nearest mirror that
passes the rules of the PC gets the picture. The surface is drawn once more over the frame, at equal depth, and adds
light x factor x picture. A blended surface shows no picture, so none is drawn for it, and it keeps its old look. The characters, the props, the crowd and the vehicles of the level are in the picture, with the
vertices, light and materials of the scene. For that, `Frustum::mirror` keeps the pose of who is seen only in the mirror.

## Why it is safe
Without the flag there is no memory, no picture and no draw, and the surface keeps its old look. Without a mirror in
sight, a frustum is what it was. No name of a map or material is in the code: the actor and the material say it all.

## Proof
The monitor of Factory Arena needs `--screens`. Without the decoded movie the graph stops at a non-2D texture.
With frames from `Factory_Arena.upk`, the E5 cook gave `MI_ArenaComputerReflection_01` both a 303-frame film
and a mirror. Three synthetic host cameras facing the plane from 60, 120 and 240 units away changed 47,452,
14,008 and 3,869 pixels with the mirror on at 272 lines. This checks the first frame, without a PC comparison.

Host only, by `me_mirror_view`: seven pictures of the PC at the end of The Edge against ours, with the camera, exposure
and grade of the PC. Error is the mean colour error over the surface, likeness the correlation of its pixels.

| PC frame | error off | error 272 | error 368 | likeness off | likeness 272 | likeness 368 |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1176 | .382 | .206 | .208 | -.003 | .503 | .476 |
| 1192 | .414 | .135 | .132 | .225 | .728 | .727 |
| 1224 | .394 | .173 | .172 | .204 | .603 | .587 |
| 1272 | .389 | .164 | .162 | .223 | .657 | .647 |
| 1304 | .362 | .159 | .156 | .279 | .731 | .726 |
| 1336 | .312 | .228 | .231 | .198 | .323 | .309 |
| 1368 | .309 | .229 | .232 | -.017 | .305 | .294 |

These pictures have no people in them: the host tool draws only the level.
`me_mirror_*` test the text, the rules of distance and side, and the factor. `npc_frustum_keeps_what_a_mirror_shows`
compares 4000 spheres with the definition of a mirror. All files compile for the Vita. No console run yet.

**Cost (counted on the host, the same seven pictures).** 480 by 272: 257 to 285 draws, 69,715 to 74,196 triangles.
640 by 368: 273 to 306 draws, 74,721 to 80,197 triangles. The scene itself has 273 to 605 draws and 75,000 to 174,000
triangles there. The surface covers 40 to 99 % of the screen. The streamed list holds 196,608 indices. The most seen is 140,745.
For a fixed scene of 196,609 to 294,912 indices the list holds the whole scene. This keeps the
[menu water](rule-water-behind-the-menu.md) complete when even the coarsest level exceeds the usual limit.
Computed on the GPU, not measured: +5.4 ms and +7.5 ms while the mirror shows. The processor cost (the walk of the
clusters, the draws, the poses of who is seen only in the mirror) is not measured. That is why the flag is off.

## Limits and reuse
- What the mirror adds is about 1.6 times as bright as on the PC (the PC has .60 to .63 of it, the same in all channels
  and pictures). The cause is not known: the normal map is flat, and surfaces beside the mirror match. No factor hides it.
- The highlight of the sun on the glass is not drawn while the mirror shows.
- One picture for all mirrors: with two in sight, only the nearest shows.
- A surface lit by its vertices gets no baked light on the picture.
- The body of the player in first person has no pose for the mirror. In a film the player is a character of the level.
- Particles, flares and marks are not in the picture.
- Someone who comes into view only in the mirror appears one or two pictures late.
