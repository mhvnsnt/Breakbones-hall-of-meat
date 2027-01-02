---
title: A new pawn has a history of rest
kind: rule
scope: game
status: host-proven
commits: [bf2bde46]
files: [src/core/me_player.cpp, src/core/world.cpp, tools/pc_function_bench/cases_pawn.py, tests/unit/test_me_phase1_parity.cpp]
games: [Mirror's Edge]
---
## Problem
In the first three seconds after a start or a respawn, `AverageSpeed` of a pawn was too high. Ours had 100 units a second
where the PC has 6.4, after 0.2 seconds at 200 forward or 200 back.

## Cause
A `TdPawn` keeps 40 slots of time and distance over three seconds. `ATdPawn::PostBeginPlay` (0x012c34e0) fills the times
with one slot length each and the distances with 0, so a new pawn has stood still for three seconds. Ours began with
times of 0, and the average then only counted what she did since.

The same function makes the two thrust curves from the speed curves (0x012c2db0). Ours made them at the first sprint and
rounded each step to a float, where the PC rounds the result of the x87. The last digits differed.

## Change
`me_pawn_begin` runs after the script event `PostBeginPlay`, for every `TdPawn`. It limits the window to one second or more
and the count to ten slots or more, as the PC does, and makes both curves. `PawnCurve::derive` rounds where the PC rounds
and puts a point before those of the same place (0x00de4980).

This changes the game a little: `TdAnimNodeBlendBySpeed` with `bUseAverageSpeed` and the play rates that follow the average
speed now rise over three seconds after a start, for Faith and for policemen. The thrust differs in the seventh digit.

## Why it is safe
After three seconds every slot has been written again, and nothing differs from before.

## Proof
Bench cases `pawn_begin` and `accel_curve`: the same bit for bit on 4,000 inputs each. With one more slot, or with the
old rounding, they are red. The unit case `me_parkour_phase3a_speed_history_starts_full` is red without the call.
`me_parkour_phase3a_leg_before_speed` had our old average as its answer and now has the one of the PC rule.

## Limits and reuse
The curves of the game are linear. A curve with tangents is refused, as before.
