---
title: A teleport leaves the relative place of what stands on the actor alone
kind: rule
scope: game
status: host-proven
commits: [1c8b6fda]
files: [src/core/natives_engine.cpp]
games: [Mirror's Edge]
---
## Problem
When a script puts an actor somewhere else, the actors that stand on it go along. Ours gave them a wrong `RelativeLocation`: it was off by
the whole jump. The next move of the base could then put them that far away.

## Cause
`far_move_actor` stored the relative place of each carried actor again. It measured it from the base, and the base was still at its old
place at that moment. The other game needed this line for its jump pads.

## Change
In Mirror's Edge the relative place stays as it is, as in `UWorld::FarMoveActor` (0x00c15290). Two more things now follow that function:
the order of the sums for the place of a carried actor, and which actors may go on after a script moved them in the check
(`bCollideAsEncroacher` is not asked).

## Why it is safe
The other game keeps its code. In Mirror's Edge a base and what it carries move by the same distance, so the old relative place is still right.

### Cost
One read less for each carried actor. Not measured.

## Proof
Function bench, case `teleport` (me/own-way-20 9e4ae114): 4,000 random inputs, the same bits as the PC function. The program before the change
is red on 1,598 of them.

## Limits and reuse
The case has a world without walls and nobody in the way: the search for a free place and the check of who is there have proofs of their own.
READ in the maps: none of the 106 teleports of the levels moves a lift or another carrier with a player on it. So no visible fault is known.
