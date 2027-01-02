---
title: A sniper aims with a point that searches, comes back and calibrates
kind: rule
scope: game
status: host-proven
commits: [387d6e32]
files: [src/core/me_ai.cpp, src/core/me_parkour.cpp, src/core/me_parkour.h, tools/pc_function_bench/cases_td.py, tools/pc_function_bench/host.cpp]
games: [Mirror's Edge]
---
## Problem
The aim of a sniper did nothing. `TdAimBotSniper.Tick`, `ResetAiming`, `GetTargetPos` and `UpdateBlindPos` had no native in ours,
and the tick of a policeman moved the aim of `TdAimBot` only. His point stayed at the origin of the map, and
`bPullTrigger`, which lets him shoot, was never set.

## Cause
Nobody had written it. The first chapters have no sniper.

## Change
`tick_sniper_aim`, after 0x012539a0 and the functions that it calls:

| State | What the point does |
|---|---|
| 1, he does not see her | goes at 160 units a second to a place that swings around the last place where he saw her (0x01252b50), or around the node that Kismet gives |
| 2, he has found her | goes to her neck, 25 units lower, at `HomingInOnTargetSpeed` |
| 0, he is on her | stays at `AimOffset` from her and closes in while `CalibrateTime` grows. Her moves slow that down or start it again |

- 0x01252980 pulls the trigger when he has calibrated. With `TriggerBotAccuracy` below 1 he takes a chance five times a second.
- 0x01252aa0 swings the place from side to side.
- He loses her after `LoseTargetTime` out of sight.
- `CheckFireCondition` asks for the target area before the template, as 0x011eaf50 does.

## Why it is safe
Only an `AimBot` of the class `TdAimBotSniper` reaches the new code. The aim of the other policemen keeps its path.

## Proof
`bench.py sniper_reset sniper_target sniper_blind_point sniper_tick sniper_fires_at_area sniper_spot`. The first two and the last two are the same
bit for bit. The tick takes the same branches on 16000 inputs. The point differs by 0.012 units at most, because one
step of a rotation moves it by 0.03 at 300 units and the bench guesses `rsqrtss` on a Mac. None of the four natives can run on the
engine before this change.

## Gain
A correction. The cost of a tick is not measured. A level holds two or three snipers.

## Limits and reuse
Changes the game, not played yet. Snipers stand in Boat_Deck, Factory_Roof, Scraper_Roof and Convoy_Chase. In state 0 the PC reads the
enemy without asking, also when he aims at an area. Ours leaves the point where it is when there is no enemy.
