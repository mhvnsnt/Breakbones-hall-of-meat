---
title: Find the fields of the test of a running move once for each class
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [31b33fca]
files: [src/core/me_path.cpp, src/core/me_sp01.cpp, src/core/me_bot_motion.h, src/core/field_row.h, src/vita/me_main.cpp]
games: [Mirror's Edge]
---
## Problem
A policeman on his way asks the engine at each tick whether he has arrived. On the console this test takes 0.391 ms a tick in the Office and
0.220 ms on the Avenue (MEASURED), about 105 µs for each test. It stood in the figures as state code of the script, but it is the engine.

## Cause
One test reads and writes about 100 fields, each found by its name. It asks twice whether he is on his way into a crouch, and that
question looked for three nodes of his animation tree by name too. Whether his goal is a node or a man was found by comparing names of
classes. The turn of his body takes ten steps of 1/300 s, each with up to five roundings, and on the Vita each rounding was a call of the
C library.

## Change
The test uses `FieldRows` ([the small special ticks](perf-tick-field-rows.md)) for the man, his controller, the nodes and the links of the
route, and for the nodes of his crouch. The kind of a goal is kept for the last class. The second question about the crouch only asks for the
part that the first one left open. The rounding is one instruction on the Vita, `vcvtr`. `move_test_slow.flag` (host `ME_MOVE_TEST_SLOW=1`)
finds the fields by name and asks both questions as before, and boot.log prints `ME move_test_slow=0/1`. The rounding has no switch.

## Why it is safe
Only the place of a field is kept, each read is of the live object. The rules, the order of the reads and writes and the questions to the
script are the same. A script can free a class, so the places are asked again after each question or event of the script. A write into a
watched field is reported as before. A class that lacks one of the fields is read by name: so are the helicopters.

## Proof
Whole Flight: 16,357 ticks, the script steps and the hash of all actors are the same as in the program before, and with the switch too.
`ME_CHECK_FIELD_ROWS=1` finds each field by name again at every use: 0 differences.

`me_sp01_move_test_reads_the_named_fields` puts random values into the fields, 4,000 times, runs the test with places and with names and
compares the answer and 87 values that it left. Four wrong programs fail: a flag without its mask, a flag that writes over its
neighbours, a kept kind that ignores the class, a negative number that is not written. The case cannot see a field that both ways take for
another one. For that it prints a sum of all rounds: the program before gives the same sum, `3daef231b3e9ae9a`, and a program with two
swapped fields gives another one. The case prints the sum and does not demand it: it depends on
the game data, on every rule that the test asks, and on the sine of the C library, and it was only made on a Mac. So a later change that
reads a wrong field in both ways is not red here. Compare the sum with the program before after an edit of `me_path.cpp`.

The rounding, in an emulator of the Vita's processor: 1,024,967 values, all halves up to 70,000 among them, 0 differences from rounding to
the nearest even number. Cutting the fraction off would be wrong for 363,890.

## Gain
Host, thousand instructions for one test, MEASURED with a counter of the thread, the questions to the script included:

| Stretch | Tests | Before | After |
|---|---|---|---|
| Office fight | 6,199 | 19.7 | 12.4 |
| Avenue | 4,209 | 25.3 | 17.9 |

Vita, COMPUTED from these shares: about 0.15 ms a tick in the Office and 0.07 ms on the Avenue, and somewhat more if the names miss the
cache or the calls of the library weigh as much as they seem to. Not measured on the Vita.

## Limits and reuse
What is left is the arithmetic of the turn and the question whether he may do the next move, which the script answers. The tests of a move
of a helicopter, the choice of a route and the start of a move still find their fields by name.
