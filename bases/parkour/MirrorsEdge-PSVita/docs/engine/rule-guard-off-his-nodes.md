---
title: A policeman off his nodes goes back to the nearest one while she looks away
kind: rule
scope: game
status: host-proven
commits: [82af6c91, cdcc24bd, 4f3baf51, 26e39f5d]
files: [src/core/me_navigation.cpp, src/core/me_navigation.h, src/core/me_sp01.cpp, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
A policeman pushed off his path network, or landed on a ledge without a node in reach, stood still for good.

## Cause
`UpdateAnchor` (0x011e7ec0) searches a node, and when there is none and he walks (`MovementState` 1) it fires the script event
`NoReachableAnchor`. The engine stopped after the search. The script then asks `GetNearestAnchor` (0x011eac10), which did not exist
here, and puts him on that node if neither he nor the node is in front of her eyes; else he waits in the state `NoAnchor` and
tries again. `TdAI_Riot.SetBestAnchor` (0x011e8040), `TdAI_Tutorial.SetBestAnchor` (empty) and `CanBeAnchor` were absent too.

## Change
The four natives, `TdAI_Riot.IsWide` (0x011eaf30) and the event. `GetNearestAnchor` keeps the nodes he may use, of his own network once he has had a node, nearest in
3-D, without a limit of distance. The master of a wide shield wall searches with the width of the wall and gets his own back.

26e39f5d is the first version of this change, on another branch: `me_update_bot_anchor`, `me_nearest_anchor`, `me_wall_is_wide`, the wide shield
wall and the empty `SetBestAnchor` of the tutorial. It gives the same four natives.

## Why it is safe
It runs only for a policeman without a node. The walk over all nodes happens once, then at the pace of the script.

## Proof
PC function bench. `update_anchor`: the event was absent on 801 of 4000 inputs before, none after. `nearest_anchor` and
`riot_anchor`: the natives were absent, now the same bit for bit. The case
`me_sp01_bot_lost_far_from_the_nodes_comes_back` (4f3baf51): he returns when nobody looks, and stays when the player faces him
or when he is not on the ground.

## Limits and reuse
Not seen in a whole game yet: the scripts of `NoAnchor` have never run in this engine before. The search of a node in reach
(0x00fb2340) is not compared by the bench.
