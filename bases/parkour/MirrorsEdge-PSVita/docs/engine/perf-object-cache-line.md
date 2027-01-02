---
title: Keep an object's owner, class and properties in one cache line
kind: perf
scope: engine
status: host-proven
commits: [7538e61e]
files: [src/core/objects.h]
games: [Mirror's Edge]
---
## Problem
On the console the Office collision costs about 9 ms per million host instructions against 4.8 for the whole tick.
A model of the console's data cache on the same ticks gives collision 163 L1 misses per 1,000 accesses, the rest
of the tick 91.

## Cause
A query that looks at an object reads its class, its property block, its owner and its state bits. On the Vita
an Object is 64 bytes and those words were in both of its 32-byte lines.

## Change
Order the members so that owner, class, properties, package and identifier share the first line. The size stays 64
bytes. This is a layout, so there is no switch.

## Why it is safe
Only the order of the members changes. No code reads an Object by byte offset.

## Proof
Every actor is the same on all 56,093 ticks from Start to Plaza, seeds 1 to 3.

## Gain
Host, Office fight, seed 1, together with the [mover rows](perf-mover-rows.md): modelled L1 misses of the collision
73,171 to 60,577 per tick, L2 misses 6,769 to 6,390. The model has no measured time per miss, so the milliseconds
are for the console to say.

Vita: not measured yet.

## Limits and reuse
The copy constructor in vm.cpp lists its members in the old order. It is correct and may give a compiler warning.
