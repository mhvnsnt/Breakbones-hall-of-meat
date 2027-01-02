---
title: Keep the best of the passes of the BC1 encoder
kind: format
scope: engine
status: host-proven
commits: [ebdb8aea, c2b1d655, 09678e74]
files: [src/host/bc1_encode.h, tests/unit/test_me_material_graph.cpp, tests/unit/test_me_scene.cpp]
games: [Alice, Mirror's Edge]
---
## Problem
Small coloured or pale squares, 4 by 4 texels, in cooked images that are nearly plain. They showed first on the
plastic strips of Flight.

## Cause
The offline encoder places the two endpoints of a block on the main axis of its colours, then moves them once by least
squares. On a block whose colours differ by one step the least squares solution can lie far outside. After rounding, the
second pass was kept without a comparison, up to 57 of 255 away from the source.

## Change
The encoder adds up the error of each pass and keeps the better one. A tie keeps the second pass, as before.
A third try takes two neighbouring steps of each channel, so that the colour at one third between them is the mean of the block. One
step alone is up to 4 codes off, by another amount in green than in red and blue: a plain grey got a tint.

## Why it is safe
The encoder keeps a pass only when its own sum of the error is not larger. The decoder opens an endpoint with c x 255 / 31, the
encoder with the bits repeated, one code apart at most. So in the decoded picture a few blocks still get slightly worse, see the
billboards below. The format, the size and the number of mips do not change. The BC3 images
use the same colour blocks.

## Proof
`me_bc1_nearly_plain_block_keeps_its_colour` is red on the old encoder. On two million nearly plain random blocks the
largest error goes from 57 to 6, and the blocks that are off by more than 12 go from 58169 to 0.
Third try: over the 256 plain greys the mean squared error of a texel goes from 13.0 to 1.5, and no block of 800,000 random ones gets
worse. `me_bc1_plain_grey_keeps_its_hue`: at most 2 codes off. The grey facade `M_BDR01_01` was 1.25 codes off in green.
The four billboards of `me_scene_campaign_retail_billboards_and_domes`, decoded, old and new encoder: 24 of 9,216 blocks get slightly
worse and 1,732 better. The mean squared error falls on each: 12.56 to 12.35, 23.29 to 23.20, 7.33 to 6.88, 20.69 to 19.34.
That case held the output of the old encoder. It now asks for the colour of the material within 2 codes. In the middle of the
orange billboard that is 255 150 4: the old encoder gives 255 149 0 and is red, the new one 255 149 5.

## Gain
In Flight 803 of 1066 cooked images change. In 132 of the 801 that are not strips some blocks change by more than 16 of
255: 1561 blocks of 738304. The most are in `M_MallStoreFront_02` (31% of its blocks) and two advertisements.

## Limits and reuse
The names of cooked images hold their hash, so a comparison with a cook from before this change shows most images as new.
