---
title: Visit awake animation nodes and clear pose weights in order
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [21cbe904]
files: [src/core/animtree.cpp, src/core/pose_plan.cpp, src/core/pose_plan.h, tests/unit/test_pose_plan.cpp]
games: [Mirror's Edge]
---
## Problem

The Mall and Factory fights spend more than half of the host animation samples in the walk of the nodes. Evaluating a plan is also the largest single cost of the pose phase.

## Cause

The [idle node walk](perf-idle-anim-nodes.md) searched a packed word again after each visit. Waking a child updated a bit in that word. Groups looked up the node and its field row again for every sequence. In the [pose plan](perf-pose-steps.md) another pass over the steps assembled a set of weights to clear for each accumulator.

## Change

Keep one byte per place in tick order. Walk forward over zeroes and wake a child by setting its byte. Read the current group name through the sequence entries already in tick order.

Keep the backwards pass that decides which bones each step needs. Clear a contiguous prefix of weights for the current skeleton in each accumulator. Drop the second set of bones and the pass that filled it.

## Why it is safe

A node sleeps and wakes under the same conditions as before. Each visit sees the writes of earlier parents. A checkpoint restore and a store to the skip flag still wake every node. The sequence list preserves order and stores the location of the group field, so a change of group remains visible.

The prefix includes a bone written by Bind even if the preceding step no longer needs it. A first contribution replaces both channels. The order and precision of the contributions stay the same. A larger skeleton clears its whole prefix again after reuse by a smaller one.

## Proof

The test pose_plan_reuses_weights_across_skeleton_sizes_and_a_bind compares a reused worker with a fresh one byte for byte. It exercises a change of skeleton size and a bind above bone 63. Removing the clear makes the test fail.

See the [host comparison](../../reports/g30-anim-pose-ch6/README.md) for per-tick checks on five routes, the pre-existing route failures and the separate checks of sleeping nodes and pose plans.

## Gain

Host MEASURED on Apple M5, mean exclusive instructions per tick over the checkpoint in a full replay. Mall_Ambush went from 582,901 to 576,078 (−1.17 %) and factory_sniper from 546,383 to 536,161 (−1.87 %). Five pairs of independent 900-tick windows also showed fewer instructions in each phase on every pair. The elapsed means were noisy and rose in Mall.

Vita execution time is unmeasured. The ARMv7 ELF text section shrank by 1,516 bytes with VitaSDK GCC 15.2.0.

## Limits and reuse

The byte array costs one byte per node instead of eight bytes per group of up to 64. The duplicate sequence index list and the extra sets of bones are gone. Long runs of sleeping nodes or a much larger skeleton may change the tradeoff. Measure on the target before drawing a conclusion about frame time.
