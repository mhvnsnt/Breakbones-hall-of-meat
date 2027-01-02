---
title: On a bar, a beam, a ledge walk and a cable she moves by the numbers of the PC
kind: rule
scope: game
status: host-proven
commits: [3e5096e2, 976d6dd8, aa6d482c, c330f61b, 73438162]
files: [src/core/me_swing.cpp, src/core/me_zipline.cpp, src/core/me_parkour.cpp, src/core/natives_engine.cpp, tools/pc_function_bench/cases_moves.py]
games: [Mirror's Edge]
---
## Problem
The bench read the rest of Faith's moves whole. These rules differed from the PC program:

1. A cushion under her did not always move. We took the material instance from the hit.
2. On a bar, the way into the grip stopped at its end. The PC goes past it on a long frame.
3. On a bar, the sideways climb stopped at the bounding box of the volume. The PC asks the brush.
4. The search for the next bar was one trace through every volume. The PC asks for the nearest, at most 11 times.
5. On a cable, ours ran the tick of the physics moves too. The PC does not.
6. On a beam and a ledge walk, ours ran that tick after the move. The PC runs it first.
7. A beam wrote `DesiredRotation` and limited the speed by itself.

## Cause
The moves were written from observation and from parts of the functions. For the cushion, a hit of the PC never holds an
instance: 0x011f3f40 replaces it by its plain material, and 0x011f9fc0 then looks for the instance on the mesh.

## Change
- `landing_surface`: the instance of the mesh, after 0x011f9fc0.
- `me_swing.cpp`: the seven functions of a bar (0x011f3170, 0x011f3290, 0x011f3330, 0x011f8e20, 0x011f8fb0, 0x01206770,
  0x0120b800). The search goes through at most 11 volumes, ten units further each time.
- `update_balance` (0x0120a280), `finish_balance` (0x011fa570), `advance_ledgewalk` (0x0120a530), `me_tick_zipline`
  (0x01209400) and `me_zipline_step`, in the order of the PC.
- `tick_move` calls the tick of the class above where each function calls it.

- c330f61b: the normal of each further target of a barge (0x011fa370) is flattened by the common function of the PC, with its rounding. Ours
  had a root and a division of its own. The game changes by last bits.
- 73438162: the tick of a blow (0x01208a10) sends `TriggerDamage` by `event_parms`, as the other events, so the bench can see it. The script gets
  the same pawn, or nobody. The event has that one argument.

## Why it is safe
For the beam and the ledge walk only the last bits of the numbers change. The walk already limits the speed on a beam.
Nothing turns the player toward `DesiredRotation`, so its write had no effect. The number of traces on a cable stays the
same. On a bar the search for the next one can ask up to 11 times instead of once, only in `JumpOff`. The time was not
measured on the console.

## Proof
`tools/pc_function_bench`, cases `soft_landing`, `barge_targets`, `melee_tick`, the seven of `swing_`, `balance_tick`,
`balance_after`, `ledge_walk_tick` and `zip_line_tick`: bit for bit the same as the PC on 4,000 inputs or more each. A
program with one wrong number in each function is red in every one of them.

The code before the repair, on the same inputs: `balance_tick` differed on 57 of 4,000, by 4e-7 at most.
`balance_after` differed on 1,650 of 7,044, most of them without a controller. `ledge_walk_tick` differed on 5,397 of
5,949, in the last bits. The old bar and the old cable were not measured.

## Limits and reuse
- `UWorld::MoveActor` and the traces are answered. What a wall does to her on a beam or a cable is not compared.
- 0x2cc of a movement volume is the length of `SplineLocations`, 11 in the game, not `NumSplineSegments`, which is 10.
  The bench was red when we divided by the segments.
- The end of a beam and the way she falls off it belong to other entries.
