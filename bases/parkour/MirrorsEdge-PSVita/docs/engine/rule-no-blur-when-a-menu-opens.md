---
title: No blur when a menu opens
kind: rule
scope: engine
status: host-proven
commits: [8db5f40d8]
files: [src/core/ui/base.h, src/core/ui/base_scene.cpp, src/vita/me_menu_draw.cpp, src/vita/me_ui_gxm.h, src/host/amr_me_ui.cpp, tools/me_menus_play.cpp, tools/me_route_texts.h]
games: [Mirror's Edge]
---
## Problem
The list of what is missing said that a menu is blurred for an eighth of a second when it opens. `ui::menu_fade` played half of
that effect, its opacity, and the blur waited for a copy of the picture.

## Cause
The effect exists in the packages (`FX_PostProcessUI` with a `TdUIBlurEffect`) and scripts set its amount. It was read from its
pixel program, without asking whether the PC ever draws it.

## Change
`menu_fade` is gone, and nothing takes its place. READ in the PC program and in the scripts, the effect stays off:
- 0x00c1e950 (UISceneClient, slot 0x178) answers whether the open menus want a picture effect of their own. It is the only reader
  of that chain of effects, besides the function that sets it. No direct call to it exists, and no virtual call of that slot on a
  scene client was found.
- The menus are drawn by 0x00c2ffe0 and 0x011e6eb0, which ask nothing and use no chain.
- The switch `WorldInfo.bEnableUIPostProcessing` has no reader in the program. It is false by default and in
  `DefaultHudEffects.ini`; the end of an animation of a menu sets it to false; the functions that would set it to true are called
  by no script of the script packages.

## Why it is safe
MEASURED with the calls of the PC game counted: a menu page drawn for 180 frames at the start of chapter 1, 0 calls of 0x00c1e950 and
0 of 0x012ce1d0, which makes the effect for the renderer. The same in every other run that was counted.

### Cost
None. One walk over the open menus less in a frame.

## Proof
MEASURED on the host with `me_menus_play`: four ways through the main menu (message box, controls, unlocks, difficulty, and back), 40
pictures 1, 2, 3 and 30 updates after a page opens or closes. Before the change no page got darker or brighter in that time, so
`menu_fade` never acted there; the 40 pictures are the same byte for byte after it. The pause and its options were asked for their
fade during 36 updates each, with keys: always 1. The compiler of the console accepts `me_menu_draw.cpp`; no build was made.

## Limits and reuse
The pale picture behind the pause is another rule (`background_pale`) and stays. Another game of the engine can use the chain: 0x00c1e950
is the question to ask there.
