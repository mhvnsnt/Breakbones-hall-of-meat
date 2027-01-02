---
title: Inline the lookup of a class's collision bindings
kind: perf
scope: engine
status: host-proven
commits: [3e94f232, b7d6050c]
files: [src/core/actor_collision.cpp, src/core/linker.h, src/core/linker.cpp]
games: [Mirror's Edge]
---
## Problem
The function that finds the bindings of a class took 2% of the Office tick.

## Cause
It answers from a small table nearly every time, but it also contained the code that builds a binding. The
compiler could not inline it, and each of thousands of calls per tick saved and restored registers.

## Change
Move the building to a cold function and keep the table test inline. Make the linker generation, which it reads each
time, an inline read. This is the same lookup, so there is no switch.

## Why it is safe
The table, its key and the test of the linker generation are the same. The entry for the last class, which only
repeated the table, is gone.

## Proof
Every actor is the same on all 56,093 ticks from Start to Plaza, seeds 1 to 3.

## Gain
Host, seed 1, millions of instructions per Office tick. Tick median 4.964 to 4.903, p95 7.185 to 7.007, mean 6.078 to
5.945. Collision p95 2.354 to 2.223, mean 1.284 to 1.239. The inline read of the generation shows no gain of its own
in one seed. No memory.

Vita: not measured yet.

## Limits and reuse
Other small functions that are called thousands of times and carry a rare branch are worth the same look.
