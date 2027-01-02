---
title: An action that runs reads its linked variables again in each step
kind: rule
scope: engine
status: host-proven
commits: [25ea273b]
files: [src/core/kismet.cpp, src/core/kismet.h, tests/unit/test_me_kismet_graphs.cpp, tools/kismet_bench/graphs.py, tools/kismet_bench/all.sh]
games: [Mirror's Edge]
---
## Problem
Two things that a player sees. In the opening of the Edge the scene could be skipped up to its end; on the PC no longer once
Faith has landed, 60.3 s into it. And 827 scenes of the campaign have a speed linked to a random number, the walkers and cars
of the Edge first of all: ours kept one speed for the whole run, the PC takes a new one in each tick.

## Cause
Ours read the variables of an action only when it started. It also gave a field the first variable of a link where the PC
adds them all, read a whole number as a flag, and never gave a field back to its variables.

## Change
In `Kismet::run_queued`, for every action, as in 0x00e11ae0:
- 0x00e11d12: the variables are read (0x00e0e240) each time the action comes out of the queue, before it starts and before
  its step. The new value counts in that same step. A start inside that step does not read again.
- A float field gets the sum of its floats (0x00e1d000), a whole number the sum of its whole numbers (0x00e1d370), a flag is
  set if all its variables are (0x00e1cdc0). `SeqVar_RandomFloat` draws at each read (0x00e0cec0).
- 0x00e11e0c, `Kismet::return_variables`: when an action ends its fields go back into the variables (0x00e0e300). The PC gets
  at the variable through the same read, so a random one is drawn once more and then replaced by the field.
- 0x00e1251f: an event does the same as soon as it fires, before it reads. A variable linked to `MaxTriggerCount` or
  `bEnabled` of an event so takes the value of the event, and not the other way round.

## Why it is safe
Only for Mirror's Edge; the other games keep the first variable and the read at the start. No name of a map or an action is in
the rule. Objects and lists are not given back: they hold what was read from the same variables in that step.

## Proof
`tools/kismet_bench` has a new kind of random sequences, `linked`: speeds and skip flags of scenes, lengths of delays and
counts of events, each linked to none, one or several variables, random ones too. The PC program runs them next to ours. All
fields and all variables are compared after each step, so the number and the order of the draws as well.

| | graphs | values | graphs that differ |
| --- | --- | --- | --- |
| linked, before | 60 | 100,597 | 59 |
| linked, after | 280 | 575,381 | 0 |
| the ten older kinds, after | 980 | 1,445,711 | 0 |
| real sequences of the maps of chapters 0 and 1, after | 419 | 5,528,598 in 58 maps | 0 |

Unit cases, both red before: `me_scene_that_runs_reads_its_linked_flag` (Edge_Pt1_CS) and
`me_scene_that_runs_draws_its_speed_again` (Escape_St1_Spt: speed, one draw for each tick, place moved by the new speed in the
same tick). In a recording of the PC game itself 31 scenes changed their speed in nearly every tick, and in 7,589 of 7,589
steps the place moved by the speed read in that tick.

The order of the actions changes in 9 of the 58 maps of the order check, all with random delays or speeds: Escape_Intro_LW,
Escape_Off_Spt, Escape_Off-R1_Spt, Escape_Plaza_Spt, Escape_R1_Spt, Escape_R1-St1_Spt, Escape_St1, Escape_St1_Spt,
Escape_St1-Plaza_Spt. The levels of the Edge with random speeds are not in that check, their orders move as well. A tape that shares the random numbers of such a level moves too.

`me_pc_oracle_sp00_rail_flat` was red after this change and the game was right. At tick 31 she lands on an edge and
processLanded (0x00eff5a0) pushes her by two random draws, which now are others. The recording of the PC has the draws 24546
and 3145, numbers 4131 and 4132 after `srand(1)`. The case checks that our push is two draws in a row of our own stream by the
same rule, goes on with the push of the PC, and needs no wider limits any more: 210 of 210 ticks, gap 0.

## Limits and reuse
Cost on the host with every event of the map fired at once, least of several runs on a busy computer: Edge_Pt1_Peds, with
170 linked speeds, 66 to 77 us for each tick, Escape_R1_Spt 21 to 27, Escape_St1_Spt 13 to 17. A link whose field already
holds what its variables hold is only compared. Not measured on the console. Not played yet.
Output links are still filled by the actions themselves. Lists of whole numbers (`Indices` of a switch) and vectors keep
their own code. The PC writes the bit of a flag into its variable and ours writes 1; every reader only asks for zero.
