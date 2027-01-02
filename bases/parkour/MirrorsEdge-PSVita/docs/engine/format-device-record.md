---
title: Record what the screen showed and what was heard around the events of a run
kind: format
scope: engine
status: host-proven
commits: [61a9c516, c56eee95, b85b5596]
files: [src/automation/device_record.h, src/automation/effects_in_view.h, src/core/engine_events.h, src/core/test_switch.h, src/core/matinee.cpp, src/core/audio_runtime.h, src/core/audio_runtime.cpp, src/vita/render.cpp, src/vita/scene_app.cpp, src/vita/me_main.cpp, tools/device_check.py, tools/me_auto_player.cpp, tests/unit/test_device_record.cpp]
games: [Mirror's Edge]
---
## Problem
Four faults reached a player although each part of the code said it was right: a death without its white screen, a
fight without voices, a chapter whose scenery had no textures, and a game without any particle. The game computed the fade
and nobody drew it. The cue started and its gain stayed at zero. The materials were in memory and no draw found them. The
effects ran and no renderer read them.

## Cause
Every check asked the code what it meant to do. None looked at the picture on the display or listened to the mixer.

## Change
- `DeviceRecord` keeps 16 x 9 pixels of each frame that is shown within 45 frames of an event, and of one frame in
  thirty the rest of the time. The display thread reads them from the buffer on the screen, after the flip. It never
  calls `sceGxmDisplayQueueFinish`, which would stall the frames that it is there to observe.
- The engine names its own events where they happen (`engine_event`): the skip of a film and its end. The record sees the
  others itself: a death, a restart, a checkpoint, a level that appears, a fade.
- A voice line exists only when a block of the voice is not silent after every gain (`AudioHeardRing`). It carries the
  RMS of that block.
- Each frame says how many of its draws had no material or no image.
- One frame in thirty says how many effects are drawn and how many should be (`fx=drawn/due`). `due` comes from the actors of
  the world and a ray to each of them, never from the code that draws. Sprites and meshes are apart (`fxmesh`), because
  they are drawn in two ways: with one number the Office, which has only meshes, would be red for ever or green for the
  wrong reason. `-` means that nothing counts what is drawn, and the check says grey.
- `tools/device_check.py` compares the record with a list written before the run (`games/*.device.tsv`).
- `tools/me_auto_player` writes the same record without pixels (`ME_DEVICE_RECORD`). There the check judges what the
  renderer is asked for. These cells have their own names and never stand for the console.

## Why it is safe
Nothing is formatted or written while the game plays: the rows wait in memory (0.7 MB) until a pause or the end of the
scene. When they are full the new ones are dropped and counted, and the check refuses the record. `device.off` beside
the program leaves it out. The game reads nothing back from it.

## Proof
On the host, Flight with the seed 1. Red with the fault and green without it, for each kind of cell that a host can judge:

| Cell | Red | Green |
|---|---|---|
| White after two planned deaths, at the start of the chapter, after the skip in the Office | `ME_WHITE_FADES_OFF=1`: `cover-absent`, 0.00 of the colour, four times | same program: white for 0.03, 0.03, 0.30 and 1.10 s |
| Voices of the policemen in the Office ([their queue](rule-policeman-voices.md)) | `silent_voices`: `voice-silent` | same program: 3 voices |

- The deaths and the skip, 1,800 ticks each: the hash of every actor is the same after each tick with the record, without
  it, and with the work counters instead of the hull watch.
- The record takes 7.3 us of a tick on the host on average. Not measured on the console.
- `device_record_*` (5 cases, one with a death in the game's own level), `tests/test_device_check.py` (15 cases),
  `me_captions_component_action_arbitration_stop_skip_and_corrupt_fallback` for the events of a skip.
- Effects: in three runs of the whole Flight, sprites are in view for five frames of the record or more after the intro and
  from `Chase_SolarPanels`, in one run also from `Chase`; meshes in six or seven stretches, the Office among them. With 0
  drawn, as on the console today, the sprites are red in those places and nowhere else.
- The program of the console links. It has not run there: its cells are grey.

## Gain
None: this is a check.

## Limits and reuse
- The cost of reading 144 pixels on the console is written at the end of each record (`longest_read_us`).
- A fade that is shown for one frame is caught, because every frame of the window is read.
- `ME_TEST_SWITCH` on the host, or the names in `test_switch.txt` beside a trial program built with `AMR_TEST_SWITCHES`,
  put a fault back to see its cell red: `fade_not_drawn`, `silent_voices`, `streamed_zone_without_looks`.
- An effect counts as due when its place is in view and nothing is in front of it. One that has just ended, or whose first
  level of detail is off, does not count.
- For another game: call `engine_event` where its engine does the thing to check, and write its own list.
