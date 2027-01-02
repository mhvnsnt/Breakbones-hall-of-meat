---
title: A Stop sent to a sound action that has ended still goes on to the next action
kind: rule
scope: engine
status: host-proven
commits: [29985a3f]
files: [src/core/kismet.cpp, src/core/kismet.h, tests/unit/test_me_kismet_graphs.cpp, tools/kismet_bench/graphs.py]
games: [Mirror's Edge]
---
## Problem
A line of a talk could stay away. The level sends Stop to the line before, and starts the next one from its output
`Stopped`. When the line before had ended by itself, ours was silent and sent nothing.

## Cause
Ours took a Stop of an ended action for a mere silence. On the PC any impulse starts the action
(`USeqAct_PlaySound::Activated` 0x00e27ea0, `USeqAct_TdPlaySound::Activated` 0x0125c030): `Out` fires, then its first step
(0x00e282e0) sees the Stop and ends it, and `DeActivated` (0x00e08990) fires `Stopped`.

## Change
- A Stop starts an action that has ended: `Out` and `Stopped` in the same step.
- Play and Stop in one step on a running action: Play wins, the Stop is lost.
- A sound played again by its own step loses no time in that step.
- An action without a sound leaves its clock alone.

## Why it is safe
- A Stop of a running action, and a Play, do what they did, but for one step of time.
- Of 105 sound actions with a Stop in the maps, 16 have an output that leads on: in `Subway_FanP`, `Escape_Intro-Off`,
  `Escape_R1-St1`, `Cranes_Roof-Plaza`, `Scraper_Out-Deck`, `Convoy_Chase`, `Convoy_Snipe` and `Stormdrain_SB02`.

## Proof
`tools/kismet_bench` with the word `sound`: 210 random sequences with sound actions run by the PC program and by ours, no
difference; before, 39 of the first 60 differed. 60 without sound actions stay the same. Not played.

## Limits and reuse
The cues of the bench have no wave: the length of a cue has its own test. No player listens in the PC program.
