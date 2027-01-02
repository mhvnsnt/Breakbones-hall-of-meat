---
title: Each placed sound is its own, and the 32 loudest waves have the channels
kind: rule
scope: game
status: proposed
commits: [e392dcfb, 6f784e0e, 4e30c35a]
files: [src/core/me_world.cpp, src/core/audio_data.cpp, src/core/audio_data.h, src/core/audio_runtime.cpp, src/core/audio_runtime.h, src/vita/me_main.cpp, tests/unit/test_audio_runtime.cpp, tests/unit/test_me_audio.cpp]
games: [Mirror's Edge]
---
## Problem
A level has hundreds of machines, lamps and vents that hum. Those that come from one prefab were one sound: only the first
that started was heard, so most machines near Faith were silent. When many sounds played, the 33rd stopped the oldest one
of the lowest priority, however near it was.

## Cause
The actors of a prefab share the audio component of their template in the package. The PC gives each loaded actor its own
copy of the components (`0x011106a0`). We did that for meshes, not for `AmbientSound`.

The PC also has no limit when a sound starts. `UAudioDevice::Update` (`0x00b70200`) sorts all the waves at each update by
their level at the ear, adds 1 for `bAlwaysPlay`, leaves out those under 0.0001, and plays the loudest `MaxChannels`, which is
32 in its settings.

## Change
- Each placed `Engine.AmbientSound` has its own component.
- The mixer keeps up to 128 sounds and gives 32 channels to the loudest waves at each tick (`AudioMixer::choose_channels`).
- What a wave without a channel does follows `0x00b6b340`. The wave of a `SoundNodeAmbient`, or of a component with
  `bShouldRemainActiveIfDropped`, goes on unheard and comes back. **Any other wave ends, also in a loop.** The node over it is not
  told, so that loop never turns again (`0x00b77a63`).
- The sound group of the cue decides which waves come first. Its row in `Engine.AudioDevice.SoundGroups` replaces `bAlwaysPlay`
  and `bUberAlwaysPlay` of the component (`0x00b6fc54`, `0x00b6fc66`), also when the row says no. The first bit adds the 1. A wave
  with the second bit is never ended, and takes part in the ranking even when it is silent (`0x00b77b78`). The radio, the voices
  and the convoy have both bits. The music, the helicopter and the big loops have only the first. So a hall of machines cannot
  cut a line of the story (`AudioGroups::load`, `AudioRuntime::channel_rules`).
- An emitter out of reach costs one distance per tick.

**Off by default until its cost is measured.** `own_sounds.flag` on the console, `ME_OWN_SOUNDS=1` on the host, turns it on.

## Why it is safe
With 32 waves or fewer the choice returns at once and the samples are the same as before. Other games keep the old limit.
The game thread chooses, and the mixer thread gets the result as a command, so both count the same waves.

## Proof
- `audio_mixer_the_loudest_waves_have_the_channels`: 40 loops, 32 channels, with the same samples from the tick, from commands
  and from commands on a thread. Three wrong programs are red in it: a loop that waits, `bAlwaysPlay` ignored, a mixer
  thread that is not told.
- `me_audio_no_loop_cuts_a_line_of_dialogue`: 40 loops around her, each half a point louder than speech, and one line of each voice
  group of the first level. It needs game data. The line of Faith (7.20 s) and the line of the radio (2.40 s, the voice between two
  clicks) are heard and end at their own length. With 40 loops of a group that also comes first, the line of Faith is not heard, as
  the ranking of the PC says, but it is not cut. Four wrong programs are red in it: the bits of the component, as before (the line
  of Faith ends in its first tick), no endless wave, the bits of group and component added, and only the endless bit of the group.
- `me_audio_every_placed_sound_is_its_own`: the sounds that play at three places of each zone, against the rule of the PC
  computed in the test. It needs game data. It passed on this port on 25 December, and passes
  with `ME_AMBIENT_SHARED=1` as the check of the old rule. A sound counts as lost only inside the smallest reach that the PC can
  draw for it (`0x00B7DD60`). `ME_AMBIENT_COST=1` also counts the instructions.

## Limits and reuse
- A line can still be too quiet to be heard: `bAlwaysPlay` adds 1 to the volume, no more. A loop that is louder by more than 1 comes first, on the PC too (READ).
- No case covers the place in the ranking of a silent wave that is never ended.
- **The cost on the console is not measured.** The limit is 0.3 ms per frame.
- We stop a placed sound out of its reach and start it again later. The PC lets it go on in silence, so its place in the wave differs.
- A wave that repeats without a new draw has no loop of its own in our plan. If one such wave of a placed sound with several waves is
  lost, it comes back when the player leaves the reach and returns. On the PC it does not.
- The addresses come from the disassembly of the PC program. No recording of the PC compares the choice yet.
