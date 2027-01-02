---
title: Reuse reference layouts when validating metadata for partial detach
kind: perf
scope: engine
status: host-proven
commits: [26b2c836]
files: [src/core/linker.cpp, src/core/props.cpp, src/core/props.h]
games: [Mirror's Edge]
---
## Problem
A streamed level with script fields stalls the game thread during departure.

## Cause
The field split checked every scalar in every reachable template and nested array during preflight, actual detach and the outgoing dependency walk.

## Change
Share the collector's offset layout with a read-only visitor. Only visit non-null target pointers. Build layouts lazily within each split.

## Why it is safe
The cache holds offsets and array strides. Each walk rereads the current pointers, including array data. No cache crosses a callback or linker mutation. Script validation and all three graph walks remain in place.

## Proof
The recursive array fixture checks the targets before and after mutations. Disabling visit failed both checks. All 15 staged checkpoints matched the baseline graph, dispatch and actor digests.

## Gain
Host measurements follow. Vita performance remains unmeasured.
Callgrind on the R1 departure found 1,421,754,005 instructions in field_split before and 691,910,363 after. Three staged runs gave median exclusive unload totals of 2296.4 and 1923.5 ms on a shared host.

## Limits and reuse
The walk still validates bytecode and follows every reachable dependency. Reuse the layout only while metadata is stable.
