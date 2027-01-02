---
title: Do not skin characters that are out of view or did not move
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [96ad42c0, 439abb30, 5ab81f08, b301045a]
files: [src/vita/me_characters.cpp, src/vita/me_sp01_vita.cpp, src/vita/scene_app.cpp]
games: [Mirror's Edge]
---
## Problem
Cinematics place many skeletal actors, and most of them are behind the camera or stand still.

## Cause
Each skeletal actor was posed and skinned on every frame, even with the same pose as before.

## Change
- An actor out of the view is not skinned. When it comes back, its vertices are made before it is drawn.
- Each of the two frame buffers remembers the pose and placement of its vertices; the same input skips the work.
- At most three enemies get new vertices per frame (`kNpcSkinBudget`), chosen by need and distance; the others keep
  their last ones.
- Props at rest (flags, tools) keep their vertices.

## Why it is safe
There are two buffers, so an actor is skipped only if **that** buffer has the right pose; comparing with the last frame
shows an old pose every second frame. The world pose, used by script for sockets and hits, is not skipped.

## Proof
Unit test `me_sp01_skin_chunked_direct_cached_and_retained_match_scalar` compares kept vertices with new ones.

## Gain
| Scene | Host | Vita |
|---|---|---|
| Any | not measured in isolation | not measured in isolation |

## Limits and reuse
The idea is general, but the code is in Mirror's Edge files. The budget for enemies changes the animation of far
characters; the other parts do not change the picture.
