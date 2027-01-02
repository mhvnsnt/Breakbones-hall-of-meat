---
title: Each start of the game draws other random numbers
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [552ef834]
files: [src/core/audio_runtime.cpp, src/core/audio_runtime.h, src/core/vm.h, src/vita/me_main.cpp, tests/unit/test_audio_runtime.cpp]
games: [Mirror's Edge]
---
## Problem
On the console each policeman said a line with the same take after every start of the program. The breaths, the steps and
every other draw of script and of the sounds began the same way too.

## Cause
`UEngine::Init` of the PC (0x00b0edf0) seeds `rand()` and the second stream of the engine from the performance counter
(0x00b1019b). It takes 0 in a benchmark and with the word `FIXEDSEED`. The console kept the fixed numbers of the tests.

## Change
- `core_start_random(counter)` seeds the streams of script, and the sounds.
- `me_main` calls it once per start with the time since the console was switched on, and writes the number in the log.
- A pad replay and a trial route do not call it. They keep their numbers, so that two builds can be compared.
- The mixer is made again for each level, and began with the same number each time. After a seed each mixer takes the next number.

## Why it is safe
Without the call nothing changes: the tests, the routes and the replays draw what they drew before.

## Proof
`audio_and_script_draw_other_numbers_at_each_start_of_the_game`: two counters give other numbers in script and in the sounds,
the same counter gives the same ones, and two levels of one start differ.

## Limits and reuse
- Our streams are not the `rand()` of the PC, and there are several (docs/KNOWN_DIVERGENCES.md). A counter of the PC does not
  give the draws of the PC.
- The generators for projectiles and for noise belong to one thread. The call seeds those of the game thread.
- Changes the game, not played yet. Another game calls the same function at its start.
