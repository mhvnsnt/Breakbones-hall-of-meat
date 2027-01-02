---
title: The mixer of the next zone keeps the volumes and the background sound
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [2ae73a53]
files: [src/core/audio_runtime.cpp, src/core/audio_runtime.h, src/core/zone_ambience.cpp, src/core/zone_ambience.h, src/vita/me_sp01_vita.cpp, tests/unit/test_me_audio.cpp]
games: [Mirror's Edge]
---
## Problem
Found by reading. The second part of chapter 1 has a sound bank of its own, and its mixer replaces the first one. The new
one began with the volumes of the game file. The volumes that the player chose for the main sound, the music and the
speech were lost until the next death or loaded checkpoint. The sound mode and the lower level of the rooms seen from the
street were lost too, and the background sound of the place where she stood stayed silent until she entered another one.

## Cause
The PC has one sound device from start to end, and script writes the volumes in it (0x00fa2e7b, 0x00b6dd00). Script does
that at the login, in `TdPlayerController.ClientRestart` and in the sound settings. None of these runs at a zone change.
We make a mixer for each bank. `me_tick_zone` starts a background only when she enters another place (012C3E60).

## Change
- `AudioRuntime::device_state` gives what the game has set on the device: volumes, fades, mix groups, sound mode, mute.
- `AudioRuntime::continue_from` puts it in the new mixer, after `bind`, which writes the main volume.
- `me_zone_in_new_mixer` starts the background of the place where she is.
- If the new bank does not open, the old one opens again with the same state.

## Why it is safe
Only `Sp01VitaSession::restart_audio` calls it, and only a zone with a bank of its own goes there. Both mixers live in the
same world, so the clock of the fades and the rows of the groups are the same.

## Proof
`me_audio_sp01_each_place_has_its_background` sets three volumes on the first roof, makes a new mixer and plays two seconds.
All 32 gains must be the same and the background must play. Without the two calls 30 gains differ and it is silent.

## Limits and reuse
- The case makes the new mixer itself. The zone change of the Vita program was compiled, not run.
- The background fades in again from nothing. On the PC it goes on. The echo of the place comes back in its own fade time.
- Voices and music are not carried over by this rule.
- Changes the game, not played yet. A game that changes its bank in one world can use the same two calls.
