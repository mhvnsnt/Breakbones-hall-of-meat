---
title: Remember the number of a bone, and the fields of a head that follows her
kind: perf
scope: engine
status: host-proven
commits: [6e281308]
files: [src/core/animtree.cpp, src/core/me_training.cpp, src/core/me_player.cpp, src/core/field_row.h, src/vita/me_main.cpp]
games: [Mirror's Edge]
---
## Problem
The head and the eyes of each policeman cost about 18 k instructions a tick, 118 k in the Office fight.

## Cause
The head needs the numbers of two bones, `EyeJoint` and `RightWeapon`. `find_bone_index` compared the text of the name with the text of
every bone until it met the right one, each tick and for each policeman. The head also reads about 50 fields by name, and sets the strength
of up to 13 controls, each of which asked for two more.

## Change
An animation tree keeps the bones that it was asked for with their numbers, also those that its mesh does not have. A new mesh empties
the list (`bind_skeleton`). `head_focus` and `me_set_control_strength` use `FieldRows`
([the small special ticks](perf-tick-field-rows.md)). `head_focus_bind_slow.flag` (host `ME_HEAD_FOCUS_SLOW=1`) gives the former way, and
boot.log prints `ME head_focus_bind_slow=0/1`.

## Why it is safe
The bones of a mesh do not change while a tree holds it. Equal names have equal texts, so the first bone found is the same one. The
sums, the reads of the pose and the writes keep their order.

## Proof
`ME_CHECK_FIELD_ROWS=1` searches each bone again by its text and finds each field again by its name, and stops at the first
difference. Whole Flight: 17,185 ticks, 0 differences, and the state hash every 60 ticks is the same as before. A program that gives the
first bone of the list for every name stops on the first tick.

## Gain
Host, thousand instructions per tick for all heads (MEASURED), one seed, flag on and off:

| Stretch | Before | After |
|---|---|---|
| Whole Flight | 30.6 | 21.9 |
| Office fight | 117.9 | 88.0 |
| Avenue | 61.6 | 40.1 |

COMPUTED for the Vita with 6 to 10 ms for a million: 0.18 to 0.30 ms in the Office fight, 0.13 to 0.21 ms on the Avenue. Not measured on the
Vita.

## Limits and reuse
The rest of a head is the pose of its chest and eyes. All callers of `find_bone_index` gain: hits, sounds on a bone and scripts.
