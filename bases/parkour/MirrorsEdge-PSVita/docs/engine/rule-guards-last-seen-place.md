---
title: The squad looks for her on the ground, not at a place in the air
kind: rule
scope: game
status: host-proven
commits: [559436de]
files: [src/core/me_ai.cpp, src/core/me_ai.h, src/core/me_player.cpp, src/core/me_sp01.cpp]
games: [Mirror's Edge]
---
## Problem
Policemen who noticed, heard or touched her while she jumped, climbed or crossed an obstacle ran to her place in the air. The
rules of the memory of the squad were missing.

## Cause
`SetLastSeenLocation` (0x01248940) was two short pieces here: one for the scripts that wrote her place as it is, one for the tick.
The PC has one function for both:
- once in a tick for the whole squad;
- she walks: her place. She falls: the floor up to 350 below her, plus 80;
- no floor, or a move that crosses something (22 values of `MovementState`): the end of the nearest move node, within 700, that she
  is heading for;
- else the last place but one, never twice in a row.

Read beside it:
- `GetNumberOfFriendsWithinRadius2D` (0x012466e0) goes through the controllers of the manager that have a pawn. It does not ask for
  their health.
- `AITeam.AddMember` (0x0122cb10) tells the controller and itself also when he is a member already.
- the shared index of the turns to look for her (0x012474b0) is put back in range and kept.

## Change
`me_set_last_seen` is that function, for the scripts and for the tick. The three others follow the PC.

## Why it is safe
One ray and at most one walk over the nodes, the first only while she is in the air, the second only once until she is on the ground.

## Proof
PC function bench, inputs that differ in the range of the game, before and after: `last_seen` 4290 of 4290 and 0 (the case always
gives a place, which the PC ignores when there is an enemy), `friends` 1557 and 0, `team_member` 4000 and 0, `bot_sight` 1120 and 0.

Older test changed: `me_sp01_td_factory_reuses_pawn_controller_and_inventory` expected that a second `AddMember` of the same man
does nothing. 0x0122cb10 tells him again, and his script `OnNewTeam` then leaves the team and joins it, so the list still has 2
men. Proven by the function and the script, not by a recording.

## Limits and reuse
The list of nodes stands for the octree of the PC: two nodes at the same distance could come in another order. No whole game was
played with it.
