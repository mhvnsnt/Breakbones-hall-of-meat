---
title: A move that flies meets the air and the walls as on the PC
kind: rule
scope: game
status: host-proven
commits: [f13f3722, 15447974, e02252d2]
files: [src/core/movement.cpp, src/core/me_parkour.cpp, src/core/me_ladder.cpp, tools/pc_function_bench/cases_walls.py, tools/pc_function_bench/host_movement.cpp]
games: [Mirror's Edge]
---
## Problem
Faith climbed sideways along a ledge at 60 units per second. The PC gives 59.67. After 45 ticks at 30 per second she was
up to 0.63 units away from the PC recording.

A wall stopped three other flights in ways that the PC does not have. A fast slide down a ladder sent `Landed`. The way
to a precise place, for a vault or a grab, ended at once with `FailedToReachPreciseLocation`. A cable stopped her for the
rest of the tick.

## Cause
On the PC all of these are `APawn::physFlying` (0x00f00c30). We had four copies of parts of it. The one of the ledge moved
her by speed times time, without the drag of the air. None had the part after a contact.

## Change
`me_fly` is the whole function, and every move that flies calls it. After a contact:

- The floor of the pawn becomes the normal of the wall.
- A wall whose normal has a height under 0.2, while the sine of her way down is between -0.2 and 0.5, makes her step up.
  The height of that step gives no speed.
- Any other wall sends `HitWall`. She then slides along it, if that is not backwards, and along the corner with a second
  wall.
- The speed is the way that she went, divided by the time.

The ladder still lets go at a wall: its script does the same for `HitWall` as for `Landed`.

## Why it is safe
The clear flight gives the same bits as before for the ladder, the cable and the precise place. A tick without a contact
costs one sweep, as before. A tick with one costs up to five more moves. The time was not measured on the console.

## Proof
`flight_blows` compares place, speed, floor, number of moves and each step asked with the PC program: bit for bit the same
on 7,608 inputs. `climb_flight`, `zipline_flight` and `precise_flight` are the same without a wall.

The PC recording of a hang, with 90 ticks sideways: the largest distance was 0.63 units and is now under 0.005.

The unit cases of the ladder, the ledge, the cable, the bar, the beam and the vault: 139 names, no other red case.
`me_sp01_vita_rooftop_zipline` held x 7045.86, the face of the wall at the end of a cable. That was the number of our old
stop. It is now 7046.95.

## Limits and reuse
- The whole Flight was not run. [An earlier trial](rule-zip-line-sweeps-the-full-box.md) with the full box in all these
  moves stopped 4 of 18 seeds in Chase at (7942, 31827, 2781). The way to a precise place then ended at a contact, which it
  no longer does. Run those seeds before a merge.
- `ATdPawn::stepUp` belongs to me/pawn-functions. Until cc301b7b of that branch is merged, the case leaves out a second
  wall and a wall that leans a little. With those functions put in place, the whole case was the same too. After the merge,
  set `STEP_REPAIRED` in `cases_walls.py`.
- `UWorld::MoveActor` and the traces are answered by the case.
- The PC takes one more step at the end of a climb over an edge, 5.28 units in the recording. That is another repair.
