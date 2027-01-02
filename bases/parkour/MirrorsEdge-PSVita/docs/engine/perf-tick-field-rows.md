---
title: Find the fields of the small special ticks once for each class
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [3c1c5564]
files: [src/core/field_row.h, src/core/me_player.cpp, src/core/me_voice.cpp, src/core/me_weapon_tick.cpp, src/core/me_hud_effects.cpp, src/vita/me_main.cpp]
games: [Mirror's Edge]
---
## Problem
The HUD effects, the voices of the policemen, the weapons and the lens flares run a native tick each frame. Most of them have nothing to
do, yet together they took about 23 k instructions a tick on Flight and 33 k on the Avenue.

## Cause
Each one asked for every field by its name. A flare also searched five members of the camera's view by name, a gun four members of its
list of impacts even when the list was empty, and a voice looked up the members of each line in its queue.

## Change
`FieldRows` keeps, for each class, the place of all fields that a tick reads. A class that lacks one of them, or has it with another
type, gets no row and takes the former way. The rows are dropped when a class is freed (`class_generation`). A tick at rest ends as
soon as its few fields say so. `world_ticks_slow.flag` (host `ME_WORLD_TICKS_SLOW=1`) gives the former way, and boot.log prints
`ME world_ticks_slow=0/1`.

## Why it is safe
Only the place of a field is kept, each read is of the live object. The sums, the writes and the scripts called keep their order. A
write into a watched field is reported as before. A name that does not exist is still made by the former way, at the same moment.

## Proof
`ME_CHECK_FIELD_ROWS=1` finds each field by name again at every use, and reads the view and the settings of an effect both ways. It
stops at the first difference. Whole Flight: 17,185 ticks, 2.0 million fields, 0 differences. The state hash every 60 ticks is the
same as with the flag, and the same as the program before. A program with one wrong offset stops on the first tick.

## Gain
Host, thousand instructions per tick (MEASURED), one seed, flag on and off:

| Tick | Whole Flight | Office fight | Avenue |
|---|---|---|---|
| HUD effects | 4.0 to 1.1 | 4.1 to 0.9 | 4.4 to 1.0 |
| Voices | 3.6 to 2.0 | 6.4 to 4.7 | 5.6 to 3.7 |
| Weapons | 6.6 to 5.5 | 10.2 to 6.6 | 8.6 to 6.3 |
| Flares | 9.9 to 3.2 | 4.8 to 1.3 | 14.6 to 4.6 |
| Together | 24.1 to 11.8 | 25.5 to 13.5 | 33.2 to 15.6 |

COMPUTED for the Vita with 6 to 10 ms for a million: 0.07 to 0.18 ms. Not measured on the Vita.

## Limits and reuse
What is left of the weapons is script: the red of a gun and the impacts. `FieldRows` serves any native with a fixed list of fields.
