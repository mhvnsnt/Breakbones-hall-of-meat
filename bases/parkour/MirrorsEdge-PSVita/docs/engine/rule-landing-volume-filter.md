---
title: Check placement volumes without a source actor
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [0f5c5bae, f54d5b17, 8ccfe72a]
files: [src/core/natives_engine.cpp, src/core/collision.cpp, src/core/level_collision.cpp, src/core/movement.cpp, tests/unit/test_me_sp01_vita.cpp, tests/unit/test_collision.cpp, tests/unit/test_me_phase1_parity.cpp]
games: [Mirror's Edge]
---
## Problem
At the edge of the Office roof in Flight, a player who tucked her legs
during the jump moved sideways on contact and fell into the vent.

## Cause
The small support probe missed the edge. The expanded landing check then
saw an AI-only volume that movement had ignored. It treated the middle
slice of the cylinder as blocked and moved the player diagonally.
The PC volume tests at 0x0122d1b0 and 0x01233460 already inform the
movement filter introduced in 0f5c5bae.

There was a second problem on the next tick. The landing callback
restored the cylinder from half-height 61 to 90 and raised its centre.
The walking part of the same tick still measured floor distance with 61,
pulling the player back down to z 13216.15.

## Change
Use the volume filter with no source actor for both overlap and sweep
queries in FindSpot. The actor supplies its complex collision flag only.
Re-read the pawn shape after Landed before using the remaining tick time.

## Why it is safe
Only the Mirror's Edge placement path requests this filter. A rejected
triangle does not end the overlap search. Other callers keep their previous
point checks. Walking reads the live cylinder even if the script changes
it during the transition.

## Proof
The PC executable uses the same FindSpot at 0x00c14ea0 in each case.

| Caller | Path to FindSpot |
| --- | --- |
| Landing with 110% extent | 0x00eff794 passes the complex bit, 0x00eff7c3 calls FindSpot |
| Script FindSpot | 0x00ad8906 calls the actor wrapper, then 0x00b8ecf7 calls FindSpot |
| Script SetLocation, including a grab | 0x00ad6ed2 calls 0x00eedbf0, then 0x00eedc02 calls FarMoveActor |
| Checked teleport | FarMoveActor at 0x00c15290 tests placement flags and calls FindSpot at 0x00c15383 |
| Spawn | 0x00c15787 calls FindSpot |

The point query at 0x00c13b00 sets 0x22c6 plus 0x20000 for complex
collision. The octree entry 0x0102bfc0 calls 0x0102b930. At 0x0102ba5f it
pushes zero for the source before ShouldTrace at 0x0102ba64 and the
component point check at 0x0102ba96. The AI pawn gate takes its null
branch at 0x0122d1b7 and returns false at 0x0122d262. The slice helper
at 0x00c14a90 and the lateral sweeps at 0x00c151aa and 0x00c1525c
also supply a null source to the line query.

`me_find_spot_uses_a_sourceless_volume_check` places a scout at an AI
gate. Its normal movement trace accepts the gate. The previous placement
filter also accepted the gate and failed the test. The PC rejects the
gate for placement, as does the corrected filter.

The PC recording 2026-12-22_202832_Start supplies the starting position,
velocity and time step at the end of tick 8776. The test
`me_flight_roof_edge_landing` measures the result of tick 8777.

| Centre | PC | 0cb26aa7 placement | Corrected physics |
| --- | ---: | ---: | ---: |
| x | 4118.477 | 4094.293 | 4118.477 |
| y | 1533.182 | 1557.247 | 1533.182 |
| z | 13222.100 | 13213.748 | 13222.100 |

All three placement checks failed before the change.
`collision_point_filter_keeps_searching_for_a_blocking_surface` checks
a rejected volume and an accepted floor at the same point.

## Limits and reuse
The test supplies the recorded horizontal velocity after the random recovery
impulses. It does not compare the random sequence. In the 30 Hz replay the
approach from y 1560.6 reaches z 13242.78 on foot and z 13244.93 one tick
later. The PC already has its walking clearance on tick 8778. A different
takeoff from y 2104.6 still misses the roof. Two PC recordings of
Office_AfterCS on 2026-12-22 (234837 and 235223) also miss. They leave
at y 2103.70 on tick 2597 and drop to z 13193.64 on tick 2651 at
y 1534.72. No console run.
