---
title: Count the work of a tick, and compare it with the parent commit
kind: platform
scope: engine
status: host-proven
commits: [cc8b66a7]
files: [src/core/work_counts.h, src/core/animtree.cpp, src/core/level_collision.cpp, tools/me_route_work.h, tools/me_route_work.cpp, tools/me_route_limit.cpp, tools/gate_work.py, games/mirrors-edge.work.tsv, tests/test_gate_work.py]
games: [Mirror's Edge]
---
## Problem
A correct change to the aim of the policemen (866171a4) made each question about their aim build a whole pose. It cost 3 ms
in a fight on the console, and nobody saw it before the console was played.

## Cause
A PC is too fast and too noisy to show such a cost as time. How often the tick does a thing is exact there, and nothing
counted it.

## Change
- `AMR_COUNT_WORK` raises a counter where the work starts: whole poses by the phase that asked, poses of one bone, bones
  blended, sweeps by shape and by what they ask for, rays that only ask whether something is in the way, overlaps, allocations.
- `ME_ROUTE_WORK=1` makes `me_auto_player` write them for each tick, with the script calls, the draws, and the number of
  policemen who have an enemy.
- `tools/gate_work.py measure` plays the windows of `games/G.work.tsv` twice, with one seed. Both must give the same counts.
  Allocations alone may move by 1 %: a few of them differ between two runs of one program. `compare` adds up the first 300
  ticks with a fight and compares each window with the parent, alone.
- A rise is red until the commit has a line `Speed:` with the reason and a pair of the console exists for that window and those
  two commits. A tick that is more than 0.5 ms slower in that pair needs a signature.
- An entry of this register that starts to say `vita-measured` must name its pair.

## Why it is safe
The counters are compiled on the host only. The program of the console has none of them.

## Proof
866171a4 against its parent, both with these counters, on the Mac with the cooked Flight of 23 December 2026, seed 1, the
first 300 ticks with a fight:

| Window | Bones per tick | Whole poses asked by the world, per tick |
|---|---|---|
| Office | 459 to 484 | 0 to 0.34 |
| Avenue | 256 to 513 | 0 to 2.99 |
| Plaza | 272 to 273 | 0 to 0.01 |

- The check is red in each window (`rise-undeclared`, `pair-missing`). These old trees have no phase for the aim: there the
  same poses count for `poses_aim`.
- Two runs of one program: every counter is the same in 1,200 ticks of each window, except 22 to 32 ticks with a few
  allocations more or less.
- Today the same windows blend 31, 43 and 12 bones per tick, because a question poses only the bones it needs.
- `tests/test_gate_work.py` (13 cases). The hash of every actor is the same with and without the counters, over 1,800 ticks
  of two replays.

## Gain
None: this is a check. It prints no time, because a count does not say how long the console needs.

## Limits and reuse
- Two builds of one commit give the same counts when they use the same standard library. Compare tables of one machine.
- A tick can become slower without more work: more misses of the cache, a slower path. Only the pair shows that.
- Draws are counted where the player has a display on the host, today in Flight.
- For another game: raise the counters where its engine works, and write its own list of windows.
