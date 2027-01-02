---
title: A sequence action calls the handler of each of its targets
kind: rule
scope: game
status: host-proven
commits: [c3956917, e137ad89, 5aca4a58, a7ed5f1a, 3d475ef91]
files: [src/core/kismet.cpp, src/core/kismet.h, src/core/natives_engine.cpp, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
The switches of the levels did almost nothing. Smoke, steam, leaves, lights, wind, volumes, sounds and lens flares that a
level turns on or off kept the state of the map file. The same was true for the clothes of the people in the street, the
speed of the helicopter, the switch for reaction time, and the failure of the player that a level asks for. No line in the
log said it.

## Cause
In the original one common piece of native code (00e12820) takes each target of an action and calls the function
`On<action>` that the script of the target has. A pawn without it hands over to its controller, and a controller to its pawn.

Ours had this common way, but only for the classes of a list. An action outside the list went to a branch of its own. For
`SeqAct_Toggle` that branch called the handler of three classes only, two of them of the other game. Other actions had no
branch at all: they said "is not simulated" and skipped their targets.

## Change
- Twelve more actions take the common way: `Toggle`, `SetSkeletalMesh`, `SetParticleSysParam`, `PlayFaceFXAnim`,
  `ForceFeedback`, `TdPlayerFail`, `TdDisableReactionTime`, `TdEnableReactionTime`, `TdPauseTimer`, `TdFallOnBack`,
  `SetHeliSpeed`, `AISetSniperBlindAimSpot`.
- `Toggle` first does its own part (00e1c7d0): each linked `Bool` becomes true, false or its opposite, by the input that is
  active. Each linked event is switched the same way and gets `Toggled`. Before, all three inputs made the opposite.
- An action without native code of ours calls the handlers too, and leaves one line in the list of missing native code.
- A target that is skipped, as on the PC, leaves one line for each pair of action and class.
- `LensFlareComponent.SetIsActive` keeps its state. Lens flares are still not drawn.

- `SkeletalMeshComponent.PlayFaceFXAnim` exists. The handler of the action asks for it since the common way calls it, also in the training
  level, and the missing native ended a strict run there. It moves the face since [the sheet of the faces](rule-face-clips.md).

## Why it is safe
The other game keeps its branch and its list. The conditions of the call are those of the original: the switch of the action
for handlers, one parameter, and a parameter of the class of the action.

This changes the game, not only the picture: volumes, blocking actors, wind, failure and reaction time now obey the level.

## Proof
- `me_campaign_player_fail_returns_to_the_live_checkpoint` activates input zero on all 19 placed
  `SeqAct_TdPlayerFail` actions in 12 packages across chapters 2 and 4 through 9. Each keeps its own target links.
  The PC controller script requests a 0.1 s black fade and a one-shot 0.2 s timer. At 30 Hz on the host each
  action called its handler once, killed the pawn on tick 7 and restored a live pawn at the same checkpoint on
  tick 11, still alive ten ticks later. This exercises the action through reload. It does not drive each upstream hazard.
- `me_campaign_disarm_retry_from_save` drives the chapter 4 fight by pad. On `127e41f68` one missed window
  and one death led to a successful retry on tick 1742. The next checkpoint arrived on tick 3554 and the
  player walked 111 units under pad control.
- `tools/kismet_bench/graphs.py` runs random level sequences in the original program and in ours: `Toggle` and the common part
  ran more than 100,000 times with real actors of the maps as targets, and all agree.
- `me_kismet_each_linked_target_runs_its_handler`: on every map of all chapters each linked target runs its handler. Before the
  change none of 1,815 did. `me_kismet_actions_on_the_player_run_their_handler`: the actions on the player.

- `me_training_sp00_combat_from_checkpoint` ends again since `PlayFaceFXAnim` answers. The face itself has [its own proof](rule-face-clips.md).

## Limits and reuse
Three actions could not be shown on a map, because their targets are made while the game runs: `SetHeliSpeed`,
`PlayFaceFXAnim`, `AISetSniperBlindAimSpot`. These still lack their own native part: `SeqAct_DelaySwitch`,
`SeqAct_CauseDamageRadial`, `SeqAct_ForceMaterialMipsResident`. The original runs its native
part before the script function `Activated`, ours after it. No effect of this was looked for. The common way fits every UE3 game.

Cost: not measured on the console. Emitters that never ran now run. Computed from the files: one trigger near the office can start
13 emitters at once, and the heaviest one asks for 17,563 particles. Our simulation stops at 1,024 sprites and 32 mesh
pieces for each emitter.
