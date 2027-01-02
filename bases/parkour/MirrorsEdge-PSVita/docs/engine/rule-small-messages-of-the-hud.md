---
title: The small messages of the display, bags found, scene to skip, zoom, lesson page
kind: rule
scope: game
status: host-proven
commits: [e3a80a7e, 8afd9b12, 71d7a901]
files: [src/core/me_popup.cpp, src/core/me_popup.h, src/core/me_hud.cpp, src/core/me_hud.h, src/core/me_world.cpp, src/vita/scene_app.cpp, src/vita/me_hud_gxm.cpp, tests/unit/test_me_kismet_graphs.cpp, tests/unit/test_me_fade.cpp]
games: [Mirror's Edge]
---
## Problem
After a bag the player did not see how many were found. During a scene nothing said which button skips it. The hint of the sniper rifle and the one
of the challenges never came.

## Cause
The scripts ran and gave the message to the display (`CallPopUp`, `ActivatePopUp`). The PC shows it in `TdSPHUD.DrawPopUp`, on a canvas. Our display
is drawn by `MeHud`, which did not read these fields.

## Change
- `me_pop_up` reads kind, text and strength, under the conditions of `PostRender`, `DrawHUD`, `DrawLivingHUD` and `DrawPopUp`: one second to come, one to
  go, times the fade of the display. It takes the message away when its time is over, or at the end of a scene, as the script does.
- `me_pop_up_place` gives the places of the PC, which counts in whole pixels: (96, 80) in 1280 x 720, an icon of 32, the button, the text.
- `MeHud` draws them with the letters, buttons and icons that the interface pack already has. The button is SELECT, as on the PS3. The zoom of the
  rifle has no picture for its arrow in the font: the name of the arrow stands before the text.

## Why it is safe
Nothing is drawn while no script asks for a message. The display is built again only when kind, text or strength changes. The scripts read
`PopUpType` nowhere else than in this drawing.

## Proof
MEASURED on the host.
- `me_pop_ups_are_drawn_where_the_scripts_draw_them`: `CallPopUp` and `DrawPopUp` of the game run on a canvas that notes each call, with the letter
  rules of the PC program. Five kinds, two strengths of the display, five ages: 580 pictures and letters, .00002 of a pixel apart at
  most, the same colours, and the texts of the game's own language file. For the zoom only its height is compared.
- `me_pop_up_the_messages_of_the_scripts_reach_the_hud`: in the Flight with the real menus, a bag gives "0/3  (0/30)" and a scene, after
  1.2 seconds, the French text; it goes when she plays again.
- Red with the place one unit off and with the message kept after a scene.

## Gain
The small messages of the PC, in all chapters and at each bag.

## Limits and reuse
- READ in the scripts and the maps: only the training calls the lesson page, and nothing calls the message of an objective. It is drawn if one comes.
- The counts of the bags come from the data stores of the real menus. With the built-in menus the text of a bag is empty, and nothing is drawn.
- A scene that hides the display hides this message too, as on the PC.
- Not seen on a console yet.
