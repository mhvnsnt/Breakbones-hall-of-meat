---
title: Whether a policeman can walk to an actor is the whole question of the PC
kind: rule
scope: game
status: host-proven
commits: [307e1cc9]
files: [src/core/me_navigation.cpp, src/core/me_navigation.h, src/core/me_path.cpp]
games: [Mirror's Edge]
---
## Problem
A policeman asked for a path to somebody he could walk to, or walked straight at somebody he could not reach.

## Cause
`actorReachable` (0x01237d70) was written as "arrived, or one straight walk to the place". The PC first asks for the node where he stands.
If that node has a link to the node of the target, the link decides. For a target that falls, the goal of the walk falls too. The node
found on the way is kept as `LastAnchor` with its time.

## Change
`me_bot_actor_reachable`, beside the node searches it uses. `td_actor_reachable` and the walk call it. The short version is gone.

## Why it is safe
It is asked when a script or a new route asks, not on every tick. The node search inside is the one of the entry about the nearest node;
its trial switch covers this use too.

## Proof
PC function run beside ours, 4000 drawn inputs for the player as target and 4000 for a node: the same bit for bit. One straight walk
gives another answer on 370 of 2000. No level was played.

## Limits and reuse
Water, ladders and flight are left out: no policeman of the game uses them.
