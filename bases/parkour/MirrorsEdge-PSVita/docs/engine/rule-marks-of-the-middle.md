---
title: The marks in the middle of the screen are the pictures of the PC
kind: rule
scope: game
status: host-proven
commits: [46f1e76c, 71d7a901]
files: [src/core/me_popup.cpp, src/core/me_popup.h, src/core/me_hud.cpp, src/core/me_ui_pack.h, src/vita/scene_app.cpp, src/vita/me_hud_gxm.cpp, tools/me_cook_ui.cpp, tests/unit/test_me_kismet_graphs.cpp]
games: [Mirror's Edge]
---
## Problem
The middle of the screen had a square of our own. It did not say that the slow time is full, a gun had no mark of its own, and it turned red when
a guard was near, which the PC does not do.

## Cause
The pictures of `TdSPHUD.DrawLivingHUD` were not in the interface pack.

## Change
`me_cook_ui` puts the three pictures of `TdUIResources_InGame` in the pack: the small mark, the one of a full slow time, and the one of a weapon, which is
added to the small one and turns orange for a while after a hit. When a mark shows at all is in rule-interface-reticle.md.

## Why it is safe
With a pack of before the square is drawn as it was.

## Proof
MEASURED on the host. `me_reticle_mark_is_the_one_the_scripts_draw`: `DrawLivingHUD` of the game on a canvas that notes each picture, with and without a weapon, three
levels of the slow time, before and after a hit: the same pictures, places, sizes and colours. Red when the slow time counts as full one unit too late.

## Gain
A correction. Memory: three small pictures.

## Limits and reuse
- Needs a new cook of the interface (`me_ui.pak`).
- The PC draws these pictures pixel for pixel at any size of the screen. Here they take the share that they have at 1280 x 720: a choice.
- Not seen on a console.
