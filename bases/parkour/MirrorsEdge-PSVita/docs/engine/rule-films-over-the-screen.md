---
title: The films of the player play over the screen
kind: rule
scope: game
status: host-proven
commits: [85fcf342]
files: [src/core/me_films.cpp, src/core/me_menus.cpp, src/vita/me_film_gxm.cpp, src/vita/me_main.cpp, tools/me_cook_films.py, tools/deploy/recipes/cook.sh, tools/deploy/recipes/complete.py]
games: [Mirror's Edge]
---
## Problem
Every film was over at once: the ones before the chapters, the one of the title after a wait, the one of the start.

## Cause
The films are Bink files. The console has no decoder for them, and nothing played them.

## Change
`tools/me_cook_films.py` makes H.264 and AAC in MP4 from the player's own files, in the size of the screen, with the
sound of the languages that are asked, and a table of the lengths. `MeFilms` holds the rules, READ in the PC program:
- before a chapter, `[LoadMovies]` names the film of the map, once, if the command has `PlayCutSceneMovie` (0x011c6040);
  the menus put it for a new game, and the end of a chapter for the next one. A checkpoint has none;
- while a map loads, `LoadingFaith01` to `03` by a dice, `LoadingSimple` without a map, in a loop until it is stopped;
- Start, Select, Cross or Circle, when let go, ends a film of `SkippableMovies`, or one whose scene allows it (0x00ac9d80);
- the `.txt` gives the units of a second, then `first,last,key`; the key ends at a space (0x00f92910);
- a line shows from its first to its last millisecond, both included. The search ends at the first line that has not
  begun, so an earlier line written after it is not found (0x00f920d0). A line from 0 to 0 changes the film to one line,
  taken by chance, for its whole length (0x00f91f70); no film of the game has one;
- a film that plays keeps the screen, one that does not loop ends with its last picture (0x00ac9710);
- the sound is the track 5 + the number of the language (0x00ac7800). Its groups MovieVoice and MovieEffects are not in
  the settings of the game, so its volume is full (0x00ac6080).
A language without a sound of its own takes the English one, else any one, as the voices do. The release recipe takes films that
were made before (`FILMS`) or makes them (`COOK_FILMS`), and stops without either. The presence gate is red when a film that the settings name is
not there, or has no voices in a language of the package. That step has not been run in a release yet.

On the console `MeFilmGxm` uses the player of the system. It plays when the place that was left is gone and the next one
is not loaded. All the memory goes through two functions of ours: it is counted, written in the log, and given back.

## Why it is safe
A film that is not installed or does not start leaves one line in the log and the game goes on as before. Without the
folder `films` nothing changes.

## Proof
MEASURED, tools/ui_tree_bench/films.py: the three functions of the lines run in the emulator beside ours, 1200 random
texts, 35,027 values, 0 different.
MEASURED, tests/unit/test_me_films.cpp: length, loop, lines, buttons, failures, and the player's ten story films.
MEASURED, tests/test_me_menus_play.py: the film of the title starts after 90 s, lasts 91 s and the title is there
again; the one before the training lasts 76 s, or ends with a button; then the level runs.
MEASURED: 16 films with French sound are 146.7 MiB, and each lasts as long as its source within 0.1 s.
The sound of a film has its own thread, `ThreadRole::FilmSound` of thread_layout.h: core 2 when the game is alone on
core 0, beside the port of the mixer. The unit test of the thread table refuses a thread made anywhere else.
Not proven: anything on the console, not the picture, the sound, or the memory. The headers of the system give no figure for
the memory. COMPUTED: one picture is 765 KiB, and three are asked.

The picture of the player has two planes, NV12. We read it as three planes, and on the console the films were grey with stripes where
they are blue (seen by the console thread, 28 December). The format is now `YVU420P2_CSC0`. The order of Cb and Cr in it is the one
that vitaGL uses for NV12. Not seen on the console yet: orange in place of blue would mean that the order is the other one.

## Limits and reuse
The turning films of the loads came later, without the player of the system: [films while loading](rule-films-while-loading.md). The rules apply to any game of this engine with films of this kind; the names come from its settings.
