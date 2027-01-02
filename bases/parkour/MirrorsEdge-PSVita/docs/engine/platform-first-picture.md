---
title: Show the first picture of a start after its two longest ticks
kind: platform
scope: engine
status: host-proven
commits: [94bca4ec]
files: [src/core/audio_runtime.h, src/core/audio_runtime.cpp, src/vita/scene_app.h, src/vita/scene_app.cpp, src/vita/me_audio_bridge.h, src/vita/me_main.cpp, tests/unit/test_audio_runtime.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
The first tick after a load is the longest of a start: 146 ms at `Office_AfterCS` (MEASURED on the Vita, trial 12). The
second one builds a policeman there. The first picture came between the two, so the player saw it stand still.

## Cause
The first draw went out with the first tick. Only starts at the checkpoint `Rooftop_Action` kept the loading image for one
tick more, by the name of the checkpoint. Their sound did not wait: it began with the first tick.

## Change
Every start keeps the loading image for one tick more (`SceneFramePipeline`). The first draw goes out in the join of the
second tick. Until then the output of the sound is held (`hold_output`): the ticks stay in their slots, in order, and the
mixer renders none of them. The sound of tick 1 is let go when its picture has been handed over.

## Why it is safe
The game ticks as before: only the draw and the mix wait. No sound is lost, and none is cut. The output lets go by itself in
a flush, at the end of the program, and when half of its 64 slots are full.

## Proof
- `audio_runtime_held_output_keeps_its_ticks_and_loses_none`: nothing is heard while it is held. After each of the three ways to
  let go, every sample of every tick is heard.
- `me_sp01_vita_first_submission_waits_once_and_drains_short_replays`: the first draw goes out in the second join, and the
  sound is let go there.
- To be checked on the Vita: the first picture and the first sound of a start.

## Gain
Not a gain in speed. The two ticks are as long as before, behind the loading image.

## Limits and reuse
`hold_first_slow.flag` brings back the old rule. A report on the first ticks of a start says which are behind the loading image.
