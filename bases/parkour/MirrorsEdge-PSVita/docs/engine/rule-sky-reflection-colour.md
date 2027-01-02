---
title: Bake the reflection of the sky with its own mean colour
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [6673d389]
files: [tools/me_diffuse_material.h]
games: [Mirror's Edge]
---
## Problem
City towers, the plaza and outdoor metal were too grey and too dark beside the PC.

## Cause
A baked image has no view direction, so the cook puts one flat colour in place of each reflection: grey .18. The cube picture of the
sky, `CM_GenericOutdoors`, is blue and lighter.

## Change
For that cube only, the flat colour is its mean over the half in front of the surface: .293 .357 .583. All other cubes keep grey .18.

## Why it is safe
A baked colour only: same meshes, same draws, same image sizes, no work at run time. A drawn reflection was tried and dropped: it was no
nearer to the PC than this colour (branch me/reflection-measure).

## Proof
36 views beside the PC, gap of 255 on the pixels that change: E0 35.62 to 34.93, E2 56.03 to 53.41, E6 30.88 to 29.78. In the Office
only the city behind the windows moves. Cooked before and after: 143 of 637 material lines change in E0, 140 of 768 in E2, geometry the same.
Test `me_material_graph_only_the_outdoor_reflection_is_blue`.
The cases `me_material_graph_retail_selected_permutations` and `me_material_graph_flight_readback_and_budget` expected the old grey.
They now compute each colour from the graphs in the packages of the PC game (`Escape_Intro` #3599, `Edge_Pt1` #2898, `Escape_Off_Bac` #715
and #716, `Escape_Intro_Bac` #4681) with the colour of the sky, to 0.00001. In the cooked scenes two facades turn blue, the others stay nearly grey.
`me_material_graph_facades_are_grey_paint_under_the_sky` computes how blue from the pictures of the PC: `M_BD_16_04` 1.7 codes and
`M_BDR01_03` 1.5, `M_BDR01_01` none, because its switch turns the reflection off.

## Limits and reuse
Since [the highlight of the light map](rule-highlight-of-the-light-map.md) every cube gives its own mean. The two colours above stay for tools that
compile a graph without its pictures.
Not seen on a console yet. Four small views in E0 get worse by .3 to 3.5 on less than 2 % of the picture. Indoors three objects use the
sky cube and turn a little bluer: the frosted glass of the Office doors, one desk part, the steel bin. Another game gives its own cube and mean.
