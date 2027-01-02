---
title: One picture less in the display queue would win 32 ms from the pad to the picture
kind: perf
scope: engine
status: proposed
commits: []
files: [src/vita/render.cpp]
games: [Mirror's Edge]
---
## Problem
A finished picture waits 25 ms in the display queue before its refresh, so every press shows later.

## Cause
There are three buffers and `displayQueueMaxPendingCount` is 2. When the work of a frame is short the queue is always full. One
picture is on its way to the screen, one waits, one is with the render thread and the GPU.

## Change
Not made. Set the count to 1 and keep the three buffers.

## Why it is safe
It is not yet. The waiting picture is what hides a long tick or a slow GPU frame.

## Proof
The model of [the late pad](perf-pad-late.md), on the same three console runs. It has no other proof.

## Gain

| Run | Read to picture, mean | Late pictures of about 17,700 |
|---|---|---|
| r13-2 | 114.1 to 82.0 ms | 71 to 239 |
| r13-1 | 114.0 to 82.0 ms | 73 to 249 |
| trial 12, whole flight | 114.2 to 82.1 ms | 103 to 278 |

- Host: only the model.
- Vita: not measured.

## Limits and reuse
Late pictures go from about 0.4 to 1.4 % of the frames. Try it again when the long ticks are gone or the GPU needs less than
its 27 ms.
