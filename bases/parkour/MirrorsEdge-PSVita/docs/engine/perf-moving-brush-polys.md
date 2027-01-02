---
title: Stage moving brush polygons with the streamed meshes
kind: perf
scope: engine
status: host-proven
commits: [f5db32c8]
files: [src/core/streaming.cpp, src/core/streaming.h, tests/unit/test_streaming.cpp]
games: [Mirror's Edge]
---
## Problem
Binding a moving blocking volume can read its polygon export from disk during level publication.

## Cause
The model and its Polys child have distinct exports. Keeping the model alone loses the tagged prefix of the child and leaves the native bytes cold.

## Change
During Gather, keep the prefix of a local moving brush polygon export in the same list as late bodies. Submit its index to the mesh worker when the streaming budget permits.

## Why it is safe
Only non-static blocking volume instances in the same package qualify. Binding still selects the child. The worker receives indices and obeys the existing byte budget. The normal reader handles a batch that does not fit.

## Proof
The departure_dependencies_moving_brush case compares a cold bind with a staged bind, checks the tagged prefix, and compares all bytes before and after releasing the staged image.

## Gain
Host measurement for the 840-byte export showed one 65,536-byte read during a cold bind and zero during the staged bind. Vita frame times have not been measured.

## Limits and reuse
This applies to UE3 levels with a separate Polys export. A level can still exhaust the worker budget.
