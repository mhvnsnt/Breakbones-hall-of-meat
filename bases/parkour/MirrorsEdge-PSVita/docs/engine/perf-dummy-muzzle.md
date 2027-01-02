---
title: Retain the dummy gun mesh and reuse its local muzzle socket
kind: perf
scope: game
status: host-proven
commits: [c0c9364c0]
files: [src/core/me_parkour.cpp, src/core/me_sp01.cpp, src/core/world.h, src/core/animtree.cpp, tests/unit/test_me_glass.cpp]
games: [Mirror's Edge]
---
## Problem
An invisible shooter could decode a gun mesh on its first shot and evaluate a static socket every tick.

## Cause
On the PC [the dummy pawn fires from its muzzle](rule-invisible-shooter-muzzle.md).
The flash component supplies the world position even when the shooter has no visible body.
The third-person gun moves with the marker, but its local socket stays fixed.

## Change
Retain the third-person meshes named by dummy weapon actions during story preparation. Cache the
socket and mesh import transform per gun component, checking the mesh asset and socket name on use.

## Why it is safe
Recompute the component-to-world matrix each time, including on attachment before the first shot.
Invalidate cached sockets on component reset, level removal and world release.

## Proof
`me_glass_dummy_gun_fires_from_its_muzzle` exercises the shot origin. Flight with route seeds 1 to 3
matched the reference tick and camera files on all 49,331 ticks.

## Gain
Host median exclusive world time in After_Office fell from 77.551 to 75.796 microseconds over
2,973 paired ticks for the combined CPU changes. Vita first-shot latency has not been measured
on this branch.

## Limits and reuse
Use only for unanimated dummy guns. A weapon with a moving socket needs its live pose.
The host time does not establish how much synchronous decoding the console avoids.
