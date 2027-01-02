---
title: The skip of a cutscene fades the sounds of the player controller
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [4c5fcb3e]
files: [src/core/audio_runtime.cpp, src/core/audio_runtime.h, src/core/matinee.cpp, src/core/matinee.h, src/core/me_player.cpp, src/core/me_world.cpp]
games: [Mirror's Edge]
---
## Problem
After the skip of a cutscene, its dialogue and its subtitles went on.

## Cause
The skip moved the Matinees to their end and dropped the captions once. The dialogue of most
cutscenes is not on a Matinee track: Kismet plays it with `SeqAct_PlaySound` and no target. Nothing
stopped those sounds, and their next line brought the subtitles back.

## Change
`SkipCutscene` moves the Matinees to 0.01 s before their end, then fades the sounds of the controller
over 0.5 s (`AudioRuntime::stop_controller_sounds`). A Kismet sound without a target belongs to the
controller. A caption ends with its sound. The seek itself stops no track sound: it ends with its
Matinee, as on the PC. The native `TdPlayerController.StopSounds` uses the same function. It stopped the
sounds of every actor before.

## Why it is safe
Sounds that belong to another actor (a policeman, a lift, the ambience of the level) go on, as on the
PC. Nothing in the rule names a map or a sound.

## Proof
- PC, `SkipCutscene` 0x011c3910: seek with jump to the length less 0.01, then StopSounds(None, 0.5) on
  the audio components of the controller. The sound track 0x00e4ed20 stops nothing on a jump.
- `me_flight_skip_ends_the_voices_and_subtitles`: the retail intro of Flight. The voices of Faith and
  Merc and the subtitle are gone 17 ticks after the skip. Without the change they go on.
- `me_captions_component_action_arbitration_stop_skip_and_corrupt_fallback`: controller, other actor
  and Matinee sounds, with and without a fade.

## Limits and reuse
The news voice of the first lift of Flight (`A_VO_News_25_Female`, 13.1 s) goes on after the ride and into the
next cutscene when nothing is skipped. That is kept: no Kismet action of the PC game stops it, and the
sound mode of a cutscene (7) does not lower its group, DialogueAI. This comes from the packages and
the code, not from a recording of the PC sound. A skip of that cutscene ends the voice.
