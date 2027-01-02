---
title: The hint windows of the levels open with the real menus, and the automatic player closes them
kind: rule
scope: engine
status: host-proven
commits: [e3c70806]
files: [src/core/me_menus.cpp, src/core/me_menus.h, src/automation/menu_hint.h, src/vita/scene_app.cpp, tools/me_route_menus.h]
games: [Mirror's Edge]
---
## Problem
On the PC a window "GAME PAUSED / HINT" stops the game near News_Chopper. Our whole-route runs walked through without a stop.

## Cause
Those runs play without the real menus, and there `InstantOpenScene` answers that no scene opened. With the real menus the
window was already right. But the automatic player did not know it: on the console it would have stood in front of it for ever,
on the host the game went on behind it.

### The rule of the PC
READ in the scripts of TdGame. The operation `SeqAct_TdTriggerSplashHint` of a map opens the scene `TdSplashHint` of
`TdHUDContent`. It does nothing in a time trial or a level race, at the hard difficulty (setting 252 is 2), or when the bit of
this hint is set in the profile (setting 1300). The scene sets the bit when it opens. The bit reaches the disk with the next
save of the profile (a checkpoint, the options), so a player who leaves before it sees the hint again.
Cross, Enter or the key of the menu closes it. There is no setting that turns the hints off.

All the places, from the 679 maps and the other packages of the game (READ):

| Hint | Map | What fires it |
|---|---|---|
| 5 red objects | Tutorial_p | a movement challenge is completed |
| 7 moves and attacks together | Tutorial_p | a movement challenge is completed |
| 2 bags | Edge_p | a trigger, by way of the count of a statistic |
| 1 get away from hostiles | Edge_Pt2_Spt | a trigger |
| 3 enemies marked red | Edge_Pt2_Spt | two trigger volumes and a gate |
| 6 buttons of a lift | Escape_Intro_Spt | a trigger volume |
| 4 where to look when stuck | Escape_p | the end of the fade after the levels have loaded |

## Change
`MeMenus::hint_open` says that such a window is on top. `HintReader` leaves it for 30 frames, then presses Cross. The automatic
player uses it on the console and, with `ME_ROUTE_MENUS`, on the host. The route gets no tick while the menus pause the game.

## Why it is safe
A player's program has no automatic player, so nothing changes for the player. Without real menus nothing is asked.

## Proof
MEASURED, `tests/test_me_route_hint.py`: from News_Chopper the three windows of the Edge open by their own triggers (ticks 601,
904 and 2706), the game is paused each time, and the player closes each. The program before this change reports none.
MEASURED, `tests/test_me_menus_play.py`: the operation fired by hand in the Edge and in the training: open, paused, closed; not
opened again by a second program after a save of the profile.

## Limits and reuse
The operations of Flight and the triggers of the training were not walked on the host. Nothing was seen on the console.
The pictures `splash01` to `splash07` are in `TdGame` and in the persistent maps, and in the pack of `me_cook_menus`.
