---
title: The clips of a scene call their steps, breath and blows
kind: rule
scope: game
status: host-proven
commits: [6f78ffe7, 2c368173]
files: [src/core/me_matinee.cpp, src/core/me_matinee.h, src/core/matinee.cpp, src/core/audio_runtime.cpp, tests/unit/test_me_sp01_vita.cpp, tools/pc_function_bench/cases_contact.py]
games: [Mirror's Edge]
---
## Problem
The scenes played with the engine had their music and their voices, but not the sounds of their clips: no steps, no breath and no
rustle of clothes of the player, no steps and no blows of the men. In the maps of the game 46 clips of scenes have such events,
961 in all, and every one is a sound. Nearly all the chapters open with one.

## Cause
A scene does not play a clip, it writes the place of the clip at each tick. The function that does it here took the pose and
nothing else. On the PC the same step also calls the events between the old place and the new one.

## Change
It follows the machine code of the PC (GOG addresses).

- 0x00E50E20: at each step of the scene, every clip between the two times is moved from its old place to its new one. A jump
  of the scene calls nothing, nor does a clip played backwards. A clip that loops first goes to its end, then starts again.
- 0x00D04500, 0x00D02990: an event at the start of a step is called, one at its exact end waits for the next step.
- The rig placed in the level and the player are on one connector of the scene, and the PC plays the clip on both. So **each event of
  hers is called twice, as on the PC**. A step and a breath are heard from her only, a plain sound from both. 0x012BE6D0, 0x012BE9A0: her
  arms play the clip, and her whole body when the scene has one for it. She listens in cinematic mode only.
- An event on a bone of an actor of the scene now finds the bone. It would have been at the origin of the world.

## Why it is safe
- A step without an event costs one comparison for each clip of the scene. Nothing is done outside a scene.
- All the events in the maps are of the three kinds of sounds. Another kind would be dropped, with a note in the log.

## Proof
- `me_flight_opening_scene_is_heard`: 26 steps, 22 breaths and rustles, 2 sounds in the opening scene of chapter 1. The PC called 28, 23
  and 2 while it loaded that chapter, and 2 steps and 1 breath belong to every load. Without the change the case finds none.
- The opening of chapter 3 fits the same count: 26, 30 and 8 on the PC, twice what its clip has.
- `me_scene_clip_calls_its_events`: the limits of a step, a cut clip, a faster one, a loop and a reversed one.
- Bench case `scene_clip`: the three functions run for real on 2,500 steps, the same events in the same order. Before
  the second commit 16 of 1,500 steps differed: an event exactly at the start of a clip that loops, or exactly at
  its end. The place of a loop is now computed in double, as the PC does.
- The clock of the clips was compared with the machine code for the 1028 keys of the maps: nothing to change.

## Limits and reuse
- What the player hears was not compared with a sound recording of the PC, only what is called and when.
- One of the two plain sounds of chapter 1 is asked at the origin of the world, too far to hear: it names the bone `Hips`, and the
  body of the rig has a single bone. A missing bone gives the origin on the PC too (0x00D1AA00).
- **The console has more voices to play in these scenes.** Not measured on it.
