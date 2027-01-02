---
title: Cache fields needing destruction for the duration of a collection
kind: perf
scope: engine
status: host-proven
commits: [3b838225]
files: [src/core/linker.cpp]
games: [Mirror's Edge]
---
## Problem
Collection repeatedly tests the entire class layout while freeing thousands of departing instances.

## Cause
Most fields are scalars. The standard struct destructor also zeroes the whole buffer just before free.

## Change
Build a vector of owning fields on first use of each class in one collection. Destroy those properties in declaration order, then free the object buffer immediately.

## Why it is safe
The predicate is the same prop_requires_destroy used by struct_destroy. prop_destroy handles static dimensions, strings, arrays and nested structures. Neither metadata nor the cache outlives collection. Surviving objects, VM notifications, recycling and slot order are unchanged.

## Proof
The three staged replays produced matching graph, VM dispatch and actor digests at all 15 ticks. Slots and free-list order are part of the graph digest.

## Gain
Host measurements follow. Vita performance remains unmeasured.
On the same R1 drop, Callgrind measured 403,391,009 instructions in collect_unloaded_packages before and 382,388,833 after. This is a 5.2% instruction reduction. Shared-host median GC time rose from 2197 to 2575 ms in two sets of three runs under concurrent builds. There is no demonstrated wall-time gain.

## Limits and reuse
Use this only for buffers freed immediately. Keep full destruction for reusable buffers and partial resets.
