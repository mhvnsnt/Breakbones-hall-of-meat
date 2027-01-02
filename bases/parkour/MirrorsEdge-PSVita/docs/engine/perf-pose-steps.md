---
title: Evaluate the steps of a pose without the work that nobody reads
kind: perf
scope: engine-in-game-file
status: vita-measured
commits: [9936fe09]
files: [src/core/pose_plan.cpp, src/core/pose_plan.h, src/vita/me_main.cpp, tests/unit/test_pose_plan.cpp]
games: [Mirror's Edge]
---
## Problem

In the Office fight the script phase grew by 2.4 ms on the console between two builds. The largest new row is the head of each policeman, which looks at the player ([his gaze](rule-policeman-look.md)). It asks for his chest, his eyes and his weapon on each tick. The PC reads these bones from the picture before. The engine evaluates them from the [plan of the pose](perf-pose-bone-chain.md).

## Cause

Such a question needs 13.5 bones and costs 39 k instructions on the host. The plan of a policeman has about 16 steps: 2 clips, 7 masks and 4 aims. Each step had costs besides its own arithmetic:

- Each of the 13 accumulators was cleared for the 89 bones of the skeleton.
- A mask that turns bones in the space of the body looked for the bones it needs twice. It also blended the rotation of each bone in the space of its parent, and then threw that away.
- An aim brought the rotation of the same parent to length one for each child, and twice for each bone.
- The formulas for rotations are in another file, so each one was a call through memory.

## Change

The [later weight clear](perf-animation-pose-walk.md) replaces the selective reset described here. The backwards pass and the arithmetic of the steps stay in place.

`evaluate_pose` clears only the bones that a step reads or writes. The search for the bones of a mask happens once and its result is kept with the step. A bone that turns with the body takes only its place from the two poses. An aim keeps the rotation of each parent at length one. The formulas are repeated in `pose_plan.cpp` for the compiler to see.

`pose_steps_slow.flag` (`ME_POSE_STEPS_SLOW` on the host) selects the steps of before. The program prints it on its own line.

## Why it is safe

Each number that is still computed uses the same operations in the same order. What went away had no reader. The bones that are not cleared keep an old value, and no step reads them: a step reads only what `ask_steps` asked for, and that set is what gets cleared.

## Proof

Each pose of two runs was evaluated both ways and compared byte by byte, seed 1: 17,593 poses in the Office fight and 6,864 in the tunnels of the Plaza, none differs. Both runs play the same game with the switch on and off: the hash of the actors is the same on all 1,709 and 831 ticks.

`pose_steps_give_the_bytes_of_the_old_steps` compares both on a made plan, with 40 sets of bones, four strengths of the masks and nine directions of each aim. Three wrong programs fail: one that clears nothing, one that forgets the parents of a mask, and one that does not bring a parent to length one. The first fails in the test of the drawn poses, not in this one.

No whole Flight was played with it, and the console came later (see the gain).

## Gain

Host, MEASURED, instructions per tick, seed 1.

| Place | Part | Before | After | |
| --- | --- | --- | --- | --- |
| Office fight | script | 1.434 M | 1.396 M | -2.6 % |
| Office fight | whole tick | 3.072 M | 3.030 M | -1.4 % |
| Tunnels | script | 0.977 M | 0.968 M | -0.9 % |
| Tunnels | whole tick | 2.411 M | 2.393 M | -0.7 % |

One question about the head of a policeman falls from 38.0 k to 29.3 k instructions. The drawn poses use the same code in the render job; their gain was not measured.

Vita, MEASURED: trial program ad858fdd, 90 s from Office_AfterCS on the same ticks, one run with this and [the long line of the camera](perf-look-ahead.md) off against two
with both on. A tick falls from 21.55 to 20.81 ms on average and from 31.20 to 30.73 in the slowest tenth, the collision from 4.67 to
4.14 and the poses from 7.63 to 7.39. Two equal runs differ by 0.06 and 0.18. The two switches were not measured apart. The part of
the poses most likely belongs to this one.

## Limits and reuse

Most of what is left is the arithmetic itself. The next step would be fewer steps in a plan. Most masks of a policeman take each bone whole from one side, but skipping such a mask changes the last bits, because each step brings the rotation to length one again.
