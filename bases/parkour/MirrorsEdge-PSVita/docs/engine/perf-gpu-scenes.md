---
title: Time every GPU scene of a frame without the wait for the screen
kind: perf
scope: engine
status: host-proven
commits: [7135d44c, 25643bf4, 140db2f43]
files: [src/vita/gpu_scenes.h, src/vita/gpu_scenes.cpp, src/vita/gpu_scenes_gxm.h, src/vita/gpu_scenes_gxm.cpp, src/vita/render.cpp, src/vita/scene_app.cpp, tools/gpu_scenes.py]
games: [Mirror's Edge]
---
## Problem
The GPU times of the frame probe start before the CPU records anything and end with the last scene, which waits for
the screen. They fill the frame whatever the GPU did, so they cannot tell the price of a picture effect.

## Cause
GXM gives no clock of the GPU, only a word in memory when the vertex or the fragment work of a scene is done. One pair
of these for a whole frame, and a last scene that waits for a free screen buffer, hide the work.

## Change
`gpu_measure.flag`. Every scene (world, haze, glare, lens, last picture, and their cheap forms) has its own pair of
notifications. One thread above all others waits for them in the order of drawing and notes the time. Pictures are shown
at once, torn, without a wait. The CPU holds 30 frames a second itself, before the frame starts, so the game takes the
same steps. The records go to `frames/<run>.gpu` where the frame probe writes its own file, and `tools/gpu_scenes.py`
reads them. With the word `empty` in the flag, each frame has one more scene of 16 by 16 pixels without a triangle: its
time is the error of the method. The two GPU fields of the frame probe stay 0 in such a run.

The fog of a level and the flash of the slow time are scenes of their own too (`fog`, `flash`). Before, no pair was given to them and their
time was counted in the scene drawn after them.

The second views (`small`, `mirror`) and the picture of the smoke (`smoke`) are scenes before the world. A frame can now
hold 16 scenes, and a record is 232 bytes. The reader takes the older records too, with 15, 14, 13 or 11 scenes. A scene
beyond the sixteenth ends without notifications. The frame then stops the watcher at the sixteenth, and only the bit in `made`
tells of the rest. The reader counts such frames ("without all scenes"). Before, nothing checked the bound.

## Why it is safe
Without the file there is no thread, no memory and no notification more, and the calls to GXM are the same as before.

## Proof
Unit tests `gpu_scenes_pace_holds_thirty_and_catches_nothing_up`, `gpu_scenes_file_holds_each_frame_once_and_counts_the_lost`,
`gpu_scenes_a_frame_with_too_many_scenes_keeps_the_first_sixteen` (five wrong programs are red in it)
and `tests/test_gpu_scenes.py`. All files compile for the Vita. No console run yet.

## Gain
| Scene | Host | Vita |
|---|---|---|
| Cost of the measure itself | not measured | not measured |

This is a tool, not a gain.

## Limits and reuse
Times are seen by the CPU. Vertex work that ran under the fragments of the scene before is seen at the end of these, not
earlier. The bits `waited` tell which ends were there before the thread came for them. How late the thread wakes cannot
be told. Never read a frame rate from such a run.
