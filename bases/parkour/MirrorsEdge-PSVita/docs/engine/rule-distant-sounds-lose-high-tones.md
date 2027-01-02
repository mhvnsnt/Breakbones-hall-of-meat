---
title: Distant sounds lose their high tones
kind: rule
scope: engine
status: host-proven
commits: [d903879c]
files: [src/core/sound_nodes.cpp, src/core/sound_nodes.h, src/core/audio_data.cpp, src/core/audio_data.h, src/core/audio_runtime.cpp, src/core/audio_runtime.h, src/vita/me_main.cpp, tests/unit/test_audio_runtime.cpp, tools/pc_function_bench/cases_nodes.py, tools/pc_function_bench/host_sound.cpp, tools/pc_function_bench/openal_low_pass.py]
games: [Mirror's Edge]
---
## Problem
Steps, shots, sirens and trains far away were as clear as near ones, only not as loud. 623 of the 686 attenuation nodes of the
prologue and chapter 1 ask for less.

## Cause
The radii of the filter were read and never used. The mixer only had the filter of the mix groups.

## Change
- Between two distances the level of the high tones falls in a straight line from 1 to 0 (`0x00b7dd60`). It multiplies with
  the mix group, and the filter gets at least 0.01 (`0x010d71b0`, `0x010dbcb0`).
- Several attenuation nodes above one wave multiply, in level and in high tones. Before, only the last one counted.
- The four radii of a node are drawn for each play when they have a range.
- `sound_far_tones_off.flag` in the data folder of the console leaves the high tones as they were.

## Why it is safe
A voice nearer than the first distance has the level 1 and skips the filter. Sounds without a place skip the whole node, as on
the PC. Nodes of the other game of this engine do not set the filter.

## Proof
- Function bench, case `sound_attenuation`: level and high tones, the same bits as the PC on 4,000 inputs, five curves.
  Before, 335 inputs differed in the level, by 0.0009 at most.
- `audio_mixer_a_distant_sound_loses_its_high_tones`: a tone of 5 kHz at 1,300 and 3,100 units from the listener, with a mix
  group, with two nodes, past the end, and with the switch.
- The slope: `tools/pc_function_bench/openal_low_pass.py PATH/wrap_oal.dll` runs the filter of the sound library of the PC game
  in the emulator against `low_pass_step`. The step of the filter differs by 0.045 dB at most on 510 levels at 44.1 and 48 kHz.
  Noise of 20,000 samples differs by less than 0.2 percent. Red with a wrong number in our formula.

## Gain
| Case | Host | Vita |
| --- | --- | --- |
| A wave with one channel, per sample (MEASURED) | 34.6 to 37.5 ns | not measured |
| A wave with two channels, per sample (MEASURED) | 44.2 to 55.7 ns | not measured |
| Most sounds at once (READ), the limit of the mixer | 32 | not measured |

## Limits and reuse
The library filters the direct sound with one pole, once, after the change of the rate, as ours does (`0x10037780` and
`0x10039028` of `wrap_oal.dll`). It rounds the level to a hundredth of a decibel, and that is the whole difference.

READ only: this is the software device of the library, "Generic Software". A sound card of that time with its own OpenAL driver
can have another filter. The library mixes at the rate of the PC's sound card, ours at 48 kHz: the level at 5 kHz is the same,
the tones above it differ a little when that rate is 44.1 kHz.
