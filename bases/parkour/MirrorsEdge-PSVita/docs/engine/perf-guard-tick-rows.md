---
title: Find the fields of the spread of the shots and of the combat distances once for each class
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [4282904d]
files: [src/core/me_ai.cpp, src/core/me_player.cpp, src/core/field_row.h, src/vita/me_main.cpp]
games: [Mirror's Edge]
---
## Problem
On the console the native part of a policeman's tick (`PreSuperTick`) takes 1.65 ms a tick in the Office fight and 0.78 ms on the Avenue
(MEASURED). In a sample on the host the spread of his shots was 23 % of it and the distances he fights at 12 %.

## Cause
Both rules are short sums over about 45 fields, and each read and write found its field by name. The widest offset also searched the
members of a struct, and the class of an aim was compared by its name with two others.

## Change
The two rules use `FieldRows` ([the small special ticks](perf-tick-field-rows.md)). The places of `Near`, `Medium` and `Far` in the widest
offset are kept too, and for each class of aim which rule it follows. All are dropped when a class is freed. `guard_ticks_slow.flag` (host
`ME_GUARD_TICKS_SLOW=1`) gives the former way, and boot.log prints `ME guard_ticks_slow=0/1`.

## Why it is safe
Only the place of a field is kept, each read is of the live object. The sums, the clamps and the writes keep their order, and a write
into a watched field is reported as before. `find_class` is not touched: it already remembers literal paths and asks again when a path
is added or removed ([names](perf-literal-names.md)).

## Proof
`ME_CHECK_FIELD_ROWS=1` finds each field by name again at every use, and compares the widest offset and the move of the enemy with the
former search. Whole Flight: 8,102 ticks, 0 differences, and the state hash of every tick is the same as with the flag and as the program
before. The hash does not cover these fields: a program that swapped two of them kept it. So
`me_sp01_guard_ticks_read_the_named_fields` puts random values in every field, 3,000 times, and compares both rules with the same sums
written with names. The program before passes it. Four wrong programs fail: two swapped widths, the next move of the enemy, the chase range
for the other one, two swapped limits.

## Gain
Host, thousand instructions for a whole game tick (MEASURED), mean of two runs of each program. Two equal runs differ by up to 14.

| Stretch | Before | After | Less |
|---|---|---|---|
| Whole Flight | 1,693 | 1,664 | 29 |
| First part (E0) | 2,137 | 2,101 | 36 |
| Streets (E2) | 649 | 646 | 3 |
| Office part (E3) | 3,715 | 3,629 | 86 |

Vita, COMPUTED: the two rules are 35 % of `PreSuperTick`, so the gain is below 0.58 ms a tick in the Office fight and below 0.27 ms on the
Avenue. Not measured on the Vita.

## Limits and reuse
The rest of `PreSuperTick` is the pose of the head, the route distance and the check before a shot.
