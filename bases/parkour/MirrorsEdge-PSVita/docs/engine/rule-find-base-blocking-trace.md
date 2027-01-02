---
title: The base of a pawn comes from a blocking check
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [09f81c55, 9ea7f6d9, f4702921]
files: [src/core/movement.cpp, src/core/natives_engine.cpp, src/core/natives_engine.h, tools/pc_function_bench/cases_td.py, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
At the end of a climb onto the ledge of Office_AfterCS, Faith kept too much
speed. She lost 5 percent in the first walking tick, and the PC loses 13.
She ended about 0.6 units further on than on the PC.

In other climbs she stood up to 2.15 units too low for one tick: the walk lifts
a pawn only from a floor that is her base, and the trace without a pawn could
name another actor than the walk does.

## Cause
`SetPhysics` looks for a base when a pawn starts to walk. Ours used a plain
geometry trace without a filter. At that place it met
`TdAIPawnBlockingVolume_4`, a volume that stops only policemen, at its side.
`Floor` became (0, 1, 0). Walking read that as a steep slope and clamped the
friction of the tick to 0.4.

## Change
The search for a base is now a blocking check of the pawn itself, with the
flags 0x20DF. It uses the same volume filter and actor check as movement, so a
lift or a crate can be the base too. `pawn_find_base` does it, and the trace of
the walk names the same actor.

A movement that stands on nothing (falling, flying, a ladder) leaves its base,
whatever floor the caller gave.

## Why it is safe
This is what the PC does. `SetPhysics` (0x00efa9e0) calls `FindBase`
(0x00efa860), which runs `SingleLineCheck` (0x00c14910) with 0x20DF, the
cylinder of the pawn and an end eight units lower. The path is only taken by
pawns of Mirror's Edge, when they change physics and no floor is given.

## Proof
Bench case `find_base`: `SetPhysics` and `FindBase` of the PC run for real above
a floor and a crate, 4,000 inputs, the same bit for bit. So are `set_physics`,
`landing` and `falling`.

Recording of the PC (Office, ledges) played again on the host at 60 Hz: the ten
climbs of `c013059_left_1_up` are within 0.01 unit of the PC, they were 2.15
away. A second landing of it (`c1313235_right_2_up`) comes one tick late, from
another cause that is not found yet.

MEASURED on the host with the 14 ledge cycles of the PC recording
`vent1222/ledges/Office_AfterCS`, 60 steps a second, on a trial build that also
has the root motion order of the PC:

| After the climb, 60 ticks | Before | After |
| --- | ---: | ---: |
| Distance to the PC, cycles 0 to 5 | 0.59 | 0.03 |
| Distance to the PC, cycles 6 to 9 | 0.47 | 0.02 |
| Friction of the first walking tick | 3.2 | 8.0 |

`me_flight_a_volume_for_policemen_is_no_base_for_faith` puts her where the climb
ends. Before the change `Floor` is (0, 1, 0) on the volume. After it, `Floor` is
(0, 0, 1), as in the recording.

## Limits and reuse
- With forward held as the clip ends, the PC starts to accelerate one tick
  earlier. She is then 1.84 units behind (cycle 11).
- At the landing after a jump up, her height is 2.15 units off for one tick.
- At one tick of the recording the PC names `BlockingVolume_0` as the base, and
  ours names the level. The floor is the same.
- No console run.
