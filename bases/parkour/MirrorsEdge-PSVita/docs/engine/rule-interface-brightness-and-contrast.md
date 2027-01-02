---
title: Brightness and contrast of the options
kind: rule
scope: game
status: host-proven
commits: [975efe25]
files: [src/vita/post_lut.h, src/vita/render.h, src/vita/scene_app.cpp, src/core/ui/data.cpp]
games: [Mirror's Edge]
---

## Problem
The two lines of the video page did nothing, and were disabled.

## Cause
The renderer has one gamma, and no contrast.

## Change
The script turns the lines into a gamma, 2.0 at the default, and a contrast, 1.0 at the default. The gamma goes to the
last pass. The contrast minus one is added to the slope of each curve of the grade before the curve is repaired
(0x012D2A59 to 0x012D2BBD). The table is built again only when one of them changes.

## Why it is safe
At a contrast of 1 the table is the same. Without the real menus no script sets a value and the gamma stays 2.2.

## Proof
MEASURED on the host: the values that the scripts set after each line, and the table that follows a change of contrast
(test_me_transfer). The picture on the console is not measured.

## Limits and reuse
The menus themselves are drawn after that pass, so they keep their colours.
