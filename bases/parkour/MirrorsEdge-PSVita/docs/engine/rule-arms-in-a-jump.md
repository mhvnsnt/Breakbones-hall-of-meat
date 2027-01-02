---
title: Which arms follow her view in a jump, on a ledge and on a ladder
kind: rule
scope: game
status: host-proven
commits: [c7c8adfd]
files: [src/core/animtree.cpp]
games: [Mirror's Edge]
---

## Problem
In a jump at low speed, her arms did not follow her view. On a ledge or a ladder, the arm on the side of her view
did not follow when she looked over that shoulder.

## Cause
Ours read the field `AimMode` of the move. The PC asks the class of the move (slot 0x114). Three classes have an answer
of their own: a jump always gives both arms (0x011f3640); a ledge (0x011f2dd0) and a ladder (0x011f30e0) compare her
view with her body and with `StartTurningAngle`. A ledge where her feet hang free keeps the field.

## Change
`move_aim_mode` in `animtree.cpp` holds these answers, for the controls of the arms and for the aim node of the tree.
The class of the move is looked up only when the move changes.

## Why it is safe
Every other move reads the field as before.

## Proof
Function bench against MirrorsEdge.exe, 4000 inputs each: 0x012ba920 with the four answers of the moves, same bit for bit;
0x01222d50 (the strength of an arm), same bit for bit; 0x012220c0 (its turn and its reach), the turn the same, the reach
within 4e-5 units because ours turns with a quaternion. The old code fails on 455 and 403 of 2000 inputs. Not played.

## Limits and reuse
The native `TdMove.GetAimMode` for scripts, in `me_parkour.cpp`, still lacks the answer of a jump. 0x01222e20 only calls
0x012220c0 and the control of the engine, 0x00d134c0, which has no bench case.
