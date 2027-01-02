---
title: The sounds of the Edge are read before they play, from the plan of the cook
kind: perf
scope: game
status: host-proven
commits: [1b5af963]
files: [tools/me_cook_audio.cpp, tools/deploy/recipes/cook.sh, src/vita/me_sp01_vita.cpp, src/core/me_sp01.cpp, src/core/audio_runtime.cpp, src/core/audio_prefetch.cpp, tests/unit/test_me_sp01_vita.cpp, tests/unit/test_me_audio.cpp, tests/test_me_zone_audio.py]
games: [Mirror's Edge]
---
## Problem
In the Edge the background of the places, the machines, the radio, a line of a policeman and some of her steps were read
from the memory card while they had to sound.

## Cause
The banks of the Edge had no plan. The game named its sounds by hand, one list for each checkpoint, made before the places,
the scripted sounds and the voices of the guards sounded.

## Change
- The cook writes the plan `@warm.<zone>` for the banks of the Edge too. A bank gets the plans of the zones it holds whole.
- A sound counts as placed when an actor of the level, a component or an action of its scripts names it, in any field. That
  is what plays it: a machine, `TdReverbVolume.StereoAmbient`, a scripted sound. Before, only ambient actors and the plain
  sound actions counted. The lines of `TdAIVoiceOverData` come beside them.
- The lists by hand are gone from the game. `test_me_zone_audio.py` refuses new ones.
- The cook reports the bytes of each plan and what the limit cuts.

## Why it is safe
The waves and the players of the sounds are the same. Only the moment of the read moves. A bank without a plan still plays,
from the cue names, with late reads.

## Proof
- `me_sp01_vita_continue_story`, seven checkpoints, and `me_sp01_vita_pt2_probe_and_pause_reload`: no wave is read after the
  plan is there, steps included. Red before, on the ambience and on a line of a policeman.
- `me_audio_sp01_rooftop_uses_resident_waves_after_intro`, with the reader of the console: 160 ticks of a run, two hits of a
  hammer come late, from the thread of the reader. No read on the game thread.

## Gain
Bytes of the plan in memory. The 16 MiB limit cuts nothing.

| Bank | Host | Vita |
| --- | --- | --- |
| Edge, first part, FRA / INT | about 3 to 4 MB before, 15.3 / 15.8 MB now | not measured |
| Edge, second part, FRA / INT | 3.3 MB before (FRA), 14.8 / 15.3 MB now | not measured |
| Flight, nine zones, FRA | 15.2 to 15.7 MB, as before | not measured |

The Edge now takes as much sound memory as Flight, about 12 MB more than before, inside the limit that was there. The time to
read the plan and the free memory on the console are to be measured.

## Limits and reuse
- Cook the four banks of the Edge again (`COOK_AUDIO=1`, 13 s each on the Mac). Those of Flight can stay.
- What does not fit: the plan goes in the order of the reader. Streams, short sounds, long sounds, ambience. A wave without
  room is passed over and the next smaller one is tried. While long sounds play, their rest takes room from the end of the
  list. A sound that is not there starts late, after the read of its first block by the thread of the reader.
