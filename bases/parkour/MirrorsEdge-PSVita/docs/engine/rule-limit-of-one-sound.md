---
title: How many times one sound may play at once
kind: rule
scope: engine
status: host-proven
commits: [589a0d29]
files: [src/core/audio_limit.h, src/core/audio_runtime.cpp, src/core/audio_runtime.h, src/core/audio_data.cpp, src/core/audio_data.h, tools/pc_function_bench/cases_sounds.py, tools/pc_function_bench/host_sound.cpp, tests/unit/test_me_audio.cpp]
games: [Mirror's Edge]
---
## Problem
Cries of Faith, a wire fence or shells on the ground could play over themselves many times.

## Cause
The game read the limit of a sound and used it nowhere.

## Change
Each start of a sound (`UAudioComponent::Play` 0x00B6A240) goes through 0x00B7DA60.
- The sound cue keeps the sounds that play in slots. A new sound takes the slot that was given back last. A component that
  plays again keeps its slot, with a new start time.
- With more than `MaxConcurrentPlayCount` in the slots (16 by default), the sound in the first slot stops if it is older than
  `timeToLive` (0.5 s), or if there are more than `AbsoluteMaxConcurrentPlayCount` (20).
- The first slot is not always the oldest sound. It can hold the new sound, which then stops at once.
- The time is `RealTimeSeconds`, which slow motion does not stretch.
- One start can stop one sound, no more.

A placed ambient sound counts from the start of its level, heard or not.

| Sound | At once | Time |
| --- | --- | --- |
| Faith: hard, medium and soft cries | 1, never 2 | 0.8 s |
| Wire fence, snatch, death | 1, never 2 | |
| Shell on the ground | 1, never 2 | 0.0001 s |
| Bullet that passes | 4, never 5 | 0.6 s |
| Steps and clothes of guards, body falls | 8, never 11 | 0.5 s |

Four levels place one sound more than 20 times: the hard wind of the tutorial (24), the water of the Stormdrain (35), the
air conditioners of the Mall (25) and the vehicles of the Convoy (22). On the PC the emitters above 20 are silent from the
start, and so are they here now. The 39 small machines of the Scraper have a limit of 40.

## Why it is safe
Story lines stay: all but one have the default limit of 16. `A_VO_Combat_C2_1_Merc_Cue` has the limit 1, so only the
same line over itself stops it.

## Proof
- Bench: `cue_limit` (0x00B7DA60) and `cue_sound_ends` (0x00B7DB80), the same on 4000 states each, slots and free slots included.
- `me_audio_sp00_first_course_has_no_cold_wave_variants`: four winds of the tutorial stop, the first one and then three new ones.
- `me_audio_limit_of_one_sound`: the case of a cry without game data.
- `me_captions_component_action_arbitration_stop_skip_and_corrupt_fallback` made its sound cue without the three fields, so its limit was 0.
  It now has the defaults of the class that 0x00B7DA60 reads: 16, 20 and 0.5 s.

## Limits and reuse
- Cost: a walk over at most 40 slots when a sound starts. Not measured on the console.
- A sound that the limit stopped stays silent on the PC too, also when she comes near (read, not run). The auto play of an
  ambient sound (0x00B6A4D0) runs only when the components of its actor are updated: once while its level is added
  (0x00E8FA30, called by 0x00B848A0 and by the start of the world 0x00B820D0), and again when the actor moves
  (0x00C12050, 0x00C12F50) or its scale or hidden flag is set (0x00C18A90). No distance is looked at. A placed wind that
  stands still never gets a second call. An emitter that moves would come back on the PC and stays silent here. The game has none: of the 8,666
  ambient sounds in 413 packages none has a `Base` or a physics, and none of the 9,534 object variables of the scripts names one.
- A sound that the PC starts without a wave to play counts there until its next update, and never here.
- The limit applies to Mirror's Edge only.
