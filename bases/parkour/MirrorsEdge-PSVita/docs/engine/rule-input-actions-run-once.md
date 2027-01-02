---
title: The actions that lock and free the input run once, and a dead player takes no checkpoint
kind: rule
scope: game
status: host-proven
commits: [a470528c, 6798286e, 22cd15e7]
files: [src/core/me_world.cpp, src/core/me_world.h, src/core/me_sp01.cpp, src/core/matinee.cpp]
games: [Mirror's Edge]
---
## Problem
Two actions of the levels did not do what the game does.
- `SeqAct_TdDisablePlayerInput` and `SeqAct_TdEnablePlayerInput` ran their script twice.
- `SeqAct_TdCheckpoint` gave the checkpoint to a player who was dead already.

## Cause
Both are observers of ours that are older than [the common way of the actions](rule-action-handler-of-each-target.md).
- The observer called the script of the two input actions itself. Since c3956917 the common way calls it too.
- The observer of the checkpoint took it without asking. The script asks first: `TdCheckpoint.ShouldDoCheckpoint` refuses a player who is
  dead or torn off.

## Change
- The call of the observer is gone.
- The observer of the checkpoint looks at input 0 only, and asks `ShouldDoCheckpoint` of the game itself.

## Why it is safe
The locks of the input are counters: `IgnoreMoveInput`, `IgnoreLookInput` and `IgnoreButtonInput` add or take 1. The two actions now go the
same way as every other action. The checkpoint asks the script of the game, so no rule is written a second time.

### Cost
One script call for each checkpoint. Not measured.

## Proof
MEASURED on the host by `me_kismet_actions_on_the_player_run_their_handler`, in the flight with its HUD and with the player on the link of the
action, as the maps have her. The columns are the locks of the buttons and of the moves. The program before the change fails 17 checks.

| Step | Before | After |
|---|---|---|
| one Disable, from 0 | 2, 2 | 1, 1 |
| the panel of a load opens and closes on top | 2, 2 | 1, 1 |
| a trigger of Avenue while she is dead | Avenue is taken | Start stays |
| restart after one more Disable | as a restart without it | the same |
| the same trigger alive after the restart | Avenue is taken | Avenue is taken |

Plays of the automatic player before and after the change (seed 1, MEASURED on the host). The whole table of each tick is equal but for the
memory in use, and so are the logs.
- Flight: 13 checkpoints, to its end.
- Edge: 9 checkpoints, to its end. This run has full health in every tick. With real health both programs stop at the same tick, on the third
  death at Rooftop_Action.
- The flight with deaths in the Office: 4 checkpoints. Both programs stop at the same tick there too.

## Limits and reuse
- No place is known where the player sees the double lock: a Disable has its Enable, and two and two end at 0 like one and one (READ).
- The numbers of the PC program are READ from its scripts, not measured in a running game.
- The end of a film does not touch these counters. Their only other users are the training chapter, the panel of a level that loads, the login
  of the player, the reset of her input, the scene of the burning rope and the time trial (READ in all scripts of the game).
