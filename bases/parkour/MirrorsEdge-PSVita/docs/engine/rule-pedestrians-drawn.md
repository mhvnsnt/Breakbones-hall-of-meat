---
title: The pedestrians are drawn, everybody of one mesh in one draw, as a quality setting
kind: rule
scope: engine
status: host-proven
commits: [eb7de91b, 0802c214]
files: [src/vita/me_crowd_draw.cpp, src/vita/me_crowd_draw.h, src/vita/crowd_render.cpp, src/vita/me_sp01_vita.cpp, src/vita/render.cpp, src/vita/scene_app.cpp, src/vita/me_main.cpp, src/core/crowd.cpp, src/core/me_sp01.cpp, tools/me_cook_characters.cpp]
games: [Mirror's Edge]
---
## Problem
With crowd.flag the people of the station, the plaza and the street of the Flight walked, and nobody saw them.

## Cause
No body, no clothes and no picture of them were cooked, and the ten rows of the characters are for guards and cinematics.

## Change
- Cook: `me_cook_characters --crowd DATA OUT ZONE...` reads the crowd spawners: the bodies (13 bones) with
  their lighter level, the clothes at half size (512), the flat shadow, and crowd.list. 230,476 bytes for all zones.
- Clothes: M_PedsMaterial reads one picture at UV / 4 + (UV_V, meshType), times .35. The square of each of the 16 clothes is
  written into the vertices, so all people of a mesh and a level share one draw, and one more for their shadows.
- Pose: a person in view gets one. The tree runs for one second more (performPhysics at 0x00fc0240 is followed by the tick of the components).
- Switches: crowd.flag has the walk and the drawing. crowd_walk_only.flag beside it keeps the walk alone, for a trial.
  On the host ME_CROWD and ME_CROWD_WALK_ONLY. Without crowd.flag no body, clip, picture or buffer is loaded.

- Loading: the bodies and clips are decoded when their level arrives. The station starts its people from a trigger in front of the
  player, and the first of them made that picture 14.7 ms longer. It is 3.1 ms now, for 12 new people at once.
- Chapter 2 has a third body, the construction worker, with a picture of his own. Two things of the cook were wrong for him:
  it refused his 7 vertices that follow two bones, although the draw uses the skinning of the guards, which blends; and it
  did not read `LODMaterialMap`, so his lighter body wore the picture of the shadow. The bodies of the Flight have the same
  order in both levels: their files did not change by a byte.

## Why it is safe
Off by default. Without crowd.list the people are not drawn and the log says so; a broken file of the pack does the same.
The walk does not read the drawing: the hash of all places over the cameras of three zones is the same with and without it.

## Proof
me_sp01_kismet_ai_flight_crowd_drawn: nobody in view gives no pose and no draw; every body is on its person; the clothes
stay in their square; the legs move. With a wrong size of the square it fails.
Walk with and without the drawing, 20 ticks at each PC camera: E7 72d2e5aa44a1e4bc, E8 811b85da12a31606, E0 f45f70f8a8fc0392.
Pictures of the host: MirrorsEdge-Data/reports/crowd-pictures.
crowd_render.cpp has only been checked for types with the headers of the SDK. It has not run on a console.

Who starts the people: me_sp01_kismet_ai_flight_crowd_starts. The station has nobody until the player touches Trigger_1. The plaza has 12,
at the places of a PC record (reports/crowd-pc/ped11-1.actors.tsv). A Stop and a Kill in one frame only stop (0x00fbde44).

## Gain
None, it is a cost. Host: instructions MEASURED on the Mac at the 83 PC cameras. Vita: not measured, COMPUTED with 4.77 ms per million.
A person in view costs about 40,000 instructions: 0.19 ms. About a third is on the game thread, the rest in the render job on two threads.
Along the route of a human player on the PC, with the triggers he touched: 0.34 ms on average in the station and 0.69 ms from the
tunnels to the plaza, at most 2.1 ms in one picture. The walk comes on top. The start of the Flight has no such run: 18 people in view cost 3.1 ms.
Memory with the key on: 864,256 bytes of RAM and 262,144 of video memory for the picture, and at most 430 KB for bodies, clips and poses.

## Limits and reuse
- Nothing tests the walls. At the PC cameras about nine people in ten who are drawn stand behind one. The PC asks the GPU about them.
- The lighter level of the game leaves its square of the clothes, in the original data too.
- 32 detailed bodies at once at most, 64 people. The nearest come first.
- One light for all, as for our guards. The PC lights each person.
