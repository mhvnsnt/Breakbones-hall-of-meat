---
title: The training has no sound of the impact and no music
kind: rule
scope: game
status: host-proven
commits: [f64e42dd]
files: [src/core/natives_engine.cpp, src/core/audio_runtime.cpp, tests/unit/test_me_fall_death_1to1.cpp, tests/unit/test_me_audio.cpp]
games: [Mirror's Edge]
---
## Problem
After a deadly fall in the training the body hit the ground with the sound of a death. The music of the title menu played
at half level through the whole training. The PC has neither.

## Cause
Both were added by hand.

- `UncontrolledFall.Landed` plays `Death_Impact` when her health is 0. In the training `PreventDeath` calls `ResetPlayer`
  first, which gives her health back, so the script asks for nothing. A fall under the level never lands, and asks for
  nothing either. Ours played it in `SetLocation`, for both.
- No level of the training has a music cue or a music action. Ours started `A_M_Menu` when the map was `Tutorial_p`.

## Change
Both additions are gone. The preload of the menu music for this map is gone too. The picture still goes black at once, and
the pose of the fall still ends there. The title menu keeps its music and the cook keeps the file.

## Why it is safe
Outside the training nothing changes. In the Edge she dies with no health left and the sound of the impact stays. The Edge
still takes its music up again after a resume.

## Proof
READ in the scripts and in the seven packages of the training. No PC recording of these sounds exists, and the
commit that added the impact (dde809da) names none.

- `me_fall_death_sp00_first_gap`: the sound of the fall plays, the one of the impact does not, on the ground and under the
  level. Red before.
- `me_audio_sp00_first_course_has_no_cold_wave_variants`: no music, at the start and 48 s later. Red before.
- The music of the Edge after a resume was not run with this change: the banks of the machine were too old. Its code did not
  change.

## Limits and reuse
Not heard on the console yet.
