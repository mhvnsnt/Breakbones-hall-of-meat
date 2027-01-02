---
title: A screen that rolls a text gets a picture that can be read
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [0820575b]
files: [tools/me_diffuse_material.h, tools/me_sp01_cook.cpp]
games: [Mirror's Edge]
---
## Problem
The news on the screen of the first lift of Flight could not be read. The player stands in front of it for the whole ride. Six more lifts have
the same screen.

## Cause
Two things, READ in the graph `P_SP04.NewsCasts.M_ElevatorNewsCasts_01`. The light of the screen is
`lerp(frame picture, news picture, mask) * Color`, and a Panner moves the news by .05 of its height per second.
1. The cook refused the Panner and took the bare news picture: white, without its frame.
   [rule-sliding-pictures](rule-sliding-pictures.md) repaired this part.
2. The picture was 64x128, by the usual limit of 128. The PC has 512x1024.

[The sizes by need](rule-pattern-apart.md) take surfaces that light falls on, so they never reach a screen.

## Change
`graph::rolling_text`: a solid surface that only gives light, and that shows two pictures, one moved by a Panner and one that stands, each where
a third picture says. Such a screen may have a picture of 4 times the usual side, here 256x512. No material is named.

## Why it is safe
Only the cook changes. The test over all chapters lists the materials that the rule takes: the news of the seven lifts and nothing else.

### Cost
The picture of one lift takes 90,112 bytes instead of about 5,600 (MEASURED on the cooked files of zone E0 of Flight), in one or two zones for each
of the seven lifts. The console draws the same surface with the same shader; its time was not measured.

## Proof
- `me_material_graph_a_surface_that_slides_has_a_still_picture` walks the ten chapters: 396 materials slide or turn, and the rule takes the seven
  `ElevatorNewsCasts` only.
- The same test was red with a first rule that asked only for a Panner: it also took 13 others, among them the far water, the sky and a
  sculpture of chapter 9.
- Zone E0 of Flight cooked before and after: one row of `materials.tsv` changes, that of the lift screen. The text in its picture can be read.

## Limits and reuse
- The text stands still, on the PC it rolls. A picture for each step would take hundreds of them; it needs a shader with two pictures.
- The advertisements of the lifts stay at 64x128: large letters, and 12 pictures each.
