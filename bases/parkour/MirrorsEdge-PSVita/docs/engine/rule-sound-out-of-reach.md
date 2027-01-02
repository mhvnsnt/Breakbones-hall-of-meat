---
title: A sound that starts out of reach never starts
kind: rule
scope: engine
status: host-proven
commits: [66d5adb7]
files: [src/core/audio_data.cpp, src/core/audio_runtime.cpp, src/core/natives_audio.cpp, tools/pc_function_bench/cases_writer.py]
games: [Mirror's Edge]
---
## Problem
Ours started every sound that a script asks for, wherever the player was. A far one took a voice at volume zero, and one
that lasts could be heard later, when she came near. On the PC that sound does not exist.

## Cause
`AActor::HearSound` (0x00ef4480) asks the cue whether it is audible (0x00b76d90) before it makes the component.

## Change
`sound_reach` gives how far a cue carries (0x00b76c80): the largest `MaxRadius` of its nodes in their order, 524,288 units
from a looping node on, and 524,288 for a cue without a radius. `PlaySound` starts nothing when the player's view is
farther than that. Not played.

## Why it is safe
- The reach is read once, when the cue is captured. A sound asks one distance, and a far one now costs nothing more.
- Only `PlaySound` asks it, as on the PC. The sounds of components, of scenes and of the map start as before.

## Proof
Bench case `sound_near`: a cue with a mixer, a loop and two radii, half of the places within three units of the limit,
the same bit for bit.
`me_audio_sp01_sound_interrupts_and_moving_sources` expected a sound at a zero place to go with the actor from anywhere. READ: the exec
function takes the place of the actor only when the script leaves the parameter out (0x00ef8799), and the reach is asked before the zero is
read as "the actor" (0x00ef44cf, 0x00ef453a). So a zero that is given is silent far from the origin, and goes with the actor near it.
`me_flight_sounds_of_a_collected_actor_end_as_on_the_pc` played its sounds from actors at the origin, out of reach of the player (0x00ef4480).
The actors now stand at her place, and every check of the test is as before.
`me_voice_manager_does_what_the_pc_function_does` counts sounds, and its PC rows count the calls of `PlaySound`, before the reach is asked.
She now stands among the speakers: 400 queues, 101 lines, none differs.

## Limits and reuse
- The PC also bends the way through portal volumes and tests walls when `bCheckSoundOcclusion` is set. No map of the game has
  such a volume and nothing sets that flag.
- The PC reads a radius that is a range at nine tenths of it, ours takes the middle. The 34 ranges
  named after a radius in the packages have two equal ends, so the two agree there.
