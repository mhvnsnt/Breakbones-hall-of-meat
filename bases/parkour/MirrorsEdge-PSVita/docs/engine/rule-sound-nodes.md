---
title: The sound nodes of Mirror's Edge, and the high tones that a wall takes away
kind: rule
scope: game
status: host-proven
commits: [16b79213, 78461ed7]
files: [src/core/sound_nodes.cpp, src/core/sound_nodes.h, src/core/scripted_sound.cpp, src/core/scripted_sound.h, src/core/audio_data.cpp, src/core/audio_runtime.cpp, src/core/audio_prefetch.cpp, CMakeLists.txt, tests/unit/test_me_audio.cpp, tests/unit/test_audio_runtime.cpp]
games: [Mirror's Edge]
---
## Problem
Slow motion did not change the pitch of a sound. No cue lowered the others for a moment, a sound had no attack and no release,
and a shot in a room had the same tail as one in the street. Nothing muffled a sound: neither a wall nor a sound mode.

## Cause
A cue is a graph of nodes. We read the nodes of the engine and let those of the game (`TdSoundNode...`) pass without doing anything.
The mixer had no filter.

## Change
Each node follows its `ParseNodes` on the PC:

| Node | PC | What it does |
| --- | --- | --- |
| `TdSoundNodeADSR` | 0x0122a810 | the level over the life of the sound, shortened when the sound is too short |
| `TdSoundNodeSlowMotion` | 0x01229060 | the speed of the world gives the volume or the pitch |
| `TdSoundNodeRelativePosition` | 0x0122b8f0 | the sound is beside its actor, or beside the eyes of its actor |
| `TdSoundNodeMixGroup` | 0x012292a0 | the sound belongs to groups, and is silent when none of them exists |
| `TdSoundNodeDuckTrigger` | 0x0122b2a0 | the start of the sound lowers some groups for a time |
| `TdSoundNodeAttenuation` | 0x0122ae80 | a second, straight fall over the distance at the start |
| `TdSoundNodeInsideOutside` | 0x0122b7d0 | the tail of a room or the one of the street, by the place of the sound |
| `TdSoundNodeVelocity` | 0x0122be20 | was there; its curves take the rounding of the PC, and it counts the time of the slow world |

- The mix groups of the sound device move at each tick (0x011c8620), after the nodes: a sound that lowers others is heard one tick
  before them. The groups `Indoor` and `Outdoor` follow the place of the player (0x012c41da).
- The pitch of a voice stays between 0.4 and 2 (0x010d7217).
- The high tones: `LowPassAdjuster` of the sound mode, the groups, and `OcclusionFilterDuckLevel` of a scripted sound behind a wall
  (0x00b65f00, 0x00b65d20) give one number for each voice. At least 0.01 of a tone of 5 kHz is left (0x010d724f). A filter of one pole
  does it in our mixer.
- `AudioPrefetch`: its enum `State` has the name `ReadState` now. Nothing else changes there.

## Why it is safe
Only the cues of Mirror's Edge read these nodes and pass the filter. A voice with all its high tones does not run it.

## Proof
- Function bench: `sound_envelope`, `sound_slow`, `sound_place`, `sound_velocity`, `mix_tick`, `mix_fade`, `mix_fade_high`, `mix_node`, `mix_duck`,
  `sound_far`, `sound_side` and `sound_high` give the same bits as the PC on 4,000 inputs each.
- `audio_mixer_muffled_voice_loses_its_high_tones`: a tone of 5 kHz keeps the asked part within 0.01, one of 300 Hz more than 95 %.

## Limits and reuse
- Not proven: the sound of the filter against the one of the PC. Its sound library filters in its own way, and only the level at 5 kHz is known.
- Not proven: these nodes in a level. When these two changes were written nobody had listened to them. The time of the filter on the console
  is not measured.
- How the PC chooses the place of `TdSoundNodeInsideOutside` is given to the bench by the case.
