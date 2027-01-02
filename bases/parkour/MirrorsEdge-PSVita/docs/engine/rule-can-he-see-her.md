---
title: A script asks a guard whether he can see her
kind: rule
scope: game
status: host-proven
commits: [095c0dbb]
files: [src/core/me_ai.cpp, src/core/me_ai.h, tools/pc_function_bench/cases_td.py]
games: [Mirror's Edge]
---

## Problem

When she turns in the air near a guard who has her as his enemy, the script TdMove_180TurnInAir.HandleMoveAction calls
Controller.CanSee. The function did not exist here: the script stopped at that line with an error. The turn itself had
already started, so a player loses only the event that the game counts for such a turn.

## Cause

No other script calls it, and our guards look for her through another function (0x011eab60).

## Change

`Engine.Controller.CanSee` (0x00fa2eb0) asks two things of a policeman. `me_bot_may_see` (0x011e8850): is she his
enemy already, or near enough (SightRadius) and in front of him (PeripheralVision). Then the lines of sight
(0x011ebaa0), which existed.

## Why it is safe

One new native. Nothing that ran before calls it.

## Proof

MEASURED: the case `sight_cone` of the function bench, 4000 inputs, same bit for bit. The lines of sight have their own
case. READ: the caller. NOT PROVEN: no run of the script itself.

## Gain

None in time.

## Limits and reuse

Only for a TdAIController, the only one that the script asks.
