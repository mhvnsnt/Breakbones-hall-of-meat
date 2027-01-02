---
title: The flash of a full slow time starts unseen
kind: rule
scope: game
status: host-proven
commits: [fb9e9eee]
files: [src/core/me_parkour.cpp, tools/pc_function_bench/cases_touches.py]
games: [Mirror's Edge]
---
## Problem
When the slow time is full again, its flash (`TdHudEffect_ReactionTime`) was switched on one tick too early, with the
strength of the last flash.

## Cause
`activate_charged` set `bShowInGame` of the effect to true. The PC sets it to false there; the tick of the effect shows
it once it has a new strength.

## Change
The flag is false after the call.

## Why it is safe
Only this effect uses the function, and its tick sets the flag from the timers at each tick.

## Proof
Bench case `activate_charged` (0x012613c0): MEASURED, function bench: 400 of 400 inputs differ before the change,
now none.

## Gain
Host: a result equal to the PC. No time was measured.
Vita: not run.

## Limits and reuse
The case compares the function, not the picture on the screen.
