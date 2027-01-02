---
title: A policeman takes the speed that his leap needs
kind: rule
scope: game
status: host-proven
commits: [c2b6c2f4]
files: [src/core/me_path.cpp, src/core/movement.cpp]
games: [Mirror's Edge]
---
## Problem
A policeman came to an edge at the speed of his run, so he could land short of the next node or past it.

## Cause
The end of 0x01233c10, after the velocity of the tick is worked out, did not exist in ours.

## Change
`me_force_bot_speed`, called at the end of `calc_velocity`:
- `next_leap` (0x011ecc20, 0x011ece30): the leap ahead on his route. It is a link of the class `TdReachSpec` with the
  flag 8 (a drop), or a vault (`TdMoveNode_Vault`), which holds its own `ForcedSpeed`.
- `drop_leap` (0x01239f90, 0x0123b7f0): before a drop the speed is (length - `DropOffDistance`) / sqrt(-2 fall / gravity).
- `eased_speed` (0x01232570): he comes to that speed little by little on the way to the edge.
- Without a leap ahead `bIsAccelerating` is taken back.

This changes the game, and it was not played yet.

## Why it is safe
Only a `TdBotPawn` asks for it. A drop link is open to a policeman with `bCanDoTakedownMoves` only, and by default that
is `TdBotPawn_PursuitCop` alone. The prologue and chapter 1 have few of these links on a route, so little should show
there; the later chapters have more: 144 drop links in `Stormdrain_All_SPT`, 17 in `Edge_Pt2_Spt`.

## Proof
The function of the PC against ours (`tools/pc_function_bench` of `me/bot-pawn-bench`), 4,000 inputs each, same, bit for
bit: `bot_leap` (59 of 84 branches), `bot_leap_one`, `bot_leap_jump` (63), `bot_leap_heave` (54), `bot_leap_none`.
Red before: the function did not exist.

## Limits and reuse
Bench only: no whole level, no console. The parent function is answered in the bench.
Cost: a few reads per policeman and tick, not measured.
