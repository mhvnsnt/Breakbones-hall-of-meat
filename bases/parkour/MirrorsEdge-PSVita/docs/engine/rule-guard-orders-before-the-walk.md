---
title: Before he walks, a policeman stands up and lets go the nodes he has passed
kind: rule
scope: game
status: host-proven
commits: [19935afd]
files: [src/core/me_path.cpp, src/core/me_ai.h, src/core/me_sp01.cpp]
games: [Mirror's Edge]
---
## Problem
A crouched policeman with a move order slid along in his crouch. After a jump he turned back to the node of the landing, behind him. After
a special move that ended at the last node before a goal, he kept that node and went to it again.

## Cause
The top of `moveToward` (0x01238760) was partly missing:
- on his way down or up he waits; crouched, the event `Crouch(false)` of the controller asks him to stand up and he waits;
- `bLandingDone` (0x011efca0): while the first node may be skipped, is behind him or nearer than 200, and the way to it is clear, it goes;
- `bMoveJustFinished`, the end of `bWaitForRotation` and a passed node of a move let the first node go (0x011ef480) without asking if it is
  the last one before a goal. Only "he has arrived" asks (0x011ee920). With an empty route the anchor becomes the move target;
- a node of a special move with `bForceNewPath` writes 2 in `UpdatePathInFrames`, which the scripts read;
- under or over a place, without a goal, he gives up as soon as it is within his radius (0x01234660);
- 0x01233f10 makes the way of a walk flat: the destination of a stop and the focus of a start have his own height.

## Change
`drop_node` is 0x011ef480, `advance_route` the same with the question of the last node, `drop_landed_nodes` and `out_of_reach` the two others.

## Why it is safe
A few reads per tick of a policeman who walks. The two rays of a landing are fired once, on the tick after it. The loop ends: each turn
removes a node or returns.

## Proof
PC functions run beside ours on 2000 drawn inputs each: `skip_node`, `drop_node`, `landed_nodes`, `move_orders`, `under_the_place` are the
same bit for bit. The code before differs on 267, 220, 387 and 186 of them (not on `skip_node`). No level was played.

## Limits and reuse
Not written: `bCanDoTakedownMoves` (0x01237090, the pursuit policemen of later chapters), ladders, water and flight. The half of 0x01234660
about a goal high above him is never true once the way is flat.
