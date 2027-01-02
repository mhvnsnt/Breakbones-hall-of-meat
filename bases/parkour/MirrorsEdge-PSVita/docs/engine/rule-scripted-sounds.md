---
title: Scripted sounds play on every target, go down behind a wall and end with their longest wave
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [bfaccf5a, 3fa70189, 16b79213, 78461ed7]
files: [src/core/scripted_sound.cpp, src/core/scripted_sound.h, src/core/audio_runtime.cpp, src/core/audio_runtime.h, src/core/kismet.cpp, src/core/natives_engine.cpp, src/core/natives_engine.h, CMakeLists.txt, tests/unit/test_me_audio.cpp]
games: [Mirror's Edge]
---
## Problem
A helicopter or a radio behind a wall was as loud as in the open. A sound with several targets, as the wheels of the
metro, played on the first one only. The next line of a dialogue came too late.

## Cause
`SeqAct_TdPlaySound` (PC `0x0125c030`) was only written in part: first target, no test for a wall, and a wait of the
`Duration` of the cue, which counts its delays and clicks.

## Change
- The cue plays once on each target. A controller stands for his pawn. The sound follows its target.
- `SoundOcclusion` (`0x00b65860`): at the interval of the action, a line from the sound to the listener. When it is cut the
  volume goes to the level of the action (0.3) in its fade time, and comes back the same way (`0x00b65c20`).
- `longest_wave` (`0x0125be60`): the action waits for the longest single wave of the cue.

- A target is heard once at each linked offset, turned with the target (`0x0125c300`). Without a target nothing reads the offsets.
- A Stop ends the oldest sound of its cue on each target, whoever started it (`0x0125c570`).
- While a scripted line is spoken (groups `VOMain`, `DialogueRadio`, `DialogueFaith`, `DialogueOther`) the script `SetSoundMode` lowers the other
  sounds, for the length of the line and 0.3 s more.
- Behind a wall the high tones go down too, to `OcclusionFilterDuckLevel`: see [the sound nodes](rule-sound-nodes.md).

## Why it is safe
An action without an interval is never tested. The volume goes through the gain that the mixer already has for sounds that
change with speed.

## Proof
- Function bench, cases `sound_occlusion`, `sound_ramp`, `longest_wave`: the same bits as the PC on 4,000 inputs each.
- `me_audio_sp01_sound_interrupts_and_moving_sources`: two targets give two sounds. A voice under the floor goes to 0.3
  of its volume, in the open it does not change. Two offsets give two sounds, two Stops end them one after the other, and the sound mode
  is 2 while the line runs.

## Gain
| Case | Host | Vita |
| --- | --- | --- |
| Line tests, for each sound that asks | 1 per interval (0.2 s or more) | not measured |

## Limits and reuse
- `LowPassMultiplier` is not read. Its default is 1 and no level sets it (names of all 641 packages).
- Lines chained on `Finished` come earlier than before, and so does what they start.
