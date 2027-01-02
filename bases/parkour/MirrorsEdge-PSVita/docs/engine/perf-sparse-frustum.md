---
title: Sparse frustum masks and bounds for small clusters
kind: perf
scope: engine
status: host-proven
commits: [9ca47fb812]
files: [src/vita/scene_lod_stream.cpp, tests/unit/test_scene_lod_stream.cpp]
games: [Mirror's Edge]
---

## Problem

The main view repeats plane and projected size tests for thousands of
static clusters.

## Cause

The original loop scans every bit up to the last active
plane. Sparse masks survive down the tree. An instrumented replay counted
6,458,312 loop iterations for 4,152,386 plane tests on Heat and 3,945,159
for 2,389,776 on Mall. A check requiring one iteration per tested plane
failed in both scenes on 34b4f1e2.

## Change

Visit each set bit from least to most significant. A nonzero mask is
required before counting trailing zeros. Keep both corner products in
the same order and the strict comparison at the plane. Multiply both
endpoints by the plane coefficient before choosing the greater and
lesser products. For finite scene coordinates and coefficients,
multiplication preserves order for positive coefficients and reverses
it for negative ones. Equal rounded products, including opposite signed
zeros, give the same strict rejection decision. This removes a load
depending on a sign test. Inline choose_leaf to avoid a call for every
surviving cluster.

In the main view, test projected size at terminal nodes and leaves.
Internal nodes rarely rejected a whole subtree by size on these routes.
The second view still tests size at each depth. At reset, store the
largest squared leaf diameter in the existing node field. The old box
diagonal included the gaps between unrelated objects.

## Why it is safe

For each enclosed leaf, distance squared to the node is at most distance
squared to the leaf. The maximum diameter squared is at least the leaf's.
If the node passes the near and protected-distance guards and falls
strictly below the ordinary cutoff, every leaf in it also falls below
that cutoff. Re-entry only raises the threshold. A tower mask bypasses
the size shortcut. No change to group publication, order or GXM calls.
No extra array, heap allocation or CDRAM.

## Proof

The same counter now records 4,146,578 and 2,388,354 iterations, exactly
one per tested plane. Calls to choose_leaf went from 2,200,006 to 2,180,153
and 922,493 to 911,664. The sparse-node test moves an 11-pixel leaf
through the 10 and 12 pixel thresholds on either side of the tree.
Mutations dropping the maximum, ignoring subsequent planes, rejecting
plane contacts and disabling tower protection all failed tests.

A separate paired replay compared byte streams directly for all 1,800
poses. Each frame included desired and applied LODs, centers, published
draws, camera and matrix, bucket lengths, modeled states in order, draw
indices and the U16 index ranges consumed in that order. All matched.

## Gain

Host Release, -O3 with FP contraction off. Replay 900 recorded camera
poses per scene from the 30 second windows SP03_Rooftop_before_swats
(E4) and Mall_Ambush (E6). Use the vertex mean for each draw center,
U16 indices, width 960, aspect 960/544, bias 1.45, cull 14 pixels beyond
2500 units, camera tolerances 12 and 0.01 and the default upload budget.
Reset once per pass. Include camera reuse and the initial frame.
After one warm-up ABBA block, run six ABBA blocks with local builds and
world replays suspended. Pool 10,800 frames per build per scene, using
nearest ranks and thread CPU time in microseconds.

| Scene and work | Median | p95 | p99 | Maximum |
|---|---:|---:|---:|---:|
| Heat select | 23.875 → 20.958 | 40.375 → 36.084 | 49.291 → 44.250 | 174.209 → 148.959 |
| Mall select | 11.459 → 10.292 | 34.708 → 31.542 | 56.167 → 49.292 | 92.250 → 98.667 |
| Heat combined | 40.834 → 38.208 | 73.042 → 68.375 | 87.374 → 81.500 | 247.834 → 220.375 |
| Mall combined | 27.708 → 26.458 | 76.167 → 73.208 | 125.959 → 115.958 | 164.167 → 171.291 |

Combined includes selection, cached upload, classification, sort_world_draws
and a simulated submission loop. All twelve paired medians improved in
each row. The worst Mall frame got slower. Baseline median sort cost was
1.792 and 3.709 microseconds respectively. The modeled submission loop
took 0.333 and 0.750. No calls to operator new were recorded in these
steps. Hashing and comparison ran outside the timed regions.

Vita timing is still unmeasured.

## Limits and reuse

SceneTables uses identity texture slots for the host probe. Count each
change of base texture, lightmap slot, two-sided flag and vertex base,
including first bindings in each bucket. Per pass Heat retained 170,498
draws and 290,075 transitions, Mall 457,815 and 807,093. No bindings
were removed. This comparison covers the modeled state and draw order.
It cannot measure actual GXM submission, GPU time or whole-frame speed.
The cost of extra endpoint products on Cortex-A9 and the effect on
SGX543MP4 frame times need a device run.
