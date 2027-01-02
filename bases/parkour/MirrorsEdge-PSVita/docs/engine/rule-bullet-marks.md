---
title: A shot leaves its mark on the wall, for as long as on the PC
kind: rule
scope: engine
status: host-proven
commits: [6b1f87ea, 4727d050]
files: [src/core/me_decal_marks.h, src/core/me_decal_marks.cpp, src/core/collision.cpp, src/core/level_collision.h, src/core/world.cpp, src/core/natives_engine.cpp, src/vita/me_mark_draw.h, src/vita/me_mark_draw.cpp, src/vita/mark_render.cpp, src/vita/me_main.cpp, tools/me_mark_cook.h, tools/me_cook_characters.cpp, tools/deploy/recipes/cook.sh, tools/deploy/recipes/complete.py]
games: [Mirror's Edge]
---
## Problem
Bullets left nothing on the walls. The scripts asked for a mark at each hit (`TdDecalManager.SpawnImpactDecal`), the engine
kept the component and drew nothing. The list of marks grew without an end.

## Cause
`ADecalManager::TickSpecial` (GOG 0x00fc3940) did nothing here, a `DecalComponent` found no surface when it was attached, and
no program drew one.

## Change
- Place, 0x00fc4ef0: the normal, tangent and binormal of the mark from its rotation, and six planes around it.
- Birth, 0x00fc79a0 with 0x00fc73f0 and 0x00fc72a0. On a mesh, the faces of that mesh that look towards the mark
  (0x01041070) and reach into the six planes (0x00db33f0). On the BSP of a level, the polygon that the shot met. The scripts say which kind
  of thing takes marks: `bProjectOnStaticMeshes`, `bProjectOnBSP`, `bAcceptsDecals`, `bAcceptsDecalsDuringGameplay`.
- End, 0x00fc3940: each tick takes the time from `LifetimeRemaining` of each row. At 0, or when the component lies on nothing,
  the script event `DecalFinished` puts it back into its pool. The script itself holds the limit: `MaxActiveDecals`, 100 in the
  ini of the game, and the oldest goes first. A bullet mark lives 30 s.
- Size, turn and picture come from the scripts and the impact effect of the surface. Nothing is chosen here.
- The PC draws whole faces and its picture ends at the four sides. Here the faces are cut at the four sides, so no pixel is drawn for nothing.
- Drawing: `me_cook_characters --marks` puts the pictures of a chapter on one sheet (`marks.vtex`, 64 texels a mark, and
  `marks.tsv`). All marks are one draw, before the glass. They multiply the frame with the programs of the
  [decals of the levels](rule-decals-from-stored-pieces.md), and are pulled towards the eye in the same way.
- Wood: its materials are cut out and take light. The light on the mark is the light on the plank around it, so the cook writes the
  colour of the mark over the mean colour of the surfaces that leave this impact. It is one more factor on the same sheet, right in any light.
- Glass: its materials add light. They have their own sheet, `shines.vtex` (11 KB). They are drawn after the glass with the program of the
  baked lamps (`tex_add_f`), one draw each, because the light goes with the angle of the eye, (1 - normal x eye) to the power of the material.
  The cook proves that the picture goes with that number, or it leaves the material out.
- Switches: `no_bullet_marks.flag` on the card, or `ME_NO_BULLET_MARKS=1`, gives the old code back. `bullet_marks.txt` with a
  number, or `ME_BULLET_MARKS=30`, sets another limit. `boot.log` says `ME bullet_marks=1 limit=-1`; -1 is the number of the game.

## Why it is safe
A mark changes no collision and no actor. Without `marks.tsv` nothing is drawn and the list of what is not drawn says so.
The two vertex banks are written at the start of the draw job, before it gives the game thread back, as for the crowd.
Changes the game, not played yet.

## Proof
- Against MirrorsEdge.exe (`tools/pc_function_bench`, 4,000 inputs each): `decal_meets` (0x00db33f0) same, bit for bit. `decal_frame`
  (0x00fc4ef0) same, but for at most 6.2e-17 in two axes on one input. With a wrong width of the cut, 1 for .25, `decal_meets` differs on 101 inputs.
- `me_weapon_visual_sp00_disarm_and_fire`: a real shot of the tutorial, through the scripts, puts one mark of two
  faces on a metal thing. 120 marks leave 100. After 29.9 s all 100 are there, after 30.1 s none, and the next one comes from the pool. With a wrong life the case is red.
- `me_decal_marks_*`, five cases without data. The real mark is also drawn from the list with both kinds of picture. With the two
  kinds mixed up, or without the power, the cases are red. `test_release_complete.py`: a package without a sheet of marks is red.
- Cost of the tick: 45,391 host instructions with 100 marks that lie on things, about 0.25 ms on the Vita (COMPUTED). Nothing without marks.
- Cost of the picture, COMPUTED: one draw of at most 4,096 corners, 11 to 14 steps a pixel. A mark 12 units wide covers about 30 x 30
  pixels from 200 units. Memory: 270 KB for the vertices, 350 KB for the sheet. Not measured on the console.

## Limits and reuse
- The colour of a mark in wood is right on a plank of the mean colour, a little too light or dark on another. The reflection in a mark on
  glass is the mean of the picture of the sky, where the PC takes the direction of the eye. See `KNOWN_DIVERGENCES.md`.
- A second pane in front of a mark on glass does not dim it.
- A mark on a thing that moves goes with it. What the PC does there was not read.
- The PC keeps the polygon of the shot (`HitNodeIndex`). Our traces do not say it, so a line of 8 units finds it again.
- Nothing asks for a chapter or a map. Another UE3 game needs its own materials on the sheet.
