---
title: Play walk and run clips at the speed of the pawn
kind: rejected
scope: engine
status: reverted
commits: [51dfeaa5, 690f52bc]
files: [src/core/animtree.cpp]
games: [Alice]
---
## Problem
The feet of the player slide: the run clip covers 245 units per second and the pawn runs at 585.

## Cause
This looked like a missing speed rule in the animation tree.

## Change
The rate of ground clips was multiplied by ground speed / speed of the root bone in the clip (51dfeaa5). It was removed
the same day (690f52bc).

## Why it is safe
It was not faithful. The original rate is `Rate` x `RateScale` x `GlobalAnimRateScale`, and nothing else. Only the nodes
`AnimNodeScaleRateBySpeed` use the speed.

## Proof
Clocks of the run and walk clips observed in the original game: 1.1 and 1.2, which are the `RateScale` values.

## Gain
None: it changed the picture, not the speed of the program. By this rule the feet slide in the original too; this was
inferred, not looked at in a picture.

## Limits and reuse
Rule to keep for any UE3 game: play clips at the authored rate, and measure the original before correcting something that
looks wrong.
