---
title: A guard who tests a walk stands a little before what he meets
kind: rule
scope: engine-in-game-file
status: vita-measured
commits: [2bdbe35d, 04d106de, bdb4ab1b]
files: [src/core/me_navigation.cpp, src/core/me_navigation.h, src/vita/me_main.cpp, tools/pc_function_bench/cases.py, tools/pc_function_bench/cases_contact.py, tools/pc_function_bench/host_nav.cpp, tools/pc_function_bench/host_contact.inc, tools/pc_function_bench/terrain.h]
games: [Mirror's Edge]
---
## Problem

This is a change of rule, not only of speed. A guard asks if he can walk straight to a place, stride by stride, without moving. Our test left him in contact with the floor after each stride. The next stride then met that floor, so it climbed a step, moved, and came down again: five sweeps where one is enough. A long walk of a policeman in the Office cost up to 7 M instructions in one tick. Some answers were also different from those of the PC.

## Cause

`ATdBotPawn::vf_3AC` (01232D60) is one move of the test. It asks `UWorld::SingleLineCheck` (00C14910) with the flags 1020DE and goes to the place that comes back. For a static mesh that place is not the contact. `UStaticMeshComponent::LineCheck` (00DBAEF0, from 00DBB52B) steps back along the way: by a tenth of the way, at most 4 units before triangles and at most 1 unit before a simple shape. So he stands over the floor and the next stride is free. The movement of a pawn had this rule here already, the test of a walk did not.

`APawn::walkReachable` (00F38370) also makes the way a unit vector first and then multiplies it by the stride. We divided the stride by the distance, which gives other last bits.

## Change

The step back itself came with 04d106de, without a switch and without a comparison with the PC. This work found it a second time on an older program, and adds the switch, the order of the stride and the cases of the bench.

`probe_step` asks for the simple shapes and for the place as the component gives it. `ReachWalk::to` makes the stride in the order of the PC.

`walk_contact_off.flag` (`ME_WALK_CONTACT_OFF` on the host) selects the old rule. The program prints it on its own line.

## Why it is safe

The answer, the number of sweeps and the place where the walk ends are those of the PC function on every input of the bench. The change touches only the test. The movement of the guards has its own code.

## Proof

Beside the PC program, on a made ground of eight strips with floors, steps up to 60 units, holes and slopes:

| Case | Inputs | With the rule | With the old rule |
| --- | --- | --- | --- |
| `reach_walk`: answer, sweeps, end place | 4000 | the same bits | red |
| `point_reachable`: answer | 3000 | the same bits | |
| `mesh_contact`: the step back of a static mesh | 4000 | the same bits | |

With the old rule `reach_walk` differs on 252 inputs: 84 have another answer, the others another number of sweeps. `rsqrtss` gives both sides our own rounded root. `reach_walk_tight` adds a ceiling over each strip and a wall at both sides: 4020 inputs, the same bits with the rule, 63 other answers without it.

109 walks of the Office fight, each asked both ways at the same place: 86 yes both times, no answer differs, 4,222 sweeps before and 1,854 after.

Whole routes on the host, the old rule beside the new one, with the program 703544f2:

| Route | Seed | Same game until | Deaths old, new | Hits old, new | Both end |
| --- | --- | --- | --- | --- | --- |
| Flight | 0 | tick 15,626, Avenue | 0, 0 | not recorded | at the last line |
| Flight | 1 | tick 15,941, Avenue | 0, 0 | not recorded | at the last line, counted as failed in both |
| Flight | 3 | tick 7,830, Office | 0, 0 | 6, 4 | at the last line |
| Flight | 4 | tick 13,163, Chase | 0, 0 | 4, 4 | at the last line |
| Edge | 0 | the end | 0, 0 | not recorded | at the last line, no end event in either |
| Edge, last roof with deaths | 0 | the end | 3, 3 | 17, 17 | the same |

The guards may go other ways, because a few answers change. That is the rule of the PC. `flight-office-deaths.route` does not get past the door at tick 4100 with this program, with either rule, so it says nothing here.

## Gain

Host, MEASURED, instructions per tick, Office fight, seed 1. The script phase falls from 1.442 M to 1.392 M and the whole tick from 3.066 M to 3.011 M. It is a gain at the peaks: the tick with the longest walks falls from 18.6 M to 12.1 M, another from 11.4 M to 8.4 M. Over a whole Flight the mean does not move beyond the noise of the count.

Vita, MEASURED on ad858fdd, 90 s from Office_AfterCS on the same ticks, one run with the bare contact against two: a tick takes 20.93 ms with the bare contact and 20.81 with this rule, the slowest tenth 30.87 and 30.73. That is at the limit of the noise (0.06 and 0.18), so the rule costs nothing.

## Limits and reuse

The script asks most walks to a new goal twice: see [a walk asked twice](perf-walk-asked-twice.md).

Other callers of the static mesh line check take the bare contact too. They were listed and not changed: `me_helicopter.cpp` 181, `me_path.cpp` 355 and 358, `movement.cpp` 3066, the ray under a goal that falls in `me_navigation.cpp`, and six in `me_parkour.cpp`.
