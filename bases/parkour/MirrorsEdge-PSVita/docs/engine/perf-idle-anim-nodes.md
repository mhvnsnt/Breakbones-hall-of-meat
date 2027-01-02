---
title: Tick only the animation nodes that have weight
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [ca158148]
files: [src/core/animtree.cpp, src/core/animtree.h, src/core/linker.cpp, src/core/world.cpp, src/core/world.h]
games: [Mirror's Edge]
---
## Problem

A tick of an AnimTree went through every node, in the order of the PC. Most nodes have no weight: of the 86 sequences of the player, two or three play. For each of the others the walk read the weight, the flags and the class table, found nothing to do, and went on. In a fight this is done for the player and for each guard.

## Cause

`USkeletalMeshComponent::TickAnimNodes` (PC 0x00d1dbe0) walks the whole array too. The lines are in the cache of a PC. On the Vita each one that is in no cache costs 290 ns.

## Change

The [later walk](perf-animation-pose-walk.md) keeps the same wake rules and order with a byte per place. The bit operations below describe the original implementation.

The walk keeps one bit per place of the tick order (`tick_due`). It visits the places that have the bit, in the same order.

| The bit is | when |
| --- | --- |
| set | a parent gives the node a weight that is not 0 (`give_weight`, the only place that adds a weight) |
| cleared | the node was visited, had no weight, was not relevant before this tick and has `bSkipTickWhenZeroWeight` |
| set for all nodes | the tree is built, a store reaches `bSkipTickWhenZeroWeight` of any node, or a checkpoint is restored |

`bSkipTickWhenZeroWeight` is one of the [marked fields](perf-awake-actors.md), so every form of store reports it.

The walk that looks for a clip that ends in this tick (`can_release_this_tick`) goes through a list of the sequences, not through all nodes.

`idle_nodes_slow.flag` (host: `ME_IDLE_NODES_SLOW`) visits every node as before. The log prints `ME idle_nodes_slow=`.

## Why it is safe

A visit of a node whose bit is clear would do nothing. Its weight was 0 on the last visit and is 0 now, so the same 0 would be written again. It was not relevant and is not, so no event is sent. Its flag has the tick skipped. The order of the visits does not change. A node can receive weight only from a parent, and parents come first in the order.

A node without the flag, which ticks at weight 0, never loses its bit.

## Proof

Host, `me_auto_player` on the console stream, seeds 1, 2 and 3 of Flight and the deaths route.

| Run | passed over | visited | wrong |
| --- | --- | --- | --- |
| Flight seed 1 | 4,175,360 | 5,068,577 | 0 |
| Flight seed 2 | 4,185,131 | 5,078,329 | 0 |
| Flight seed 3 | 4,203,501 | 5,094,853 | 0 |
| deaths | 2,399,854 | 3,031,133 | 0 |

The place, rotation and speed of every actor are the same on every tick with the flag on and off, with the decoded and the original scripts. The skinned vertices are the same on 18,024 frames of Flight and 10,259 of the deaths route.

Unit case `me_parkour_phase1c_engine_anim_parity`: a clip that the walk passes over comes back in the tick that gives it weight, a fade through weights below 1e-5 ends at 0, and a change of the flag is heard on the next tick. Four mutations make it fail: no bit with the weight, no visit after a store to the flag, the bit cleared at a weight that is small but not 0, the flag not marked by the linker.

## Gain

Host: MEASURED, Flight seed 1, one run each. The cache model covers frames 7,900 to 9,100 (Office fight), average per tick, and was run before the merge with trial 10.

| | visit all | visit those with weight |
| --- | --- | --- |
| instructions of a tick, whole route | 1,971.9 k | 1,959.3 k |
| of that, animation | 185.7 k | 168.5 k |
| distinct lines, animation | 8,471 | 7,712 |

Vita: not measured. COMPUTED: 0.06 ms for the instructions, and 0.07 ms (model) to 0.22 ms (each of the 759 lines at 290 ns) of waits.

It is small because 55 % of the visits stay. Those nodes have weight, or lack `bSkipTickWhenZeroWeight` and tick at weight 0 as on the PC. The share of each was not counted.

## Limits and reuse

Only the tick of Mirror's Edge. **Code that gives a node weight has to call `give_weight`.** `ME_CHECK_ANIM_NODES=1` reads every node that the walk passes over and prints the first one that had work.
