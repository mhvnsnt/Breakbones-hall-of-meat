---
title: Ask the switches of an actor once per batch of casts
kind: perf
scope: engine
status: host-proven
commits: [99f17c67]
files: [src/core/collision.h, src/core/collision.cpp, src/core/movement.cpp, src/core/me_trace.h, src/vita/me_main.cpp]
games: [Mirror's Edge]
---
## Problem
A policeman who asks whether he can walk to a node makes 25 to 40 box casts, about one million host instructions. In the
Office these questions are 29 % of what the slowest tenth of the ticks costs more than the others.

## Cause
Each cast asks every actor whose box it meets whether he stops this cast: deleted, collision on or off, the class of
the volume, the owner, the guards' own rules. That is 140 to 245 questions a tick of about 500 host instructions, and
most casts of a walk or of a step meet the same actors again.

## Change
`trace_group_enabled` keeps its answer for the rest of the [batch](perf-probe-mover-batch.md), in 256 slots. A query
says with `rules` that its filters depend only on that number and on what the batch keeps still. movement_hit gives its
trace flags, the moves of a pawn their kind. A query without `rules` asks each time, as before.
`batch_groups_slow.flag`, or ME_BATCH_GROUPS_SLOW on the host, asks each time again.

## Why it is safe
A batch already promises that no script runs, no mover moves and nothing is switched on or off until its end. The slot
holds the batch, the group, the rules and ray or box, and a batch number is never used twice. With flag 0x100000 a volume
asks where the pawn stands. A real move changes that, so only a walk in thought, which leaves the pawn where he is, gives
its rules with this flag.

## Proof
ME_CHECK_BATCH_GROUPS asks again for each kept answer: Office fight, Avenue and tunnels, seeds 1 to 3, 657,731 answers,
0 differences, 39,779 of them "no". Every actor, pose and script step is the same on all 14,613 ticks with the switch on
and off. Three wrong programs were red in the check: a slot without its batch (12 differences on the Avenue, another
game from tick 2233), without its rules (418, another game from tick 1650), without ray or box (410 in the Office).
Unit cases named collision, mover, walking and navigation: 124 pass, 0 fail, 41 skip because they want game data.

## Gain
Host, whole tick, millions of instructions, mean of seeds 1 to 3, both sides in one program. Avenue 3.637 to 3.593
(1.2 %), its slowest tenth 11.077 to 10.806. Tunnels 2.386 to 2.371 (0.6 %), slowest tenth 3.935 to 3.899. Office 3.377 to
3.367 (0.3 %), slowest tenth 5.631 to 5.550. Two runs of one seed differ by up to 0.02. Memory: 6 KB. Not measured on
the Vita.

## Limits and reuse
A new caller that puts its own `accept` or `filter` into a query with `rules` must give them a number of their own.
