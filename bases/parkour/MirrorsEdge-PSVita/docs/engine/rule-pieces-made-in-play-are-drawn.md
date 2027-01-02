---
title: A loose piece that a level makes is drawn where it lies
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [05ce5fcf3, ceea44724, fc99b6187]
files: [src/core/scene_binding.cpp, src/core/scene_binding.h, src/core/me_level_factories.h, src/core/me_factories.cpp, src/core/me_light.h, tools/me_sp01_cook.cpp, tools/me_path_view.cpp, tools/presence_check/loose_meshes.py, tests/unit/test_me_loose_bodies.cpp]
games: [Mirror's Edge]
---
## Problem
The counterweights of the lift (chapter 6), the wreck of the vents (7), the cover plate that falls (4 and 9) existed, fell and pushed, but nothing drew them.
READ in the packages: 11 pieces in chapters 4, 6, 7 and 9.

## Cause
A scene holds what the packages place. A piece made in play stands in no package, and its mesh is often used by nothing else.

## Change
The way of the cars (rule-kismet-gives-cars-their-body) serves here too, there is no second one:
- The scene cook adds the mesh that a factory of the level names, once for the level, at the place where the action makes it, with the scale of the factory and
  the light of that place. It says `piece ... at x y z`, or `piece left out`.
- `SetStaticMesh` already put each made piece on the list of the actors that wear another mesh. The binding now accepts an actor without a package. It takes the
  mesh from any level of the scene, since the piece stands in the persistent level, which is always shown.
- `me_made_class` says for the game and the cook alike which factories make something. The one of a still mesh makes nothing, so no mesh is asked for it.
- The light of a mesh that moves and whose lighting channels nobody set is the one of the channel `Dynamic` alone. READ: the PC writes it when it attaches
  the component (0x00d321a0); a mesh of an actor that never moves gets `Static`. `me::moving_channels` does it for the movers of the cook. Before, such a
  mesh had no channel and no lamp at all.

## Why it is safe
A scene without such a mesh and a world without a made piece take the same way as before. A scene cooked before leaves the piece unseen, as it was.

## Proof
MEASURED on the host. `me_loose_prop_is_drawn_where_it_lies` runs the factories of chapters 6 and 7 and compares each drawn place with the place of the
actor: 3 meshes, drawn 906 times in 195 ticks, 0 wrong. Red before the change of the binding: drawn 0 times.

Scenes of the zones cooked with this tool: SP04 E11, SP06 E1, SP07 E1, SP09 E3 and E4. In SP07 E1 the three pieces are the only rows of `movers.tsv` that the
rule of the channel changes. The light of each piece at the place where it is made:

| Piece | Lamps with the channel | Light |
| --- | --- | --- |
| Counterweight, chapter 6 | 3 | 0.80 0.72 0.65 |
| Cover plate, chapter 4 | 7 | 0, none of them reaches it |
| Wreck of the vent, chapter 7 (3) | 0 | 0 |
| Wreck of the vent, chapter 9 (3) | 85 | 0, none of them reaches it |
| Cover plate, chapter 9 | 1 | 0, it does not reach it |

So eight of these nine have only the glow of their material. READ: this is what the data asks for. The lamps around them leave the channel `Dynamic` out, the
light environment of `KActorSpawnable` is off in the class, and neither the factory (0x00ee1d40) nor a script turns it on. No picture of the PC was
compared.

## Gain
Eleven pieces are seen.

## Limits and reuse
- Cook the scenes of chapters 4, 6, 7 and 9 again, else nothing changes in the picture.
- The piece keeps the light of the place where it was made while it falls. The PC gives it the light of where it is.
- Not played.
