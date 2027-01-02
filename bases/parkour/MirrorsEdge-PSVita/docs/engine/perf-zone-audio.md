---
title: Cook ordered audio warm plans for chapter zones
kind: perf
scope: game
status: host-proven
commits: [d5524bd9]
files: [tools/me_cook_audio.cpp, src/core/me_audio_start.h, src/core/audio_data.h, src/core/audio_runtime.cpp, src/core/audio_runtime.h, src/vita/me_main.cpp, src/vita/me_sp01_vita.cpp, src/vita/me_sp01_vita.h, tools/me_pad_bench.cpp]
games: [Mirror's Edge]
---
## Problem

The short E3 replay had no cold audio reads. Holding the same idle input
for 1,740 frames produced 31, including four glass impacts. Continue also
read the opening plan before replacing it with a checkpoint plan.

## Cause

The cue lists in 66d34119 covered two saves. They missed randomized
impacts, body sounds and music outside the original tapes. Packed IMA
playback reads and checksums a whole wave on a miss.

## Change

The chapter cook indexes references through reflected object fields,
structs and arrays in resident packages, including shared player assets.
It combines these with Kismet actions, ambient placements and resident
exports selectable by script. The inventory expands each cue to its wave
variants. Tiers account for continuous player sounds, cutscenes, music,
weapons, impacts and ambient loops. Within a tier, reference count,
encoded size and inventory order break ties.

Each reserved VAP1 cue row named `@warm.<zone>` holds ordered wave IDs.
Sizes, checksums and offsets stay in the existing wave table. The boot
hint comes from the same save or tape as the restore. A late Continue
can replace the worker before play starts. OpeningAudio uses campaign
order and package layers to cover the first streamed transition.

## Why it is safe

The cook visits property pointers without replacing them. The runtime
does not play voices or advance the random generator during warm-up.
It reserves at most 16 MiB including mixer-owned encoded data. Each
logical key counts separately even if it shares a disk offset. Oversized
candidates leave space for later waves. Only unused worker buffers can
be retired. Missing waves still use the normal loader.

## Proof

Cook the chapter with `me_cook_audio ROOT OUT --chapter sp01b --sets all
--plain PLAIN --loc LOC --lang FRA` and repeat for INT in a fresh output.
Both banks passed payload, cue-order and caption readback. Two FRA cooks
produced identical VAP1 and VST1 files.

Compare against 3dbbc851 with `ME_CHECK_AUDIO=1 me_pad_bench ROOT STAGE
CHAPTER PAD FRAMES PREFIX` using the wave5-props tapes, SP01a for roof30
and move30, SP01b for the rest. Compare the trace, drawn rows and prop
files with `cmp` and CSV columns 1, 8 and 9 on every frame. All matched.
Extend the 240-frame E3 MEP2 sample to 1,740 identical frames, updating
the count. Its trace and state hash also matched (`28df1f25601de763`).
Paper still trips the zero-read check.

For load bytes, wrap host `pread` with `-Wl,--wrap=pread`. Identify the
bank descriptor from the VAP1 header at offset zero. Sum successful
returned byte counts on that descriptor, including the header and index,
through the benchmark warm-up barrier. This includes superseded plans.
These are application reads, independent of the OS page cache.

Run `python3 tests/test_me_zone_audio.py` and the unit cases
`me_audio_vap_warm_budget_applies_to_inline_worker_and_checkpoint_reloads`,
`me_sp01_vita_flight_office` and
`ME_CHECK_ZONE_AUDIO=1 amr_unit_tests me_sp01_vita_flight_pope_exit_and_direct_restore`
with the cooked Flight stage. The last test loads every variant of the
glass, door, soft landing and primary music cues without a new bank read.

## Gain

| Tape | Frames | Host bank bytes at load | Host reads after warm-up | Vita |
| --- | ---: | ---: | ---: | --- |
| roof30 | 970 | 31,120,338 → 31,120,338 | 0 → 0 | not measured |
| e3 | 240 | 24,281,345 → 16,976,652 | 0 → 0 | not measured |
| e3 extended | 1,740 | 24,281,345 → 16,976,652 | 31 → 0 | not measured |
| cp_plaza | 900 | 28,558,085 → 16,976,652 | 0 → 0 | not measured |
| paper | 900 | 16,940,505 → 16,976,392 | 18 → 6 | not measured |
| move30 | 920 | 31,120,338 → 31,120,338 | 0 → 0 | not measured |

## Limits and reuse

Rebuild the chapter banks for checkpoint coverage. Old VAP1 banks use
the opening fallback. Edge's separate banks have their plans since
[the plan of the Edge](perf-edge-sound-plan.md).
The priority rules use this game's sound groups, layer suffixes and
asset families. They estimate likely usage, including forced exports.
Paper's full cue set exceeds the budget. Recheck load time, memory,
worker completion and fallback reads on hardware before judging frame
time. Host proof waits for completion. Gameplay never waits for a wave.
