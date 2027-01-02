---
title: Cast at the wall before the free room in a ledge search
kind: perf
scope: engine
status: host-proven
commits: [94811b53, 2187b5a1, f9d990f5]
files: [src/core/me_parkour.h, src/core/me_parkour.cpp, src/vita/me_main.cpp, tests/unit/test_me_phase1_parity.cpp]
games: [Mirror's Edge]
---
## Problem
While the player falls or jumps, the game looks for a ledge at hand height every few ticks. A search without a ledge costs
140,000 to 164,000 instructions. Half of the searches of the Office fight find nothing.

## Cause
Each of the three steps of a search casts a box downwards to see that the start is free, then casts at the wall. In the
air both casts are large and mostly hit nothing. In the Office the free room was refused in none of 534 such searches.

## Change
Cast at the wall first. Cast for the free room only when there is a wall. ME_LEDGE_ORDER_SLOW on the host or
ledge_order_slow.flag selects the old order.

## Why it is safe
A step has an answer only when both casts agree, and a refusal of either gives the same 0. A cast changes nothing in the
world, and no script runs between the two. The free room cast writes to its own hit, so the wall found is kept.

## Proof
Every actor is the same on all 56,093 ticks from Start to Plaza, seeds 1 to 3. ME_CHECK_LEDGE asks each search in both
orders and compares the code, the edge, the normals, the actor and the flags: 27,682 searches on seeds 1 to 3, 5,970 with a ledge,
0 differences. The test me_parkour_ledge_search_answers_the_same_in_both_orders compares 81 mixes of the replies. It fails when
the shipped order leaves out the free room. Three older tests answer their casts in the order of the PC, so they run
with the old order.

## Gain
Host, seeds 1 and 2, the same ticks before and after. Office: 276 ticks with a search that finds nothing, collision 86,000
instructions less on average, 90,000 median. Avenue: 438 ticks, 93,000 less. Over all Office ticks, seeds 1 to 3, the collision mean goes from 1.146 to
1.134 million and p95 from 2.038 to 2.025. Identical runs differ by 0.01 to 0.04, so the mean alone proves nothing.
Memory: none.

Vita: not measured. Computed with 4.77 ms per million instructions, 0.4 ms on a tick with such a search.

## Limits and reuse
A search that finds a ledge still needs both casts. Two searches in a row almost never have the same inputs, 6 of
1,026 in the Office, so keeping an answer would not pay.
