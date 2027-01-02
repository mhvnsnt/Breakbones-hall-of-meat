---
title: The pause menu refuses the restart only while a lift holds the player, not whenever the PC does
kind: rule
scope: game
status: host-proven
commits: [3a575721, cfe21ab0]
files: [src/core/me_sp01.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
A restart from the menu during the second lift of Flight, while the next level loads, left the player unable to change
move: she ran, but could not barge the first door. Only another restart or a death freed her.

## Cause
The lift holds the player (`TdPlayerPawn.OnTdInElevator` clears `bAllowMoveChange`) and lets go at the second of two
events: the ride is over, the next level is there. A restart starts the ride again but does not stop the load. The
events then come in the wrong number, and the last one holds the player with nothing left to let go.

The PC has the same fault. Its menu hides it: no restart while the level script sets `bDisableLoadFromLastCheckpoint` or
a level loads (`TdUIScene_SPPause.PostInitialize`, `IsStreamingLevels` 0x0129E780).

## Change
**A deliberate difference from the PC.** The entry is left out only while the script forbids the restart and a lift holds
the player. `TdInElevator` is the only action that sets `bAllowMoveChange`.

The reason is the loading time. The script sets the flag until the next level is there: in the second lift 31 s on the PC,
60 s on the console. One route of Flight, with the loading times of the console simulated:

| Rule | Entry refused | Where |
|---|---|---|
| PC | 27.0 % of the route | 6 places |
| Now | 15.1 % | the two lifts, 41 s and 54 s |

## Why it is safe
A restart was forced during the wait in each place, with the loading times of the console:

| Place | Moments tried | Result |
|---|---|---|
| Office, after the cutscene | 4 | Plaza |
| After the Office | 3 | Plaza |
| The landing after the slope | 3 | Plaza |
| Tunnels of the Plaza | 3 | Plaza |
| First lift, held | 4 | Plaza 3 times; once the lift had left without the player |
| Second lift, not held yet | 7 | Plaza, up to the last tick before the lift holds the player |
| Second lift, held | 6 | held for good once; five times a fall below the level, a death, then the Plaza |

## Proof
- `me_flight_menu_offers_no_restart_while_the_lift_holds_the_player`: refused in all of its 2,420 ticks, offered before and
  after. Red with the menu before 3a575721 (refused in none) and with the PC rule (refused in the cabin already).
- `me_flight_menu_frees_a_player_whom_the_lift_holds_for_good`: the restart is offered while the level loads, and it frees
  the player. Red with the PC rule.
- `me_flight_menu_offers_the_restart_at_every_checkpoint`.
- `me_flight_quit_and_continue_free_a_player_whom_the_lift_holds_for_good`: held for good, the save is at Avenue. A new
  session there puts her in the cabin, the lift goes up again, and she walks out and jumps, also with a slow load.

PC recordings of the ride at 30 steps a second. Frame 0 is the button; "held" is `bAllowMoveChange` 0.

| What happens | Loading ends | After it |
|---|---|---|
| Nothing | 725 | free, restart allowed again |
| Death at 20 | 723 | held, still so 238 frames later |
| Restart forced at 184, without the menu | 650 | held, still so 191 frames later |
| Death at 300, once the lift is up and the level loads | - | free, but the roof has not come 1,460 frames later |

## Limits and reuse
- Since the rule [a restart in a lift](rule-restart-in-a-lift.md), a death or a restart in a lift does no harm. The tables
  above were measured before it. Without that rule, as on the PC, only Quit, then Continue, frees her in the real menus, which
  have no restart (owner, 24 Dec 2026: the pause stays as on the PC).
- The script clears its flag in the tick in which the lift lets go. Until 24 December we had one free tick between the two, and
  this sheet said that the PC has it too. That was wrong. The end of the exchange clears the flag (`Escape_p`) and calls the
  remote event that lets the lift go (`Escape_R1-St1_Spt`). On the PC a loaded level hangs its sequence into the one of the first
  level (0x00b84e51), and the tick of a sequence (0x00e12300) runs its own actions first, then the sequences inside it. So the
  event is heard in the same tick (READ in the code, no recording of that tick). 4cd47ad4 brought that order;
  `ME_OLD_KISMET=1` shows the free tick again (2,421 of 2,422, MEASURED 25 December).
- The script of the PC greys the entry when it is refused, but the pause of the story in the PC files
  (`TdUI_InGame.TdSPPause`) has no such button: only resume, options and quit (READ in every interface package). The entry
  of the home-made menu is an addition of the port, and the real menus do not have it.
- The training has another pause menu and is unchanged.
