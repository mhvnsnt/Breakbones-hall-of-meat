---
title: An animation group keeps the clip that fires its marks, and chooses the clip it follows on each tick
kind: rule
scope: engine
status: host-proven
commits: [97a42456, 827dbbcf]
files: [src/core/animtree.cpp, tools/pc_function_bench/cases_masks.py, tools/pc_function_bench/host_anim.cpp]
games: [Mirror's Edge]
---
## Problem
Clips of one group (`AnimGroups` of the tree) play in step: one of them leads the time, one may fire its marks (steps,
sounds). On 3,713 of 4,000 drawn inputs ours had another leader or another clip time than the PC.

## Cause
Ours chose both leaders again on each tick, by rules of its own, and kept them nowhere. The PC stores them in
`SynchMaster` and `NotifyMaster` of the group (0x00ceedb0) and starts from those.

## Change
`group_masters` follows 0x00ceedb0:
- The clip that fires the marks stays from tick to tick. Another one takes its place only with a larger weight.
- The clip that leads the time is chosen again on each tick: the first of the largest weight, or the heaviest
  always-master. The PC keeps the one of the tick before only when it is an always-slave. The test of that flag looks
  reversed, but it is what the game does.
- A weight of 0 leads nothing. A node without a clip leads nothing.

## Why it is safe
Only the choice of the two leaders and the stored fields change. Each member still moves by the same rules.

## Proof
Bench case `group_tick` (0x00cf17f0, with 0x00ceedb0 inside): 3,713 of 4,000 inputs differ on the code before, none after.
A first version kept the leader of the time as well, from a reading of the code. The bench refused it: 472 inputs.
135 of 248 branches of the PC code were reached.
With 81bd1ddd on g15 (host, one seed): 48 of 48 unit cases of the policemen pass and the whole of Flight ends at tick
16,517. The same rows are red without this branch. None of the ten main cases is red without this rule: only the bench is.

## Gain
Host: a result equal to the PC. No time was measured.
Vita: not run.

## Limits and reuse
How often the two choices differ in a played chapter was not measured. Any UE3 game of this age has the same groups;
check the flag test in its own program.
