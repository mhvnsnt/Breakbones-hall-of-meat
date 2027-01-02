---
title: The levels of a checkpoint are a set
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [cc5076ab]
files: [src/core/me_sp01.cpp]
games: [Mirror's Edge]
---
## Problem
Zone E6 of Subway_p did not cook: `invalid checkpoint level`. The same check would have stopped the
game at that checkpoint.

## Cause
`sp01::restore_levels` refused a level that a checkpoint names twice. The chapters written by hand
have no such checkpoint, so nothing showed it.

## Change
A level named twice counts once. An empty entry is still an error.

## Why it is safe
The result is ordered by `WorldInfo.StreamingLevels`, so a repeat cannot change it.

## Proof
The packages of the game: checkpoints `ren-renco_slc` and `Renovation_Fight` of Subway_p,
`Conveyor_puzzle` of Factory_p, `Server_room` and `subway_roof-mill` of Scraper_p, and the
`SeqAct_StreamingZone` of each, name one or two levels twice. `tools/me_campaign_survey.py` cooks
these zones after the change.

## Gain
Not a speed change.

## Limits and reuse
Lists of levels in unload actions repeat too (Stormdrain_p). Treat every list of streamed levels in
the data as a set.
