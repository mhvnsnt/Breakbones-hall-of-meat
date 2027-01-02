---
title: A policeman's controller hears of a wall before he does
kind: rule
scope: engine
status: host-proven
commits: [206b0c2d]
files: [src/core/movement.cpp]
games: [Mirror's Edge]
---
## Problem
- A policeman who walked into a wall (backing away from Faith, for example) kept pushing against it. On the PC he gives up the walk.

## Cause
- 0x00EFE520 tells the controller of the wall first (`NotifyHitWall`), and the pawn only when the controller does not take it. We
  did this for a fall, not for a step of the walk, where only the pawn was told.

## Change
- `walk_into_wall` holds the rule for a step of the walk, `fall_wall` for a fall. In a walk the wall and the direction are compared in the flat plane, a wall that is
  only grazed (`MinHitWall`) is not told, and the step that met the wall comes down by the height of a step (0x00EFEF3E).
- The sweeps kept for the walk are given up before the script runs, since it may move things.

## Why it is safe
- Faith is not concerned: her pawn has `bDirectHitWall` set (read in a game of ours, 1). A pawn met by a pawn takes the old way.
- **It moves the game, as on the PC**: policemen stop at walls, so they stand elsewhere in a fight.

## Proof
- "a policeman who backs into a wall gives up the walk" (unit test): red on the parent, green here. The three tests of his heading, of
  the motion of his clips and of the bodies in the factory stay green.
- The order and the values come from the machine code. No recording of the PC shows this contact.

## Limits and reuse
- Left out: the parts for a pawn that may crouch for a wall (`bCanCrouch`) or step around it (`bAdjustFromWalls`). No policeman does.
- `me_fall_death_sp00_first_gap` reads from storage while she falls, with this change and without it. Not explained here.
