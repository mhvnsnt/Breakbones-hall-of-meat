---
title: Each place has its background sound, and the sounds of the other side go down
kind: rule
scope: game
status: host-proven
commits: [f4723631, 857ea241, e57986d6, 3d742385]
files: [src/core/zone_ambience.cpp, src/core/zone_ambience.h, src/core/audio_runtime.cpp, src/core/audio_runtime.h, src/core/audio_data.cpp, src/core/audio_data.h, src/core/me_parkour.cpp, src/core/me_sp01.cpp, CMakeLists.txt, tests/unit/test_me_audio.cpp]
games: [Mirror's Edge]
---
## Problem
The city, the rooms, the corridors and the air ducts had no sound of their own. Inside, the street was as loud as outside.

## Cause
Only the timer of the PC function `0x012c3e60` was written. Nothing read `TdReverbVolume.StereoAmbient`.

## Change
- Each 0.4 s, the place with the highest priority that holds the pawn (`0x00c0f170`) fades its loop in, the last one
  fades out (`0x012279b0`, `0x01227990`).
- From a room to the street or back, the groups `IndoorAmbient` and `OutdoorAmbient`, `OutdoorAmbientProps`, `Helicopter`
  go to 1 or 0.15 in 0.6 s. The 1 replaces the volume of the settings: `OutdoorAmbientProps` starts at 1.3 and has 1 from
  the first place on (`0x012c4169`), 2.3 dB less.
- Each place owns its sound component.

## Why it is safe
The sounds use the voices, fades and reads that the mixer already had. No converted data changes.

## Proof
- Function bench, case `zone`: the same bits as the PC on 4,000 inputs. Red before, the function was not there.
- `me_ladder_flight_12037_contact_mix`: the volumes of the nodes and of the groups for the cistern, the ladder and the speech
  on the first roof of Flight. Without them the levels are those of the build before, to 0.001 dB with the same draws.
- `me_audio_sp01_each_place_has_its_background`: five places of Edge one after the other, the fades, the loop, no voice
  taken from another sound.

## Gain
| Case | Host | Vita |
| --- | --- | --- |
| Voices in a place / during a change (COMPUTED), limit 32 | +1 / +2 | not measured |
| Most voices at once in the test (MEASURED) | 22 | not measured |

## Limits and reuse
- Kept from the PC: two places of the same name in two levels count as one; a place that she enters again before its fade
  is over goes silent.
- The level makes the first roof of Edge a room, so its outside sounds are at 0.15, on the PC too.
- In the Tutorial the two loops are empty in the data of the game.
- The echo came later: [the echo of a place](rule-echo-of-a-place.md). The low-pass of the groups and the mix groups `Indoor` and `Outdoor` came later: [the sound nodes](rule-sound-nodes.md).
