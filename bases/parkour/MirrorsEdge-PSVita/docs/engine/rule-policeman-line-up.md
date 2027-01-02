---
title: A policeman walks to the foot of a jump or a vault that he would reach at a bad angle
kind: rule
scope: game
status: host-proven
commits: [1823a65d]
files: [src/core/me_path.cpp]
games: [Mirror's Edge]
---
## Problem
On the PC a policeman who comes to a jump or a vault from the side slows to a walk, stops at the node before it and turns
to face it. Ours ran through.

## Cause
Ours read `bIsWalkingToNode` and `bWaitForRotation` and never set them.

## Change
In the order of 0x01238760, all in `walk_toward`:
- `line_up` (0x01234200), after the aim. `forced_to_walk` (0x011ed320, 0x011e7c00) says when: a leg under 500 whose next
  node needs speed (`bNeedsVelocityToTrigger`) with a corner too sharp for the length of the leg that follows, a node with
  `bForceWalkToStartNode`, or a heave from a grab.
- `set_walking_to_node` (0x011ee270): he walks, with 5 s more for the order. Within 10 of the node, or within 50 and on the
  line of the next leg, he stops. Before a heave from a grab he also waits for his rotation.
- `facing_wanted` (0x00f2e980): while he waits, the timer of the order stands still.
- `passed_move_node` (0x0123b270): a special node behind him is left for the next one.
- Meanwhile he neither arrives, turns in his run nor takes the next node early (0x011e7e40).

This changes the game where such nodes exist, and it was not played yet.

## Why it is safe
It does nothing in the chapters we have. A search of the names in the level packages found no node of the `TdMoveNode`
family in the packages of SP00 (`Tutorial_*`), SP01 (`Edge_*`) and chapter 2 (`Stormdrain_*`, the parts prepared so
far), while 17 of them hold `PathNode`s. Only the templates `PursuitCop` and `Celeste` have `bCanDoSpecialMoves`.

## Proof
The functions of the PC alone against ours (`tools/pc_function_bench` of `me/guard-moves-bench`), all the same, bit for
bit:

| Case | PC function | Inputs | Routes |
|---|---|---|---|
| `forced_to_walk`, `_grab`, `_vault` | 0x011ed320 with 0x011e7c00 | over 4,000 each | 3 |
| `line_up`, `_grab`, `_vault` | 0x01234200 with 0x011ee270 and 0x011ed320 | over 7,000 each | 3 |
| `passed_move_node` | 0x0123b270 | 4,000 | - |
| `facing_wanted` | 0x00f2e980 | 4,000 | - |

## Limits and reuse
Bench only: no whole level, no console. The order of the calls in `walk_toward` was read, not run. The jump itself is
not part of this. With a route of two nodes the PC reads a third one that is not there; ours takes the case without it.
Cost: two flags and one byte per step of a policeman, then at most 500 before a node, a few comparisons; not measured.
