---
title: Take the bodies of the enemies from their templates
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [912c74d7c, c94dcaffe, facc142a0, 394103977, 8472a04e6, 4d08e882c]
files: [src/core/me_sp01.cpp, src/core/me_sp01.h, src/host/me_view_material.h, src/host/me_aircraft.h, src/vita/me_characters.cpp, src/vita/me_characters.h, src/vita/me_sp01_vita.cpp, src/vita/me_sp01_vita.h, tools/me_cook_characters.cpp, tools/deploy/install.py, tools/deploy/recipes/complete.py, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
From chapter 3 on, many enemies had no body on the Vita. The code knew five of them by name. The riot officers, the
snipers, the support gunners, the pursuit officers, Celeste and Jacknife were missing, and so was the riot shield.

## Cause
- The cook and the renderer each held a list of names, made for the Edge and the Flight.
- The visor of the riot officer and the sight of the Barrett M95 have no diffuse picture, so the cook refused them.
- The shield is an item of the inventory. No factory names it, and nothing looked for it.

## Change
- `sp01::template_look` reads body, head and shield from the class defaults of an `AITemplate`. The head counts only
  for the two patrol profiles that the script `TdBotPawn.SetupTemplate` gives one to. The shield is `Mesh3p` of the
  `ShieldClass`.
- `me_cook_characters --bots` writes each body once per pack, whatever the number of templates, and `bodies.list`: body,
  head, file, largest number of men in one zone, shield. The renderer reads this table and holds no name of an enemy.
- **Body rows.** A body that at most three men of a zone wear (`kRareMen`), with lighter levels, does not size all the
  rows. The first row takes its full mesh, and the nearest such man sits there. The others show a lighter level.
- **Shield rows.** Two rows, only in a pack that lists a shield. The mesh has no `AnimTree`, so it keeps the bones of
  its package. It may have no tree runtime at all: in the mall it has none, in the subway it has one.
- The shield actor is hidden like every item, but its mesh belongs to the man who holds it. So `bHidden` of the actor
  stops a weapon and not a shield. Its mesh is in `TdGame`, whose bytes leave after the start: the start keeps them.
- **A material without a picture** (`MeViewMaterial`). The cook runs its graph for the directions of a half sphere and
  writes the mean colour and opacity in one small picture. A node that it does not know is an error, not a guess. A
  translucent material of a body or a shield with nothing in `DiffuseColor` takes the same way.
- `me_cook_characters --check-weapons` is also red when a man of a zone has no body, head or shield in the pack.

## Why it is safe
A pack without `bodies.list` is read with the old file names. The rule adds no work for each frame except the draw of a
man, a weapon or a shield that was missing.

## Proof
- Cook and check of the 40 zones with enemies of chapters 3 to 9: no body, weapon or shield is missing.
- `me_story_every_man_of_the_zone_is_drawn` makes one man of each template at a checkpoint and wants his body, a live
  pose, his weapon and his shield in a row: green at 13 checkpoints, at least one in each of chapters 3 to 9. It is red
  in the mall when a mesh needs a tree runtime.
- A picture of the three enemies of chapter 4, made from the vertices of the renderer.

## Limits and reuse
Nobody has seen these bodies on the console yet.

1. The glass shows the mean of its reflection. On the PC the reflection moves with the eye.
2. No shield lies on the ground, on the PC either: `TdInv_Shield` has `bDropOnDeath` false and no
   `DroppedPickupMesh`, so `InventoryManager.DiscardInventory` destroys it when the man dies or is disarmed.
3. One weapon that several levels export is cooked once for each level: up to 466 KB too much in chapter 9 (computed).
4. Row sizes, in vertices, with 48 bytes each (two streams): 8,689 for each of ten bodies in most chapters, set by
   Celeste of the cut scenes and not by an enemy. The sniper takes one row of 11,045 in chapters 6 and 9, and Jacknife
   puts the others at 9,678 in chapter 9.
