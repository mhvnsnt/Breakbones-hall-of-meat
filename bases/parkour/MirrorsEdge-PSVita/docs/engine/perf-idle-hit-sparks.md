---
title: Share the camera transform across idle hit emitters
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [c0c9364c0, a24ac4af4]
files: [src/core/me_hud_sparks.cpp, src/core/field_row.h, src/core/me_hud_effects.cpp]
games: [Mirror's Edge]
---
## Problem
The four HUD slots each inverted the same pawn transform even when no sparks were visible.

## Cause
The [PC hit effect](rule-hud-hit-sparks.md) moves all four emitters with the camera.
Skipping every write to inactive components changed four stored translations at frame zero.

## Change
Cache slot and component fields by class generation. Read the eye and inverse pawn transform once per
tick. Active emitters use the normal placement path. Idle slots at the eye skip the angle calculation,
and matching idle slots share their translation. Keep writing the translation and rotation.

## Why it is safe
The cache lasts one tick for transforms. A slot retaining a nonzero origin still uses its saved
direction. A new hit places the component before attachment and activation.

## Proof
With both boot and route seeds set to 1, 2 and 3, the CPU branch matched gameplay-g21-green on
49,328 Flight ticks, including actor motion, camera and render timestamps. All 27 full-world hashes
sampled every 2,000 ticks from frame zero matched after the idle writes were restored.

## Gain
Host median exclusive world time fell from 85.158 to 78.473 microseconds across 49,331 paired ticks
with only the route seed set. This measures the CPU branch as a whole. Vita timing is pending.

## Limits and reuse
Invisible components can still be read by scripts. Preserve their fields even when their particles
are asleep. The timing runs shared WSL with builds.
