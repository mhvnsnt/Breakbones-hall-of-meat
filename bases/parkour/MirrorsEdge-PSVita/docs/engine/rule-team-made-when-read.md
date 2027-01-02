---
title: The birth of the men answers as on the PC
kind: rule
scope: game
status: host-proven
commits: [33c798f5]
files: [src/core/kismet.cpp, src/core/kismet.h]
games: [Mirror's Edge]
---
## Problem
Three small answers of the factory actions differed from the PC:
- An action that read the variable of a team before the first policeman of that team was born got nothing.
- The first output of a helicopter factory opened with the last helicopter; on the PC it opens with each one.
- A factory without its maker, or without points, never ended when its men were made and not all dead.

## Cause
- `SeqVar_AITeam` (0x0125bd60) makes its team, with its side and name, the first time that anything reads it. Ours made it
  in the factory only.
- 0x0125b970 (policemen) opens the first output with the last man; 0x00e26f30 (all others) with every actor. Ours had one
  rule for both, and opened the first output when no output had the name "Spawned N".
- 0x0125b640 looks at the maker and the points before it counts the dead.

## Change
`ai_team_of` is used by the factory and by every read of the variable. A level that was cleaned up makes no team again.
`actor_factory_publish` has the two rules of the PC; the other game keeps its own. `SpawnedFromKismet` is written by the
script `SpawnedByKismet`, called right after, and no longer by us as well.

This changes the game, and it was not played yet.

## Why it is safe
In the 71 factory actions of the packages read so far, each policeman has his output "Spawned N" and each helicopter
factory makes one: the second and third point change nothing that a player sees there. The first one can.

## Proof
The function of the PC against ours (`tools/pc_function_bench` of `me/bot-pawn-bench`), 4,000 inputs each, same, bit for
bit: `factory_update` (81 of 183 branches: one update, the five steps of a setup, the links), `chopper_made` (38 of 66),
`team_var` (5 of 8), `factory_template` (15 of 20), `physx_gate` (7 of 10). Red before: `factory_update`, `chopper_made`,
`team_var`.

## Limits and reuse
Bench only: no whole level, no console. The points are empty in the bench: the making of the pawn itself is not run.
The setup takes the same number of ticks on both sides, so these functions do not explain why our men are born 4 ticks
earlier than on the PC. The random choice of the point (`PointSelection` 1) is in
[the setup of a factory](rule-factory-bot-setup.md).
Cost: none that can be measured.
