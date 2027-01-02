---
title: The sounds of the tutorial are read before they play, from the plan of the cook
kind: perf
scope: game
status: host-proven
commits: [e6ec51fb]
files: [tools/me_cook_audio.cpp, tools/deploy/recipes/cook.sh, src/core/me_world.cpp, src/core/audio_runtime.cpp, tests/unit/test_me_audio.cpp, tests/test_me_zone_audio.py]
games: [Mirror's Edge]
---
## Problem
While she falls at the first gap of the tutorial, the game read her steps, clothes and breath from the memory card.

## Cause
The plan of a zone needs the chapter of the campaign table, and the tutorial is not in it. Its bank had no plan. The game
read 22 sounds from a list by hand. It also read the whole score of the tutorial, 4.7 MiB, on the game thread, before the
thread that reads sounds existed.

## Change
- The cook treats the tutorial as one zone with all its levels, and adds the package of its score.
- The game asks for that plan. The list by hand is gone, and `test_me_zone_audio.py` refuses a new one.
- The plan holds the first chunk of the score of the menu. Nothing plays it any more: [the training has no music](rule-training-without-impact-and-music.md).

## Why it is safe
The waves and what plays them are the same. A bank without a plan still plays, with late reads.

## Proof
- `me_fall_death_sp00_first_gap`: green with the new bank, FRA, with the reader of the console. Without the reader the whole score is read
  first (4.7 MiB), the plan of 12.5 MB no longer fits in 16 MiB, and one hard landing came late. The console has the reader.
- `me_audio_sp00_first_course_has_no_cold_wave_variants`: with the reader of the console no sound is late in 30 seconds of the
  first course, and no read is on the game thread. The 17 sounds of the course that the test names are all in the plan.

## Gain
Sound memory of the tutorial, FRA and INT. The limit of 16 MiB cuts nothing.

| | Before | Now |
| --- | --- | --- |
| Host | 8.7 MiB, computed: 4.0 for the list and 4.7 for the score | 11.9 MiB |
| Vita | not measured | not measured |

## Limits and reuse
- Cook the two banks of the tutorial again: `me_cook_audio legacy/sp00 OUT --loc audio-plain --format vap`, 28 s for both on the
  Mac, or `COOK_AUDIO=1` in `cook.sh`.
- The banks of chapters 1 to 9 on the Mac have a plan for each zone, 7.7 to 15.4 MiB. Those of chapters 2 to 9 come from a
  cook of 22 and 23 December. A new cook makes their plans by the rule of [the Edge](perf-edge-sound-plan.md).
