---
title: Never let the colour grade curve go down
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [3689acc0]
files: [src/core/me_post.h, src/vita/post_lut.h, src/vita/pc_post_math.h]
games: [Mirror's Edge]
---
## Problem
On the roofs of Flight, bright walls and floors showed green, sky blue, turquoise, purple and yellow patches. They came
and went with small moves of the player.

## Cause
A grade holds 16 slope and intercept pairs per colour channel. The last visible pair of two volumes of
`Escape_Ext_Lgts` falls from .98 at 14/15 to 0 at white. We followed it. The three channels of a bright surface pass
14/15 at different places, so each one dropped to black alone and left the colour of the other two. The exposure follows
the brightness of the view, so the place of the drop moved with the camera.

The PC does not show the stored pairs. It repairs them on every frame, after the blend between two volumes and before
it fills the two curve textures (`012D304C..012D3250`):

| Step, per channel, from the first segment to the last | |
|---|---|
| `top` | highest value at the start of a segment so far, from 0 |
| start and end of the segment are at or above `top` | keep the pair |
| the end is above `top`, the start is not | straight line from `top` to the end |
| the end is not above `top` | flat line at `top` |

It compares with the starts of the segments only. A step down from the end of one segment to the start of the next one
stays when that start is still above the start before. Texel 15 receives a copy of pair 14 (`012D3322`): the shader
reads texel 15 at white, so pair 15 of the package never shows.

## Change
`MePostCurve` makes the repaired pairs from the blended settings and is the only type that can evaluate a curve.
`PostLut` builds its table from it. The table is made at run time, so no scene needs a new cook.

## Why it is safe
A curve that rises keeps its pairs, bit for bit. The work is 45 segments per rebuild of the table, not per pixel.

## Proof
Unit test `me_transfer_grade_curve_never_falls` (made-up curve), red before the change: .24 instead of .93 near white.
`me_transfer_retail_world_and_camera` checks that the curve of the Flight world still reaches white.

Pictures of the PC game from the same cameras, highest value of each channel, 0 to 255:

| Camera | PC | Before | After |
|---|---|---|---|
| `r1_soft`, after the mattress | 251 248 247 | 255 255 255 | 251 248 247 |
| `r1_solar`, solar panels | 250 247 246 | 255 255 255 | 250 247 246 |
| `r1_solar2` | 250 247 246 | 255 255 245 | 250 247 246 |
| `r1_solar3` | 250 247 246 | 255 255 255 | 250 247 246 |

Of 290 complete curves in the 641 packages of the campaign, three fall by more than .02 in a visible segment: the two of
Flight and one of `Subway_Stat_Lgts`, by .033.

## Limits and reuse
- The PC first adds a display setting minus one to each slope. The captures fit a setting of 1, so it is left
  out here.
- Other UE3 games have their own grade; this one belongs to `FTdToneMappingPixelShader`.
