---
title: The last pass reads a table of 256 levels and scales nothing
kind: rule
scope: engine
status: host-proven
commits: [29c32ad1]
files: [src/vita/post_lut.h, src/vita/render.cpp, src/vita/render.h, shaders/grade_direct_f.cg]
games: [Mirror's Edge]
---
## Problem
The last pass runs on every pixel of every frame, effects or not. It costs 13 instructions and 4 reads.

## Cause
It reads a table of 4096 columns. For that it first scales the colour, so that 0 and 1 fall on the middle of the first and
the last column. The scene has the size of the display and 8 bits, so only 256 places of that table are ever read.

## Change
`PostLut::direct` makes a second table of 510 columns, from the big one: columns 2k-1 and 2k both hold what level k gave. A
bilinear read at k / 255 falls in the middle between the two, whatever the filter does, so the program needs no sum.
`grade_direct_f`: 11 instructions and 4 reads. A fade, a death, a hit, a fast run and the added light keep their programs
and the big table. `table_shift_off.flag` gives the old pass back.

## Why it is safe
The big table is not touched. A scene of another size than the display takes the old pass. 4 KB more, written with the big
table, only when the colours change.

## Proof
The channels do not mix, so 256 levels in three channels are the whole cube of colours. 100 grades, exposures, display
gammas and fades drawn by chance, 76,800 colours, both reads with the 8 bits of the filter of the GPU: at most .059 of 255
apart (.058 in the 32 darkest levels), .011 in the mean. After the rounding to 8 bits 1.1 % lie one step apart, none more:
the old pass itself was that far from its table.

Real pictures: 49 views, 41 of chapter 1 (packages E0 to E3 and E6 to E8) and 8 of the tutorial, each with the grade of its place, both
ways on the bytes of the scene: at most 1 of 255 apart, .0295 in the mean in the worst view, under 3.3 % of the values one step apart.

The unit test `me_transfer_table_of_256_levels_gives_the_same_picture` holds the check of the cube. The renderer passes the syntax
check of the console compiler.

Cost, COMPUTED from the compiled programs: 2 instructions less on 960x544, .26 ms in every frame. Not measured on the console.

## Limits and reuse
Any last pass that reads one table per channel from an 8-bit scene of the size of the display can use it.
