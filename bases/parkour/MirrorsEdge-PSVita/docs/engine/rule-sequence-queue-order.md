---
title: The queue of a level sequence, and what waits in it for the next tick
kind: rule
scope: game
status: host-proven
commits: [49574e04]
files: [src/core/kismet.cpp]
games: [Mirror's Edge]
---
## Problem
In some ticks the actions of a level ran in another order than on the PC. In the training level a remote event came before the
message and the return of the controls, and the PC has it after them.

## Cause
Random sequences, run by the original program and by ours, showed five differences:
1. An action that still runs at the end of a tick got its place from its last step, not from its first. The results of a
   sequence inside a sequence were put under the running actions, not above them.
2. An event with all its outputs switched off did not enter the queue.
3. Compare and increment actions looked at the switch of an output. The original does not.
4. A gate with a count closed too early: it read a field that the class of this game does not have.
5. Stop and Pause for a delay that does not run were dropped. The original counts them as an activation.

## Change
- The run of a sequence (00e11ae0) keeps each running action once, at the place of its first step. At the end of the run
  they go on top of the queue (00e0e530), the first one uppermost. The next tick (00e12300) starts from there.
- An event always enters the queue of its sequence (00e123d0).
- `outputs_that_ignore_off` names the twenty classes whose native code sets an output without a look at its switch.
- The limit of a gate is `AutoCloseCount`.

## Why it is safe
On the 94 maps of the first two chapters each event was fired alone for 45 ticks, and then all at once. With the same random
draws for each object, no action starts in another tick. Only the order inside a tick changes, in two events of the training
level. The other game keeps its own path.

A changed order changes which draw a random switch gets. A recorded play can go another way after this change.

## Proof
`tools/kismet_bench/all.sh` runs 300 random sequences in the original program and in ours, 212,167 values: all equal. With the
code before this change 64 of the 300 differ. It also compares the order on the 94 maps with a kept result, which is our own
result: nine maps differ with the old code. Since me/sequence-maps the same command also runs the sequences of these 94 maps in
the original program: 11,251,453 values, all equal, so the kept order is the order of the PC within the limits below.

Tests changed because the game was right:
- `me_flight_plaza_first_wave_spawns_as_on_the_pc` and `me_flight_plaza_policemen_start_and_stop_as_on_the_pc` start a factory
  by hand, and 27 ticks later the level starts it again. The queue (00e11ae0) then runs the action twice in that tick, so the
  next man came at tick 27, not 28. The recordings (GOG 41238, 30 Hz) have one start: the tests now close the Spawn input
  after theirs. All places and ticks of the recordings stay as they were.
- `me_ladder_flight_12037_contact_mix` moved her 75 ticks after the start of Flight, inside the opening scene of 17 s
  (`Escape_Intro_Spt` `SeqAct_Interp_8`). `SeqAct_TdDisablePlayerInput_1` locks her input there on the first tick, by the links
  of the retail level. The test leaves that action out, as the tests of the tutorial and of Edge do.
- `test_me_pain_edge` and `test_me_pain_flight` put her into the barbed wire 30 and 75 ticks after the start, inside the same
  opening scenes. The script holds her in cinematic mode there, with `bGodMode` on, so the wire took nothing (100 for 65 and 75).
  They now leave the same actions out. `me_pain_wire_hurts_her_when_the_opening_of_flight_ends` leaves nothing out: the wire takes
  0 during the scene and 25 in tick 510 at 30 Hz, the tick that gives her back. 510 ticks are the 17 s of the scene. No recording
  of the PC was compared for that tick.

## Limits and reuse
`SeqAct_Interp`, remote events and random switches are in the random sequences since me/sequence-actions. A pause of a waiting delay, then a start, would
come one tick earlier than before; only later chapters have such links. The rules are those of the engine and fit every UE3 game,
but the class list was read in this one.

Cost: the tick of the sequences takes 0.3 to 1.5 microseconds more on a desktop processor, for the three biggest maps. Not measured
on the console.
