---
title: The sine table of rotations is the one of the PC
kind: rule
scope: engine
status: host-proven
commits: [d909ff41]
files: [src/core/ue_math.h, src/core/detmath.h, src/core/detmath.cpp]
games: [Mirror's Edge, Alice]
---
## Problem
Every rotation reads a table of 16,384 sines. 9,667 of ours were not those of the PC, by at most 4.1e-7 (27 units in the
last place). No player sees it, but it is in every comparison of a turned thing with the PC.

## Cause
Ours worked out the angle in float. The PC (0x0116e630) keeps 53 bits until the sine is stored.

## Change
`UeMath` works out the angle and the sine in double (`detmath::sin_double`), then stores a float. One value is written by
hand: the sine of half a turn, 1.2e-16, is only the error of pi, and the processor of the PC reduces an angle with
fewer digits of pi than ours.

`sin_double` is not an overload of `sin`: a caller that holds a double would change without a word.

## Why it is safe
The table is filled once, at the first use: 16,384 sines. What reads it is unchanged and stays in float.

It moves the hash of every reference run, by last bits. Bring it in at the start of a round, with new references, and
not together with another change.

## Proof
The instructions of the PC, run on a real x86 processor in 53 bits, against the table: 0 of 16,384 values differ, 9,667
before (2026-12-24). The test `ue_sine_table_is_the_one_of_the_pc` keeps the checksum of the PC's table.

## Limits and reuse
Alice uses the same table. Its console original was not read, so for Alice this is no worse and not proved better. The
time to fill the table was not measured on the console. d909ff41 brought `detmath`; the repair is the commit that adds
this entry.
