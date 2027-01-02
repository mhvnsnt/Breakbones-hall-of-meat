---
title: No guard plans a way over a mantle link
kind: rule
scope: game
status: host-proven
commits: [d4bd130f]
files: [src/core/me_path.cpp, src/core/me_path_fields.h, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
Chapter 3 has a `MantleReachSpec` on its roof (`Cranes_Roof_Spt`), a link over a cover. Ours let a guard plan a way through it.

## Cause
On the PC `UMantleReachSpec::CostFor` (0x00f9fe60) closes the link unless the pawn has `bCanMantle`. No default of a pawn class in `Engine.u`
or `TdGame.u` sets it. Ours knew only `ProscribedReachSpec` as closed.

## Change
The link asks for `bCanMantle` of the pawn, in `forced_cost` with the other links between covers ([that sheet](rule-links-between-covers.md)).
d4bd130f closed the class for every pawn. The merge kept the whole rule of the PC in its place, and the case of this sheet for it.

## Why it is safe
A map without such a link gives the same paths. Of the ten chapters only `Cranes_Roof_Spt` has one, and it has one.

## Proof
The unit case `me_sp01_bot_takes_no_mantle_link` takes 20 links that a policeman of chapter 1 uses to reach the next node, and makes each a mantle link for one search.
None of the 20 is taken; without the change all 20 are, and the case is red. As they were, the links are taken again.
The roof of chapter 3 was not played with it.

## Limits and reuse
A game whose guards mantle sets `bCanMantle` in their class. Nothing else is needed.
