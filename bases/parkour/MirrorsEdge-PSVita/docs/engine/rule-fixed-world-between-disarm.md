---
title: Only the fixed world stands between her and the policeman she disarms
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [746290f7]
files: [src/core/me_parkour.cpp]
games: [Mirror's Edge]
---
## Problem
A disarm was refused when a pawn, a door or a prop stood on the line between the two.

## Cause
`UTdMove::MovementTraceForBlockingBetweenActors` (PC 0x011F9920) traces with flags 0x480. Ours used those of a move, 0x24CE, and left out only
the policeman himself.

## Change
A box of half size 2 is traced against actors with `bWorldGeometry`. The BSP, movers, pawns and actors without that mark are left out. A volume
with the mark stops the trace, and the default `BlockingVolume` has it.

## Why it is safe
Only the disarm of Mirror's Edge asks this trace. **It moves the game, as on the PC**: a pawn, a door or a prop between the two no longer refuses it.

## Proof
Same bits as the PC on 4,000 inputs each: the trace 0x011F9920, and what each kind of actor answers to these flags, 0x00B92180, 0x00B92200,
0x00B92260 and 0x00EA0CB0.

Cases of the player, against the old core with the tests of `me/pickup-touch`: 322 in common, none newly red, 13 red with both.

## Limits and reuse
- The trace inside 0x011F9920 is answered by hand in the comparison. The sweep of our level was not compared there.
- READ: the BSP needs flag 4 (0x00C111DA), a pawn flag 1 (0x00F2E070).
