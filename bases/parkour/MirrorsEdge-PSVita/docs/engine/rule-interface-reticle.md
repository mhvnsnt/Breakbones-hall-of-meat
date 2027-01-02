---
title: The reticle follows its option while the game runs
kind: rule
scope: game
status: host-proven
commits: [975efe25]
files: [src/core/me_world.cpp, src/core/me_world.h, src/vita/scene_app.cpp]
games: [Mirror's Edge]
---

## Problem
The option was read once, and its middle value, "with a weapon only", was the same as "always".

## Cause
The console draws its own mark, from a flag of our profile.

## Change
With the real menus the mark follows the rule of TdSPHUD.DrawLivingHUD: the value of the option, and never in a
cinematic, with the buttons ignored, in the zoom, or with the sniper rifle.

## Why it is safe
Without the real menus the telemetry says -1 and the flag of the profile rules as before.

## Proof
MEASURED on the host, tools/me_settings_check.py: the three values, with and without a weapon.

## Limits and reuse
The pictures of the mark: rule-marks-of-the-middle.md.
