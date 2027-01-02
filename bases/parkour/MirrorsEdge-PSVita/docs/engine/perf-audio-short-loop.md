---
title: A short loop for the voices that only play
kind: perf
scope: engine
status: host-proven
commits: [aac989d4, 29250dbd, d5a004ef, b7ea9e05, 69d91929]
files: [src/core/audio_runtime.cpp, src/core/audio_runtime.h, src/core/audio_data.cpp, tests/unit/test_audio_runtime.cpp]
games: [Alice, Mirror's Edge]
---
## Problem
At the worst places of the first Edge and Flight zones the mixer runs 7 to 9 million instructions per tick on an Apple M5, for 32 heard
voices. COMPUTED for the console at 0.8 instruction per cycle and 444 MHz: 25 ms of core 2 per tick.

## Cause
For each output sample the loop asked again if the voice is silent, fades, is muffled, is watched, which block it reads, and if
the wave ends. Nearly every voice answers the same each time. A voice too far to be heard went through it too.

## Change
- A voice with one or two channels that neither fades nor loses its high tones takes a short loop, as far as the next sample is in the same decoded
  block and the loop of the wave does not end. The old loop does the samples in between.
- The short loop works on 32 samples: first the place in the wave and the pair of samples of each, then the mix, four at a time with NEON.
  Its memory is 384 bytes on the stack, none per voice.
- A silent voice only adds its steps.
- A completed fade to a positive level keeps its target. The duration remains available to the next command.
  The mixer previously evaluated the envelope for every subsequent sample of a looping voice.
- A filtered mono IMA voice with a steady envelope advances its single low-pass state in sample order inside each
  decoded block. The scalar path still primes the filter and handles block boundaries, loops and terminal fades.
- ADPCM: one table gives the change of the value and the next index for each index and nibble (5.6 KB, once).
- A loop of a wave that is shorter than one step of the voice read past the end of the wave. It goes back to its start now.

## Why it is safe
The operations and their order are those of the old loop, and the place in the wave stays a double that grows by the same addition.
NEON takes a denormal as zero on the console: smaller than 1e-38, where one step of the output is 3e-5.

## Proof
MEASURED on x86: `audio_mixer_short_loop_gives_the_same_bits` plays the same voices through both loops (one and two channels, block edges,
loops of 1 sample and more, pitch 0.1 to 4, the end of the wave): 78,910,462 samples, 25,998,502 not zero, 0 different; 1,996 waves with a loop,
2,350 that ended. `audio_ima_decode_is_the_plain_algorithm` compares the table with the plain algorithm. 36 audio tests passed, 0 failed.
MEASURED on the code of the console compiler, NEON path, in an ARM emulator: 250 voices, 1,600,000 samples, 1,442,745 not zero, 0 different. The same
250 voices give 0 different in each of the three denormal modes of the processor that were tried. The place in the wave at the end is the same too. Not yet run on the console.
MEASURED on x86, `me_audio_office_short_loop_gives_the_same_bits`: the 690 cues loaded with the Office, played from its real bank, near and far, a
quarter of them fading in and a third fading out, up to 60 voices: 2,592,000 samples, 2,589,365 not zero, 0 different. The bank of Flight holds no Vorbis.
The case was red on Linux on 25 December, by its own fault: 222 of the 690 cues have the name of another one, and it put those in the order of their
addresses, which changes from run to run. The old loop differed from itself. In the runs that had the same order, both loops gave 0 different samples.
Equal names now keep the order of the linker.

## Gain
Host: MEASURED instructions per voice sample of the code of the console compiler, counted in the emulator, decoding included. The waves of
Flight have 24 kHz, so half a step of the wave for each sample of the output:

| voice | 24 kHz before | after | 48 kHz before | after |
|---|---|---|---|---|
| one channel | 153.8 | 26.6 | 182.3 | 34.6 |
| two channels | 197.4 | 39.0 | 254.1 | 54.4 |
| silent | 50.7 | 4.8 | 50.7 | 4.8 |

The table of the decoder alone takes 39 of the 182 instructions away. The run of the Office takes 415 ms of the mixer in place of 720 to 818 on
the host; 29 % of its voice samples fade or are muffled, which is far more than in play.

Vita: not measured on the console yet. COMPUTED for 32 heard voices at 24 kHz, 1,600 samples per tick, 444 MHz, 0.8 instruction per cycle (a guess,
the console decides): one channel 7.9 to 1.4 million instructions, 22 to 3.8 ms of 33.3; two channels 10.1 to 2.0 million, 28 to 5.6 ms.

### Chapter 4 train approach

The three g28 port logs record 1, 4 and 6 short grains plus 3, 12 and 20 silent recovery grains.
The first reports follow visibility of the train audio level by 620, 580 and 642 frames respectively.
They do not record per-voice CPU cost on the console.

On the host, a 30 Hz replay from `subway_traintunnel` to `Train_Ride_End` used a silent sink and the g28 SP04 bank.
Across ticks 2400 through 3199 the mean counts were 32.72 voices with completed fades and 22.75 with filtering.
These sets overlap. In one run per build, median mix time fell from 1104.5 to 419 microseconds.
All 5063 stereo block hashes matched. This measures host work only. Repeat on the device to measure shortages.

`audio_completed_fade_releases_the_per_sample_envelope` checks 128 looping voices with randomized pitch, filtering,
tick lengths and a final fade to silence against the scalar reference. The old code failed all 768 checks for
unnecessary envelope work. The randomized short-loop test compares 78,910,462 floating-point samples bit for bit.

## Limits and reuse
Generic. Active fades, filtered stereo, 3 or more channels, watched voices and Vorbis take the old loop. `amr::mixer_slow` sends
every voice through the old loop.
With `mixer_slow.flag` beside the data, the console takes the voice loop and the decoder of before from its start, and writes `ME mixer_slow=1`.
It goes when the console has decided.
