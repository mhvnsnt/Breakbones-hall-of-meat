---
title: A flight route and a replay of the pad never write in the save of the player
kind: rule
scope: engine
status: host-proven
commits: [43c6f91f]
files: [src/core/me_save.h, src/core/me_save.cpp, src/vita/me_main.cpp, tests/unit/test_me_save_hud.cpp]
games: [Mirror's Edge]
---
## Problem
Found by a review. With the menus of the game on, a run that plays by itself would have written its checkpoints and settings over the save of
the player.

## Cause
Our own menus got the folder of the run: one of its own for a route, none for a replay. The menus of the game always got that of the player.
The choice stood at each call.

## Change
- `me_save_folder` chooses once, when the program knows what runs. Everything after it uses that folder.
- An empty folder saves nothing: `save_me_profile_later` and `save_me_settings_later` ignore it, `load_me_settings` finds nothing there.

## Why it is safe
A normal start keeps its folder. A route already saved in its own one.

## Proof
`me_save_an_automatic_run_never_reaches_the_save_of_the_player`: the three folders, and no step on the card for an empty one. Red without the
guards.

## Limits and reuse
Not run on a console. A new kind of automatic run takes its folder in the same place.
