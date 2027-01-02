---
title: Keep the draw list and its order while the scene shows the same things
kind: perf
scope: engine
status: proposed
commits: [55f0b0a0, 5f95ad26, 7feb027e]
files: []
games: [Mirror's Edge]
---
## Problem
Not in g18, to come back as its own change with a console number. Each frame of a streamed chapter writes the whole list of
scenery draws again, reads the material of each draw and sorts them by state of the GPU. On the console that sort takes .52 to
.70 ms (trial 13).

## Cause
Nothing says whether the list is still the one of the frame before.

## Change
None in the code. The speed release cb21ba35 had it behind a switch, off by default: the list was written only where a level
changed, and the opaque and masked order stayed while no draw showed something else. The merge of that release into g18 left
its code and its switch out, by order of the pilot on 25 December 2026.

## Why it is safe
As it was, it is not safe here. An entry of its list knows one body for each draw. Since g17 one car or one person of the street
is drawn for several wearers, each with its own place and its own test of what the camera sees, so a kept order would show old
wearers. The new way to make the order also ran with the switch off, so a fault in it would be in every frame.

## Proof
The proof in c80cdef4 is about draws with one body each. A new version needs a case with several wearers for one draw, against
the order made from nothing.

## Gain
- Host: 34 to 99 % of the frames kept their order on the way of Flight, without wearers.
- Vita: never measured. Computed: at most .5 ms on a frame that keeps its order.

## Limits and reuse
The commits stay in the history of the branch. Start from them, not from nothing.
