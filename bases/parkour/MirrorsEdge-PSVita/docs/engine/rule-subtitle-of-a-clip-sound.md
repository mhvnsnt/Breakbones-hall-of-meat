---
title: A sound of a clip has the subtitle priority of a story line
kind: rule
scope: engine
status: host-proven
commits: [f19511b4]
files: [src/core/audio_runtime.cpp, src/core/audio_runtime.h, tools/pc_function_bench/cases_scene.py, tools/pc_function_bench/host_anim.cpp, tests/unit/test_me_captions.cpp]
games: [Mirror's Edge]
---

## Problem

Two sounds with a subtitle can play at once. The one with the higher priority has the screen. A sound that a clip starts had priority 1 in ours and 10000 on the PC, so a story line kept its subtitle over any line from a clip.

## Cause

`UAnimNotify_Sound::Notify` (PC 0x00d08330) writes 10000 to `SubtitlePriority` of the new component at 0x00d0841c. Our notify took the path of `PlaySound`, which gives 1. The sound of a character (`0x012126c0`) does keep 1 on the PC.

## Change

`actor_play_sound` takes the priority as an argument, 1 by default. `audio_anim_notify` passes `me_notify_subtitle_priority`, 10000, for a sound of a clip and 1 for a character sound.

## Why it is safe

The priority is read only when a subtitle is chosen. It does not touch volume, voices or the limit of a cue. No sound of a clip in the campaign has a subtitle, so nothing changes in play. The rule holds for a cue that has one.

## Proof

- Bench case `notify_sound` (0x00d08330) now compares `SubtitlePriority` too: the same bit for bit on 4000 states.
- `me_captions_component_action_arbitration_stop_skip_and_corrupt_fallback`: a sound with the priority of a clip takes the
  subtitle from a plain sound. With 1 in its place the check is red. All six `me_caption` cases pass.
- `me_sp01_vita_continue_story` passes. These ran on the core of `me/gameplay-g15` 4f02e2af with the sound branch a58dd96a.
  The whole suite has not run.

## Gain

The rule of the PC in place of a known difference. No cost: one float in a call.

## Limits and reuse

The bench host writes the constant into its component. It does not run `audio_anim_notify`, so the choice between 10000 and 1 in that function is read, not measured.
