---
title: The node a wall of riot shields walks to is the one beside the player whose links are wide enough
kind: rule
scope: game
status: host-proven
commits: [657b0602]
files: [src/core/me_navigation.cpp, src/core/me_navigation.h, src/core/me_player.cpp]
games: [Mirror's Edge]
---
## Problem
A fight with riot policemen (chapters 4 and 5) stopped the tick of the AI manager with a script error.

## Cause
`UpdatePlayerNavigationPointForShieldWall` (0x01247ed0) was not written.

## Change
`me_update_shield_node`: the links that cross a box of 300 x 300 x 200 around the last seen place of the player and that are as wide as the
formation; of all their ends, the nearest one in the plane. A new node tells the master of the formation.
It uses the box query of the other node searches, with the exact test of a link against the box (0x00fa0820).

## Why it is safe
It runs only while a shield formation lives, once per team.

## Proof
PC function run beside ours on 4000 drawn inputs: the same bit for bit. The version of `me/chapters` 93e1bb09 compares only the boxes of
the links: it takes another node on 205 of 2000. No level was played.

## Limits and reuse
93e1bb09 also holds `TdMoveTo`, `RouteCache_Empty` and `SeqAct_SetHeliSpeed`, which are not here. When the branches meet, keep this
function and those three. The two register entries then become one.
