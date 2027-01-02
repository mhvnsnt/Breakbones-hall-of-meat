---
title: Sparks, dust and sound of the doors that a Matinee breaks open
kind: rule
scope: engine
status: host-proven
commits: [9af50667]
files: [src/core/matinee.cpp, src/core/matinee.h, src/core/me_matinee.cpp, src/core/particle_life.cpp, src/core/particle_life.h, tools/pc_function_bench/cases_matinee.py, tools/pc_function_bench/host_matinee.cpp, tests/unit/test_matinee.cpp, tests/unit/test_me_barge.cpp, tests/unit/test_me_audio.cpp]
games: [Mirror's Edge]
---
## Problem
The doors that Faith breaks open were twice as loud as on the PC, and had no sparks and no dust.

## Cause
- The volume curve of a sound track (`VectorTrack`) was read nowhere.
- `InterpTrackToggle` was counted and dropped. The emitters of the doors do not start by themselves.
- A group with several actors kept only the first one, unless they were skeletal meshes. The sparks of a door are a
  group of four emitters.

## Change
- A sound of a Matinee starts with the volume and the pitch of its key, times X and Y of the curve at that time
  (0x00E4ED20). A track without curve keys leaves them.
- A toggle track acts only when the time goes on without a jump (0x00E418B0). The last key before the new time rules:
  `On` asks the particles to be active, any other action asks them to stop. It asks again at each update, so
  particles that have finished start again while the action plays.
- A group has one instance for each of its actors (0x00E4F688). Tracks that act on the actor run for all of them.
  Events and sounds run once.

## Why it is safe
A curve of one key gives the same volume all along, and all 105 curves of the game have one key, of 1 or 0.5. So the
start of the sound is enough; the PC reads the curve again at each update. A group with one actor does what it did.

## Proof
Bench: `matinee_sound`, `matinee_sound_no_curve` (0x00E4ED20), `matinee_toggle` (0x00E418B0), `particle_set_active`
(0x00D5D320), the same bit for bit on 4000 inputs each.

`me_barge_sp01_door_throws_sparks_and_dust` plays a door of the second part of the Edge: at 30 Hz the four sparks start
at the third update (key at 0.067 s) and the dust at the twelfth (0.367 s). `me_audio_sp01_radio_delays_parkour_and_door`
checks half the volume on another door of the Edge. `matinee_me_every_actor_of_a_group_moves` checks two movers in one group.

19 toggle tracks and 6 curves of 0.5 are in chapters 0 and 1. In the whole game 360 emitters have a toggle track, and
86 groups have several actors that are no skeletal meshes: 71 of emitters, 12 of movers, 3 of lights.

## Limits and reuse
One door has five emitters and 112 particles at most, measured on the host. The console
program of Mirror's Edge has no pass that draws particles yet (`src/vita/particle_render.cpp` belongs to the other game),
so sparks and dust run but are not seen. The volume of the sound is heard. Two lens flares of later chapters have a toggle track too; lens flares are not drawn, so it is dropped.
No track of the game sets `bActivateSystemEachUpdate`; that branch is not written.
