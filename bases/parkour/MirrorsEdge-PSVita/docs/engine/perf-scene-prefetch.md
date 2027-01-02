---
title: Read the next zone while the current one is played
kind: perf
scope: engine
status: host-proven
commits: [9b59992e, 45108fc5, 70c6ab87, 0e8a85ec, 7d795aca]
files: [src/vita/scene_prefetch.h, src/vita/me_main.cpp, src/vita/scene_texture_stream.cpp]
games: [Mirror's Edge]
---
## Problem
At a zone change the player waits for the scene file, its LOD file and its textures to be read from the card.

## Cause
The files are needed only at the change, but the next zone is known from the start of the current one.

## Change
A worker thread reads the next scene file, then its LOD file, in private memory. A second thread reads textures that
the next zone does not share. The game joins the worker before using the result. Before each step the free heap and
the free system memory are compared with fixed limits (`fits_startup`, `fits_live`, `fits_stage`); if the LOD file does
not fit during play, it is read just after the old zone is freed.

## Why it is safe
The worker never touches the world, the script or the GPU. Only the owner publishes the result, and only when it is
complete. When memory is short or the read fails, the normal blocking load runs.

The limits compare totals, and a fragmented heap can hide that no hole is large enough. During play the renderer needs
the system memory, so a read that the heap cannot hold gives up (`SceneFallback::None`). Before the first renderer and
after the old one has stopped, the large arrays can use kernel blocks instead.

## Proof
Unit tests `me_streaming_geometry_live_handoff_and_serial_fallback` and `me_scene_resume_prefetch_matches_sp01_story_order`;
`me_scene_load_survives_a_fragmented_heap` for the read that gives up and the one that uses kernel blocks.

## Gain
| Scene | Host | Vita |
|---|---|---|
| Mirror's Edge Pt1 to Pt2, wait for geometry | not measured | 5,498.338 -> 0.413 ms (Q12 to Q13) |
| Same, whole gap in the natural route | not measured | 30,613.929 -> about 12,129 ms (whole builds) |

Source: hardware reports of Q12 and Q13. The first line is the join time itself; the second includes other changes.

## Limits and reuse
The next zone must be known, and there must be room: about the size of the files plus 48 MiB of heap. If the player
reaches the end before the read is finished, the wait is only shortened.
