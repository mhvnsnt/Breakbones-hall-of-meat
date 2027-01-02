---
title: Reusing a placed prop bound across clip samples
kind: rejected
scope: engine-in-game-file
status: rejected
commits: []
files: [src/vita/me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem

Even a stationary prop can have a moving skeleton.

## Cause

capture_props samples a looping clip at world time times its rate. A fixed component matrix says nothing about the next local bone positions.

## Change

Discarded placement-only reuse for animated clips. Keep the existing per-bone traversal.

## Why it is safe

No bound across all clip samples is proved. A false rejection could suppress LastRenderTime and affect gameplay.

## Proof

Inspect the alice_pose call in Sp01VitaCharacters::capture_props. It depends on world time even when the placement is unchanged. The retained path passed byte comparisons on all four tapes.

## Gain

| Scene | Host capture_us | Vita |
| --- | --- | --- |
| Rooftop | not measured | not measured |
| E3 | not measured | not measured |
| Plaza | not measured | not measured |
| Paper | not measured | not measured |

## Limits and reuse

Revisit only with a bound over the full interpolation and hierarchy. [The sphere of the whole clip](perf-prop-clip-bounds.md) is one. Reuse from the placement alone stays rejected.
