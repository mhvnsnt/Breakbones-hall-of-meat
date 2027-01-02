---
title: A restart in a lift ends the script of the lift and brings the levels of its checkpoint
kind: rule
scope: game
status: proposed
commits: [e86c734c, 5c9c667d]
files: [src/core/me_sp01.cpp, src/core/me_sp01.h, src/core/kismet.cpp, src/core/kismet.h, tests/unit/test_me_sp01_vita.cpp, tests/unit/test_me_kismet_handlers.cpp]
games: [Mirror's Edge]
---
## Problem
A death or a restart in the second lift of Flight, while the next levels are on their way, ended badly: the player
could not change move for good, or she fell below the level and died again. The menus of the PC have no restart in the pause, so
only Quit, then Continue, freed her. In the first lift, a restart right after the
button sent the lift away without her.

## Cause
A lift holds the player (`SeqAct_TdInElevator`) and lets go at the second of two events: the ride is over, the levels
are there. The buttons are in a script level, the exchange of the levels is in the persistent level.

A restart loads the script levels again and calls `Sequence.Reset`. That stops the Matinees. It does not stop a
`SeqAct_Delay`, a `SeqAct_MultiLevelStreaming` or an impulse that waits in the persistent level, so the exchange goes on.
At the same time the event of the checkpoint starts the ride as if the levels were there, and counts that as the first
event. Then:
- The ride ends, the lift lets go, the exchange ends and holds her a second time. Nothing is left to let go.
- Or the exchange ends during the new ride: the lift lets go half way up, or its floor leaves.

The PC has the same fault, see the recordings in [the menu rule](rule-menu-restart-refused.md).

## Change
**A deliberate difference from the PC, asked by the owner.** When the last word of the lift scripts is "hold", a death or
a restart does three things before the ordinary reset:
1. `Kismet::end_persistent_work` ends the timers and level exchanges of the persistent level, and takes back its
   impulses and the events that wait for the next tick. The input of an action that waited is cleared with it, or the next
   activation would find two. The Stop that the reset has set on a Matinee stays: it ends the Matinee.
2. If the script has not asked for all levels of the checkpoint yet, the levels that the checkpoint does not name leave and
   the ones that it names come. That is the set of Continue. Otherwise the levels stay as they are. A level that was only
   asked for leaves with its request, nothing waits for it.
3. The world waits for them in slices, as it already does for a level that a respawn misses (`hold_for_levels`).
   When nothing is left to wait for, the new start comes in the same tick, before the old world plays on.

The session listens to the action, not to the pawn. A lift that starts after a death finds no pawn to hold, but its script
runs all the same.

Off switch, for a comparison on the host: `ME_LIFT_RESTART_OFF=1`, the behaviour of the PC.

A restart outside a lift is unchanged. There the exchange has to go on: the trigger that started it is behind the player
and would not start it again.

## Why it is safe
- In Flight only the two lifts reach the new code. `SeqAct_TdInElevator` is the only action that holds the player.
- After it the world is that of an ordinary restart at the same checkpoint: see the comparison below.
- What is already loaded for the checkpoint stays, so the wait only covers the rest.

## Proof
The figures of this section were measured on 23 December on the branch me/lift-death (e86c734c, b90a67a2). That branch was
forgotten in the merges. The port to the build of 25 December has the same code, and the queue of waiting events that Kismet got
in between.
The unit cases below ran on the port on 25 December and pass. **The 52 forced deaths have not run on it.**

One route of Flight from Start to the Plaza, with the loading times of the console simulated and one forced death or
restart. A program compares the first ticks after the new start, and the tick where the lift lets go, with an ordinary
restart at the same checkpoint: health, weapon, script flags, visible levels, and the place and collision of every actor
(up to 4,096).

| Lift | Held, in ticks of 1/30 s | Deaths | Restarts | Result |
|---|---|---|---|---|
| First | 2246 to 3475 | 13 | 13 | all at the Plaza with that one death; 23 the same world, 3 without `Escape_Intro-Off_Aud` |
| Second | 14347 to 15964 | 13 | 13 | all at the Plaza with that one death; 26 the same world |
| Up to 67 ticks before | - | 3 | - | the same |

Both series have the first two and the last two held ticks, and the ticks around each step of the script.
`Escape_Intro-Off_Aud` is one reverb volume in the shaft. Continue at that checkpoint does not have it either.

Restarts at the other places where the script forbids one (Office_AfterCS, After_Office, Chase_SoftLanding,
01bPlaza_Tunnels, two moments each): the same rows as before.

Unit tests, all with slow levels: `me_flight_lift_lets_go_after_a_restart_on_its_first_tick`,
`..._after_a_death_while_it_loads`, `..._after_a_restart_while_it_loads`, `..._after_a_restart_on_its_last_tick` and
`me_flight_first_lift_lets_go_after_a_restart_on_its_first_tick`. All five fail without the change.
`me_flight_first_lift_lets_go_after_a_death_while_it_loads` passes both ways and guards a place that worked.

A review found two faults in the port, the input that stayed and the tick of the old world. Each has a case, on the port only:
`me_kismet_ended_work_leaves_no_input_behind` and `me_flight_lift_restart_leaves_no_tick_to_the_old_world`. Both fail without
their repair, and the first one also when the Stop of the reset is cleared with the rest. The second case makes its moment by hand: one level asked for and not there, one level of the checkpoint about to leave.
The ride of Flight does not pass through it in the case.

Routes without a death, seeds 1 to 5: the same rows as before.

## Limits and reuse

- `ME_ROUTE_BREAK="d2350"` of `me_auto_player` makes a death (`r2350` a restart) before that tick in any route, `h0` names
  the ticks in which a script holds her, and `tools/world_after_break.py` compares the worlds after the new start.
- The player waits at the restart instead of in the lift: at most 1,264 ticks, 42 s with the simulated loading times, when
  she dies at the start of the second lift. The lift itself holds her for 54 s there. Not measured on the console.
- The menu still leaves the restart out while a lift holds the player. That is no longer needed.
- After a restart in the second lift the game does not award the checkpoint "Avenue", as after Continue there. The next
  death starts in the lift again.
- Any chapter with `SeqAct_TdInElevator` gets the same rule. Only Flight was played. Counted in the packages, levels that a story
  map streams, two in chapter 1 and 14 scripts in 13 levels later:

| Chapter | Level with a lift script |
|---|---|
| 2 | Stormdrain_StdE-Out_slc_Spt, Stormdrain_boss_Slc_spt |
| 3 | Cranes_Roof-Plaza_Spt |
| 4 | none |
| 5 | Mall_R1_Spt, Mall_R2-Mall_Slc_Spt |
| 6 | Factory_Arena_Spt (two), Factory_Arena-Pursu_Spt |
| 7 | Boat_Cont-PDeck_Spt |
| 8 | Convoy_Roof-Conv_slc_Spt, Convoy_Conv-Snipe_Slc_Spt |
| 9 | Scraper_Deck-Lobby_Spt, Scraper_Lobby-Shaft_Spt, Scraper_Roof-Mill_Spt |

- In the persistent map of every one of them the only actions that last are `SeqAct_Delay`, `SeqAct_MultiLevelStreaming` and, in
  the Mall, `SeqAct_Interp`, which the reset stops.
