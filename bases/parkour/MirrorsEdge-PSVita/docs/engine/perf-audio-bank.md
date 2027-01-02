---
title: Pack the sounds of a level in one bank and warm it in the background
kind: perf
scope: engine
status: host-proven
commits: [371c65f3, 533402d5]
files: [src/core/audio_data.cpp, src/core/audio_prefetch.h, src/core/audio_prefetch.cpp, src/core/audio_runtime.cpp, tools/me_cook_audio.cpp]
games: [Alice, Mirror's Edge]
---
## Problem
Registering the sounds of a level took 3,795.505 ms on the Vita (direct start, build Q11), and a sound played for the
first time stopped the game while its file was read.

## Cause
One small file per sound wave, each opened to learn its format, on a card where an open is slow.

## Change
The cook writes one bank per level (magic `VAP1`) with a table of all formats and positions. Only the table is read
at start. A worker then reads the waves that the level needs, up to 16 MiB (`kMaxBankWarm`). `take()` never waits: a
wave that is not ready is read directly from the bank.

## Why it is safe
The worker has no pointer to the world, the mixer or the script. The bank is an optional input; loose files still work.

## Proof
Unit tests on the plan, the budget, misses, cancel and damaged banks. The mixed sound is the same with both sources.

## Gain
| Scene | Host | Vita |
|---|---|---|
| Mirror's Edge, sound registration, direct start | not measured | Q11 3,795.505, Q12 26.766 ms |
| Same tape, output underruns | not measured | Q11 789, Q12 0 |

Source: Q11 and Q12 hardware reports. The output refill also changed between them, so the underruns are not only due
to the bank. Later builds measured 335.976 ms (Q14) and 42.481 ms (W4) for registration; the cause was not established.

## Limits and reuse
Generic. The list of needed waves comes from the level's cues.
