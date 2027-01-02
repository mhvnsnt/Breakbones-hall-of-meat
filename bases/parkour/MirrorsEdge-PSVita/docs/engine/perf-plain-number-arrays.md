---
title: Read an array of plain numbers in one go
kind: perf
scope: engine
status: host-proven
commits: [5175969f, 603cc273, 312e301a]
files: [src/core/instance.cpp, src/core/instance.h, src/vita/me_main.cpp, tests/unit/test_props.cpp]
games: [Mirror's Edge]
---
## Problem
The preparation of a level can only stop between two objects. One `RB_BodySetup` of 91 KB took 447 us on the host in a
single step, about 16 ms on the Vita with the usual factor of 35. No time budget can cut that.

## Cause
The reader took each number alone. A hull has thousands of vectors, and for each of them it asked the name table for the
type names that need a special reading.

## Change
An array whose elements hold only 4-byte numbers is copied at once, then its words are swapped if the package is
big-endian. That covers `int`, `float` and the immutable structs made of them, with no padding and no other member.
Everything else, a PhysX matrix or a short package included, goes through the old reader. The special type names are
looked up once.

## Why it is safe
The fast path needs all the bytes in memory and an element that is exactly as large as its numbers. If one condition
fails it does nothing, so the old reader also gives the old error.

## Proof
- `instance_reads_arrays_of_plain_numbers_like_single_values` compares both ways on the same package.
- Flight, seeds 1 to 3 with fixed arrivals: the same state on 17,212, 17,093 and 17,089 ticks with this change and the
  [room of the frame](perf-elastic-preparation.md) on, and with both off.

## Gain
| Part | Host | Vita |
| --- | --- | --- |
| Longest object | 447 -> 124 to 155 us | not measured, 16 -> 5 ms computed |
| All objects of the route | 454.8 -> 414.7 ms | not measured |
| Trial 9b, 2,700 ticks from `Office_AfterCS`, three launches with and three without: p90 of the tick | does not apply | 0.00 ms, spread 0.18: not proven |

The gain is in the longest step of a level that arrives. The window of 9b has too few of them to show it.

## Limits and reuse
`parse_slow.flag` on the Vita and `ME_PARSE_SLOW` on the host bring back the old reader.
