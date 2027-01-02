---
title: The fade track of a scene moves the fade of the camera, as SeqAct_CameraFade does
kind: rule
scope: engine
status: host-proven
commits: [b3e507b0]
files: [src/core/me_fade.h, src/core/me_fade.cpp, src/core/matinee.cpp, src/core/matinee.h, tools/pc_function_bench/cases_matinee.py]
games: [Mirror's Edge]
---
## Problem
Four scenes fade the picture to or from black, and ours showed the bare scene: the end of the canals (`Stormdrain_Std`,
black in 3 of its 10 seconds), two scenes of `Stormdrain_StdE`, and the end of the convoy chase (`Convoy_Chase`, 5
seconds). A fifth track, in `Edge_Pt2`, asks for 0.002 at most.

## Cause
`InterpTrackFade` was counted and dropped.

## Change
- `me_track_camera_fade` (`UInterpTrackFade::UpdateTrack` 0x00e46c20): the curve, held in 0..1, becomes `FadeAmount` of the
  camera of the player, with `bEnableFading`.
- `me_end_camera_fade` (`UInterpTrackInstFade::TermTrackInst` 0x00e50570): the end of the scene removes it, but for a track
  with `bPersistFade`. No map has one.
- `me_camera_fade` gives the amount and the colour to the renderer. `SeqAct_CameraFade` writes the same fields, so one
  drawing step serves both.
- The group of a director holds the controller of the player (0x00e4f380). In any other group the track does nothing.

The colour table draws it: `rule-camera-fade-in-the-colour-table`. The PC mixes the fade inside its tone mapping (constants 0x012d64e0, colour from 0x00b40670), on the linear colour after
the desaturation and before the display gamma and the colour curves: `colour (1 - amount) + FadeColor / 255 amount`. The
colour has no gamma conversion.

## Why it is safe
A scene that leaves without its end, by an unload or a restart, removes its fade too, so no picture stays black. That
part is our own rule. A scene without a fade track does nothing new.

## Proof
Bench cases `fade_track` and `fade_track_end`: 3000 inputs each, the same bits as the PC program. The value of the curve is
an input of the first. `me_scene_fades_the_camera_of_the_player` plays the real scene of `Stormdrain_Std`: half at 1.5
seconds, black from 3 seconds to the end, nothing after it. Not played.

## Limits and reuse
Any game with director scenes can use it. No sound fades with the picture: this game has no field `bFadeAudio`, and none of its 641 packages
places a `SeqAct_CameraFade`.
