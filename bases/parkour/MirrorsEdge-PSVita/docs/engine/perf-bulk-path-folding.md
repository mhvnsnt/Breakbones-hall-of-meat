---
title: Append whole object names before folding path keys
kind: perf
scope: engine
status: host-proven
commits: [001b1cf2]
files: [src/core/linker.cpp]
games: [Mirror's Edge]
---
## Problem
Path construction accounted for most export registration instructions on a streamed arrival.

## Cause
The inner loop checked string capacity and appended one byte at a time for every outer and leaf name.

## Change
Append the existing text or numbered spelling in one operation per component, then lowercase the complete buffer in place.

## Why it is safe
The same 64-component walk, separators, invalid-name rules and ASCII folding apply. The path table, insertion order, duplicate handling and case-sensitive export names are unchanged.

## Proof
The staged replays matched the graph, script and actor digests at all 15 membership ticks. The linker and streaming tests exercise nested paths, duplicate names, reloads and path-table compaction.

## Gain
Host measurements follow. Vita performance remains unmeasured.
At the Avenue arrival Callgrind counted 146,841,702 instructions in lowered_path before and 103,669,518 after. Registering exports fell from 217,702,230 to 174,639,069 instructions.

## Limits and reuse
Apply only where the path index uses the same ASCII folding rules. Keep the existing name table and suffix conversion.
