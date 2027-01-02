---
title: Loops over the controllers and the pawns meet the newest first
kind: rule
scope: engine
status: host-proven
commits: [2c937049]
files: [src/core/world.cpp, src/core/world.h, src/core/natives_engine.cpp, src/core/me_helicopter_route.cpp, src/core/audio_runtime.cpp]
games: [Mirror's Edge]
---
## Problem
A script that takes the first guard that fits took the oldest one, the PC takes the newest: the friend who answers a
voice (`TdAIVoiceOverManager.FindFriendWithVoice`) and the shield bearer a team follows (`AITeam.GetShieldMasterAll`).
All other loops over the controllers told them of an event in the opposite order.

## Cause
Ours walked the actors in the order of their arrival. On the PC `WorldInfo.ControllerList` and `PawnList` are chains, and
each newcomer goes in front (0x00b83040, 0x00b85420).

## Change
`World::controller_list` and `World::pawn_list` give the chain as it stands. `AllControllers` (0x00eef040), `AllPawns`
(0x00eef2d0), the noise a guard hears (0x00f2eb70), `PickTarget` (0x00fa54d0), the user of a flying anchor (0x00fb1da0)
and the guard who speaks a level sound (0x01259a60) read it. After its last turn a loop over actors, controllers or
pawns leaves its variable at None, as on the PC (0x00ef3860).

## Why it is safe
Who joins during a walk is not met, who dies during it is left out, as on the PC. With one guard nothing changes. The
player is the first controller of a game, so loops that look for the player end at the same one.

## Proof
The chain and the loops are read in the PC program. `me_the_newest_controller_comes_first`: of three guards near enough
the last to arrive answers, then the one before when he is too far or gone. Not played.

`world_actor_iterators_real_packages` wanted the last actor in the variable after the loop. It wants None now, by the same PC
function. The case needs the data of the other game and was not run after the change.

## Limits and reuse
Every UE3 game of that time has these chains. `AllNavigationPoints` still walks the actors.
