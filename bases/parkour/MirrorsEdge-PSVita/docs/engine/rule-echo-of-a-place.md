---
title: Each place has its echo
kind: rule
scope: game
status: host-proven
commits: [fe0dfe02]
files: [src/core/audio_echo.cpp, src/core/audio_echo.h, src/core/audio_runtime.cpp, src/core/audio_runtime.h, src/core/audio_data.cpp, src/core/audio_data.h, src/vita/me_main.cpp, CMakeLists.txt, tests/unit/test_audio_echo.cpp, tests/unit/test_me_audio.cpp]
games: [Mirror's Edge]
---
## Problem
Steps, shots and voices sounded the same in a hall, in a tunnel and outside.

## Cause
Nothing read `TdReverbVolume.Settings`. Our table called these settings harmless.

## Change
- **The place.** The volume of highest priority that holds the VIEW gives a type, a volume and a fade time (`0x00b42e24`,
  `0x00c10960`). Outside of all of them the level gives its own, `DefaultReverbSettings`. The background sound of a place
  goes by the pawn instead.
- **The change.** Only another type starts one (`0x01029ca0`). All values go to those of the new type in a straight line
  (`0x01029f10`). The level is twice the volume of the place, at most 1. The type Default has no echo.
- **The types.** 23 rows of ten numbers, at `0x01f6c230`.
- **Who echoes** (`0x010d7273`): a sound with a place, or of one channel, unless its group has `bNoReverb` (`0x00b77b28`).
  The radio voices are the only group that has it. Music and other sounds of two channels stay dry.
- **How much.** 0.707 of the level of the sound, from every side and at every distance, after its low-pass.
- **The echo.** One for all sounds, on the thread of the mixer (`audio_echo.cpp`). The input goes at half the rate through the tone
  of the place to a delay. Three stages of four delays make the first echoes, two more stages and eight lines that feed
  each other make the rest. The longer a line, the more it takes, and it takes more of the high tones. Air has its part.

`sound_echo_off.flag` in the data folder of the console turns the echo off.

## Why it is safe
A place without an echo gives the same samples as before, bit for bit. The game thread only chooses the place. When the sound
stops, the echo dies out and then costs nothing.

## Proof
- The sound library of the PC echoed a click with each type; we measured its answers and wrote our own echo to fit them.
  `audio_echo_is_near_the_library_of_the_pc` compares energies in three bands and four parts of the first 0.8 s, for the 11
  types that ten volumes or more use. A whole band is at most 2.0 dB off. All parts together are 3.3 dB off (root mean square).
- `audio_echo_goes_from_place_to_place_in_a_straight_line`, `audio_mixer_sends_the_right_sounds_to_the_place`,
  `audio_echo_dies_out_and_rests`, `audio_echo_does_not_depend_on_the_length_of_a_tick`.
- `me_audio_sp01_each_place_has_its_background` puts the view in five places of Edge: three types, each reached in its fade time.
- Five wrong programs are red: a shorter decay without the air, a change at each new volume, an echo that follows the
  side of the sound, one that forgets `bNoReverb`, one that takes music.

## Gain
| Case | Host | Vita |
| --- | --- | --- |
| The echo for 10 ms of sound | 44,300 instructions (MEASURED) | 0.24 ms (COMPUTED), not measured |
| Memory | 199 KB (MEASURED) | the same |

## Limits and reuse
- Not the echo of the library: another design with the same energy. Single echoes fall at other moments. From 50 to
  400 ms SewerPipe and Bathroom are up to 13 dB too loud in one band, where the original is 25 dB and more below its start.
- Underwater, Forest, Mountains and Plain are farther off. The campaign has one volume of these, a Plain.
- We look for the place ten times in a second, the PC in every picture. The change takes two seconds.
- Above 10 kHz the echo has almost nothing.
- 334 of the 335 volumes of the campaign were read. No recording of the game's sound exists yet to compare with.
