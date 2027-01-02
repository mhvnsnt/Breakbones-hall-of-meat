---
title: Record every frame of a run in memory and write it outside of play
kind: perf
scope: engine
status: host-proven
commits: [55cce2ee, d737069a]
files: [src/vita/frame_probe.h, src/vita/frame_probe.cpp, src/vita/scene_app.cpp, tools/frame_probe.py, tools/perf_check.py]
games: [Mirror's Edge]
---
## Problem
An average frame time does not show where a run was slow, and writing a log line per frame makes the run slower.

## Cause
A write to the card blocks. With one log line per presented frame, the wait was 7.86 ms, for 2.30 ms of real GPU wait
(att18, Alice, d5c30728).

## Change
`FrameProbe` reserves 32,768 records of 96 bytes at start (3 MB, 18 minutes at 30 FPS). Each frame stores its times
(tick, script, collision, animation, skin, draw, GPU), the player position, draws and triangles. Records are written to
`ux0:data/MirrorsEdge/frames` only when the pause menu opens or a scene ends. `frame_probe.py` gives the summary, the worst
frames with their position, or a CSV. `perf_check.py` compares the logs of two builds (FPS, p99, boot, heap), and also
fails on an actor that was not drawn.

## Why it is safe
Memory is fixed, nothing is formatted during play, and the oldest frames are lost first; the reader is told how many.

## Proof
Unit tests `frame_probe_writes_each_frame_once_across_scenes`, `frame_probe_keeps_the_last_frames_and_counts_the_lost_ones`
and `frame_probe_off_records_nothing`.

## Gain
| Scene | Host | Vita |
|---|---|---|
| Cost of the probe itself | not measured | not measured |

This is a tool, not a gain.

## Limits and reuse
Leaving with the PS button loses what was not written. A file `frames.off` in the data folder turns it off. GPU times
go from submission to completion, so they contain waits.
