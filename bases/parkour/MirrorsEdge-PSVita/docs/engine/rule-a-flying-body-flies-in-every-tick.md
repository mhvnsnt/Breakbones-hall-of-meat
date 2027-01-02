---
title: A body in flying physics flies once in every tick, whatever its move
kind: rule
scope: engine
status: host-proven
commits: [d8c44017]
files: [src/core/me_parkour.cpp, src/core/movement.cpp, src/core/me_ladder.cpp, src/core/animtree.cpp, src/core/me_training.cpp, src/core/me_zipline.cpp, tools/pc_function_bench/cases_moves.py, tests/unit/test_me_training.cpp, tests/unit/test_me_parkour.cpp]
games: [Mirror's Edge]
---
## Problem
Three rules of ours do not exist on the PC.

1. Faith flew only in the moves of a list: the zipline and its mount by their numbers (28 and 27), a grab, a move to a precise
   place. A policeman flew only when his move had such a place.
2. A policeman without collision was put at the end of his clip at once, in the tick of the clip.
3. The training partner had a path of his own for his clips, chosen by the number of the move (74 and 36).

## Cause
`ATdPawn::performPhysics` (0x012b2d50) is the tick of every pawn of the game, policemen too: the tick of the move, the timer of
the slide, then `APawn::performPhysics` (0x00efad60) once, without a question about the move. In flying physics that is
`APawn::physFlying` (0x00f00c30). It asks for the speed at 0x012b3050:

- a speed that a script forces, a clip with root motion or a controller with a goal: the rule of every pawn (0x00efc460), then
  times the `RootMotionScale` of the move;
- else the rule of the moves, with the speed that the tick of the move has just given.

So a clip replaces the speed toward a precise place, from the second tick of the clip on (`PreviousRMM` is no longer 2).

## Change
- `fly_after_move` in `me_parkour.cpp`: one flight at the end of the tick, for her and for the policemen. The list, the moves 27
  and 28, the flight inside the tick of the ladder and the one inside the tick of a policeman's move are gone.
- `TdPhysics::fly` asks the same `calc_velocity` as the walk and the fall, which has the drag of a fluid now (0x00efd54a and
  0x012b3c06). Two more copies of the formula are gone, `me_flight` and `me_fly_with_clip`. They knew neither `RootMotionScale`
  nor `bForceMaxAccel`.
- The clip of a policeman moves him in his next tick, like everybody's.
- The partner is a policeman like the others: `advance_me_training_root` is gone.

## Why it is safe
There is no number of a move left in the rule. **It changes the game, not played yet.** A count of every flying tick on the
12 courses of the Flight (seed 1, 8,673 ticks) before the change: every tick without a flight had a speed of 0, or a clip that
`MeParkourInput` applies itself (the pull up), or left the flying physics in the same tick (the springboard).

## Proof
MEASURED, our functions against the PC's own code (0x00f00c30 whole, 0x012b3050, 0x00efc460), all bit for bit the same:

| Case | Inputs |
|---|---|
| `climb_flight`, `zipline_flight`, `precise_flight` | 4,332 each |
| `flight_blows`: walls and steps | 7,608 |
| `clip_flight`, new: clip, forced speed, scale of the move, with and without a precise place | 6,450 |
| `calc_velocity` | 5,763 |

They compare `Acceleration` and `RMVelocity` too, which were left out before. The old flight fails 4,459 of the 6,450 inputs.

The partner's walk away at the end of the training (`combattutorial_c4_tutorialends`), PC recording of 25 December 2026 against
ours at 30 Hz, counted from his start: at most 0.13 units and 1 unit of yaw apart in each of 359 ticks, over 384 units. The old
code gives the same numbers, so his own path was not needed.

The disarm from behind in the training, PC recording of 25 December 2026 (four runs) against ours at 30 Hz, seen from her first
facing: over 137 ticks at most 0.017 units, 2 units of his yaw and 1 of hers apart. At the end he stands 89.9 units exactly in
front of her on both. The old code took him to the other side, 82 units off, and turned her the wrong way.

Automatic player on `me/gameplay-g15` 251fd7e5, the same code with and without the change. Every run ends on the same tick and at the
same place:

| Run | Last tick |
|---|---|
| Whole Flight, all 31 rows of its table on the same ticks | 16,388 |
| Whole Edge | 9,194 |
| Office_AfterCS, seeds 2 and 3 | 9,922 |
| Chase, seeds 2 and 3 | 7,247 |
| Elev_R1-St1, seeds 2 and 3 | 4,059 |
| Avenue, seeds 2 and 3 | 3,063 |

On the core of g14 all twelve starts of Flight ended at the same place with seed 1, eight of them on the same tick. The others
were 5 to 15 ticks later, and Start 182 ticks earlier, where the old code stood still for a while.

The 42 touched tests pass with the whole test program of that commit. The whole suite has not run.

## Limits and reuse
- With a wall in her way the script gives him a place to go to. This case has no PC recording: a fence in front of him, which
  was recorded, changes nothing. The clip takes over after one tick, so he does not get there and
  turns 0.64 toward her, less than the 0.7 that the script asks: the exercise starts again. Only a test puts a wall there.
- The corner of a shimmy and the ladders still read their clip themselves, and so does the pull up, which then flies by that step
  (`me_fly_by`, [its entry](rule-pull-up-against-the-pc.md)). Those ticks do not fly a second time.
- `bForceRegularVelocity` is in the rule. No script and no code of the game sets it.
