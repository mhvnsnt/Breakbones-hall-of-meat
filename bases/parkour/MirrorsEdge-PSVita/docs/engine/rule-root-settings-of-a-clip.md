---
title: A clip node can take the root of its clip away
kind: rule
scope: engine
status: host-proven
commits: [8c2c7f22]
files: [src/core/pose_plan.cpp, src/core/pose_plan.h, src/core/animtree.cpp, src/core/me_matinee.cpp, tools/pc_function_bench/cases_anim.py]
games: [Mirror's Edge]
---
## Problem
Some clips are made at a place of their own, away from the actor that plays them. Ours showed the body there: in the clip in
which a pursuit cop finishes her on the ground (`DiePursuitFinish`) her body was 110 units too low.

## Cause
Three settings of `AnimNodeSequence` were read nowhere: `bIgnoreRootOffset`, `bZeroRootRotation` and `bZeroRootTranslation`.

| Who has them in the campaign | Which |
|---|---|
| both clips of the slot `Custom_Canned` in `AT_C1P` and `AT_C3P`, and `AT_Valve` | `bIgnoreRootOffset` |
| the props of the scenes in Edge_Pt2, Escape_Off, Scraper_Heli, Scraper_Lobby and Subway_Roof | all three |

## Change
`ClipPose::clip_bone` follows 0x00d05080 in its order: the place of the root less its place at time 0, the root options
(0x00d03200), then the turn and the place set to nothing. An option that locks an axis takes the place of the first frame
itself, so a clip with root motion on all three axes stays as it was. A root without a track keeps its rest and none of
this. The rigs of the scenes read the same settings from their clip node.

This changes the game.

## Why it is safe
A clip without the settings runs the same arithmetic as before. The root is sampled once more only for a clip that asks for it.

## Proof
The bench case `clip_root` runs the PC function on 4,000 inputs, with every mix of the three settings and of the two root
options. All are the same, but for the last bit of a rotation that ours makes a unit again. The code before was red on 2,463.

Not played yet.

## Limits and reuse
The three axes of an option are alike in the case, as the scripts set them. `AnimSequence.bIgnoreInitialRootOffset` does the
same for one clip. No package of the game sets it, so ours does not read it.
