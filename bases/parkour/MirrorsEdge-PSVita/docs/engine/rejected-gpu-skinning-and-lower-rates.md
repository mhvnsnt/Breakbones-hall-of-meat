---
title: GPU skinning, poses or scripts on other threads, lower update rates
kind: rejected
scope: engine
status: rejected
commits: []
files: []
games: [Mirror's Edge]
---
## Problem
Animation, script and skinning are the largest parts of a frame, and these are the usual answers.

## Cause
The usual answers do not fit this engine and this console.

## Change
None was implemented. They were studied in the review of 2026-12-22 (`reports/perf-review-2026-12-22.md`).

## Why it is safe
- GPU skinning: skeletons have 104 bones, too many for the constants of a vertex program.
- Poses on other threads: scripts read bones, and notifies call script in a fixed order.
- Scripts on other threads: all objects, names and random numbers are shared.
- Lower update rates: they change when events happen, so replays and gameplay change.

## Proof
The review gives only the number of bones as a reason. The other reasons were read in the code for this entry. No measure.

## Gain
Not measured.

## Limits and reuse
GPU skinning is possible for props with few bones, or by cutting a mesh in parts. Skinning alone, on a copy of the pose, is
safe on other threads and is [in use](perf-cpu-skinning.md).
