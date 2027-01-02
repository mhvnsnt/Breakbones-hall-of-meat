---
title: A colleague who stands on a node holds it, and one metre is near enough
kind: rule
scope: game
status: host-proven
commits: [1c2b874d]
files: [src/core/me_navigation.cpp, src/core/me_navigation.h, src/core/me_path.cpp]
games: [Mirror's Edge]
---
## Problem
A policeman sent to a node where a colleague already stood pushed against him until his order timed out.

## Cause
The PC accepts him from 100 units when a colleague holds the node. Ours had the rule, but asked for `bIsImmobile`. The PC
(0x01247790) looks at the speed: a colleague whose `VelocityMagnitude2D` is 0 and who is less than 50 from the point.

## Change
`me_place_taken` is that test, used by the arrival (`reached`), which `ReachWalk` also asks. It keeps the
test of height for it, as the PC does (0x012368f0). This changes the game, and it was not played yet.

## Why it is safe
A policeman still walks when nobody stands there. The colleague must have stopped completely.

## Proof
The function of the PC alone against ours (`tools/pc_function_bench` of `me/guard-moves-bench`, case
`colleague_stands`): 4,000 inputs with two colleagues, same, bit for bit, 10 of 12 branches. The two others are an empty
list and an empty slot. The old test did not read the speed at all.

## Limits and reuse
Bench only: no whole level, no console. The two callers were read, not run in the bench. Cost: the list of the policemen
is read only within 100 of the point.
