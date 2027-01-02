---
title: A policeman follows the line of his leg toward a pawn or a free point too
kind: rule
scope: game
status: host-proven
commits: [331f9534]
files: [src/core/me_path.cpp, src/core/me_bot_motion.h]
games: [Mirror's Edge]
---
## Problem
A policeman who walked to a pawn or to a free point steered straight at it. On the PC he follows the line from the start
of the leg, as he does between two nodes, so he does not come from the same side.

## Cause
`path_aim` followed the line only toward a `PathNode`, in the moves 1, 42 and 43, and when he did not line up with a
special move. The PC (0x012349e0) has none of these conditions: only a policeman without an anchor, after the first leg,
goes straight at the point.

## Change
- The conditions are gone. The start of the leg is `StartingLocation` or the anchor (0x011e7fd0), as before.
- The arithmetic is in the order of the PC, and the aim beyond a node he runs through is part of `me_bot_path_aim`.

This changes the game, and it was not played yet.

## Why it is safe
Between two nodes the rule is the same as before, but for the last bits. `StartingLocation` and `bFirstDestination` are
written by the scripts of the game, which ours runs.

## Proof
The function of the PC alone against ours (`tools/pc_function_bench` of `me/guard-moves-bench`, case `path_aim`), 4,000
inputs. Toward a free point, 2,098 differed before. After, same, bit for bit, 30 of 36 branches. The others need a start
equal to the point in some coordinates only, or an empty route, which acts as a node he may skip.

## Limits and reuse
Bench only: no whole level, no console. With `AnimationRunSpeed` 0 the PC divides by zero; ours goes to the point.
Cost: none.
