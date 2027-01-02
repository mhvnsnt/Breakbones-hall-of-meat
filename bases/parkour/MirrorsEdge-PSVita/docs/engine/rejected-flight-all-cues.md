---
title: Warming all loaded cues exceeds the Flight budget
kind: rejected
scope: game
status: rejected
commits: []
files: [src/vita/me_sp01_vita.cpp, src/core/audio_runtime.cpp]
games: [Mirror's Edge]
---
## Problem

Paper still has 18 bank fallbacks in the first 900 frames after warm-up.

## Cause

The loaded packages include shared cues and alternate sound variants. File size priority can crowd out imminent voices.

## Change

Discarded two trials. Enumerating all linked cues produced over 1,600 wave candidates for the checkpoint plans and 35 Paper fallbacks on an immediate start. Selecting Office cutscene cues explicitly still left 14 after warm-up.

## Why it is safe

Retain the original Paper plan and the synchronous fallback. Do not remove sound variants, change playback order or increase the 16 MiB allocation.

## Proof

Run me_pad_bench for the 900-frame Paper tape with ME_CHECK_AUDIO=1. In the FRA VAP1 index, sum encoded lengths for distinct wave indices under every start cue in the baseline .trace plus Death_Fall and Death_Impact. This takes 20,307,820 bytes against 16,777,216 available. The retained build again reports 18 reads.

## Gain

| Scene | Host fallback reads after warm-up | Vita |
| --- | --- | --- |
| Rooftop | not measured | not measured |
| E3 | not measured | not measured |
| Plaza | not measured | not measured |
| Paper | 18 → 14 in discarded trial | not measured |

## Limits and reuse

A future approach would need to prove a safe lifetime for each wave under overlapping playback. The full linked set is too broad for this map.
