---
title: What a link costs a policeman who looks for a way
kind: rule
scope: game
status: host-proven
commits: [25f523bc]
files: [src/core/me_path.cpp]
games: [Mirror's Edge]
---
## Problem
A policeman could choose another way than on the PC when floors, cover or colleagues count.

## Cause
Four terms of `TdReachSpec.CostFor` (0x0123cff0) and `GetDefaultCostFor` (0x01242770) were not those of the PC:

| Term | PC | Before |
|---|---|---|
| height, 2000 | the end is more than 200 further from the height of `PathfindingGoalPos` than the pawn is | the end is more than 200 above the pawn |
| `bUseSaferPaths` (state Cover) | a node that sees `PlayerNavigationPoint`: closed under 400 from `LastSeenLocation`, times 3 under 1000, times 2 under `ExposureDistanceLimit` | absent |
| colleagues on the node | a share of the own cost of the link | a share that included the change of direction |
| change of direction | `VelocityMagnitude2D` | the length of `Velocity` |

With the old height rule, a policeman below a player paid 2000 for every way up.

## Change
`Travel::cost` holds the terms of the PC. The heights are compared in double: floors are often exactly 200 apart, which is the limit.

## Why it is safe
Only this function. The search, the filters and the first route are the same. The safer paths are read in the state Cover alone, the
distance before the list. Two additions in double per link: not measured on the console.

## Proof
PC function bench, inputs in the range of the game: `path_cost_own` 894 differ before, `path_cost` 3522, none after.

## Limits and reuse
- A link with `BlockedBy` is not answered here. No script names the field.
- No whole game was played with it yet: routes of policemen between floors change, so hits and first shots can change.
