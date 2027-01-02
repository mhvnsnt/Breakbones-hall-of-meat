---
title: Each turn of a sound loop draws its wave and its wait again
kind: rule
scope: engine
status: host-proven
commits: [d903879c, aca008d4]
files: [src/core/sound_nodes.cpp, src/core/sound_nodes.h, src/core/audio_data.cpp, src/core/audio_data.h, src/core/audio_runtime.cpp, src/core/audio_runtime.h, tests/unit/test_me_sound_loops.cpp, tests/unit/test_audio_runtime.cpp, tests/unit/test_me_audio.cpp, tests/unit/test_me_ladder.cpp, tests/unit/test_me_captions.cpp, tools/pc_function_bench/cases_nodes.py, tools/pc_function_bench/host_sound.cpp, CMakeLists.txt]
games: [Mirror's Edge]
---
## Problem
A sound with a loop that Kismet starts repeated its first wave without an end and without a silence: the squeak of the
train wheels, the sirens, the metal gates, some winds. 75 cues of the campaign have a random choice or a wait below a loop.

## Cause
Our plan of a cue is made once, when the cue starts. The PC goes through the nodes again: when all the waves below a loop
have ended, every node there starts afresh (`0x00b7fe50`, `0x00b7fd90`). Only placed ambient actors with a wait did so here.

## Change
- A loop without an end with a random choice, a wait or a sequence below it makes a plan for one turn. When its waves have
  ended, the next tick starts the next turn, with new draws. The nodes above the loop keep what they drew.
- A loop with a count plays it once more than the number drawn, and draws the number (`0x00b7e130`).
- The random choice is that of the PC (`0x00b7ef20`): a child waits until all the others have played, the last one stays
  marked, and an empty slot is picked like another one and is silent (`0x00b7f0ef`).
  The cook counts it as an empty slot. For a day it counted it as a missing sound and refused every bank (`aca008d4`).
- `SoundNodeOscillator` (`0x00b7e2e0`) makes the level or the pitch swing: the helicopter, the transformers.
- A fade goes on while a wave waits for its delay.

## Why it is safe
- A loop straight over its wave keeps the path without a gap. The cooked data does not change.
- The next turn is drawn while the last one plays, and its waves are asked for then, by the read thread. Only the first part
  of a long wave is read ahead. If it is late, the mixer holds the voice, as for any other sound.
- The voices of a turn take the places of the voices that have ended, so the mixer thread asks for no memory.

## Proof
- Function bench, cases `sound_random` and `sound_oscillator`: the same bits as the PC on 4,000 inputs each.
- `me_sound_loop_train_wheels_draw_each_squeak_again`, five minutes of the cue of the Plaza. Before: 1 turn, 1 wave. Now: 61
  turns, all 6 waves, waits from 3 to 6 s, never the same wave twice in a row.
- `me_sound_loop_sirens_change_their_tone`: 1 tone before, 3 now, with lengths of 8 kinds.
- `audio_mixer_next_turn_of_a_loop_is_heard`: ten turns are heard in full, also when the mixer thread is 20 ticks behind.
- `me_captions_component_action_arbitration_stop_skip_and_corrupt_fallback` holds the count of the cook: red before `aca008d4`.
  `me_cook_audio` on the game data, FRA: Flight 393 "missing" sounds before and none now, and the banks of the tutorial and
  of the Edge are made too.
- `me_ladder_flight_12037_contact_mix` has new frozen levels for the ladder and the cistern, because the game was right: the
  sounds before them take other numbers from the one random stream. PC proof: function bench, cases `sound_random`,
  `sound_oscillator` and `sound_attenuation`. With the new draws and the distance filter switched off in a trial build all six
  levels are the old ones to 0.001 dB. The filter alone moves the ladder by less than 0.02 dB. The gains and the speech did not move.

## Gain
| Case | Host | Vita |
| --- | --- | --- |
| Turns of the wheels in five minutes (MEASURED), PC 3 to 6 s apart | 1 to 61 | not measured |
| Room for sounds (READ) | the same 16 MiB; a turn keeps only the first part of its wave, see [the room of played sounds](perf-room-of-played-sounds.md) | not measured |

## Limits and reuse
- The PC sees the end of a wave in its next tick, and so do we: one tick of silence between two turns.
- A loop with a count above a random choice repeats its first wave. No cue of the campaign has one.
- A wait that a placed ambient actor has itself keeps its former path (`update_cycles`).
