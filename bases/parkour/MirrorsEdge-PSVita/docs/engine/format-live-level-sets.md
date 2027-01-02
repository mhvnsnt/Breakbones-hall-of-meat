---
title: Live level sets and collision variants in the chapter table
kind: format
scope: game
status: host-proven
commits: [7bdcd5b9]
files: [tools/me_chapter_table.py, tools/me_campaign_survey.py, tools/me_sp01_cook.cpp, src/core/me_campaign.h, src/core/me_campaign.cpp, src/core/me_sp01.cpp, src/vita/me_sp01_vita.cpp, src/vita/me_chapter_table.h, src/vita/me_main.cpp]
games: [Mirror's Edge]
---
## Problem
Some sublevels requested during play never appear in a restore manifest, so the cooker has no directory for them.

## Cause
The chapter table lists every WorldInfo descriptor but only emits memberships for checkpoints and authored restore zones.

## Change
Extend the UTF-8 tab-separated chapter table. Names use disk spelling, lists use WorldInfo order and omit
the persistent package, which is always present. Existing level, checkpoint and unload rows keep their meaning.

| Row | Fields after the row name |
|---|---|
| load | Persistent export number (one-based), then all levels on its wired load pin |
| volume | Streaming volume export number (one-based), then all associated levels |
| live | Zero-based set number, then all simultaneous sublevels in that candidate set |

Use the existing E directories for authored restore sets. Use L0, L1 and so on for additional live sets
in table order. Numbering is per chapter, independent of checkpoint indices. A level can occur in many sets.
For packing, combine the existing E memberships with the L memberships, preserving the two index spaces.
Keep explicit records for levels with no draws. A descriptor with no membership or request remains in the
inventory with unknown reachability. Never synthesize a restore or a load for it.

The console reads the same rows from `<chapter>/chapter.tsv` beside the levels of the chapter, at the start of the
program (`src/vita/me_chapter_table.h`, called by `me_main.cpp`), with the same parser. The file holds the rows of its own
chapter only. Before 25 Dec 2026 only the host tools read the table, so a console with chapter 2 would have stopped at Gate1.

| `<chapter>/chapter.tsv` | Result |
|---|---|
| not there | nothing changes; chapter 1 needs none |
| good | the chapter gets its live sets, loads and volumes; the log names the number of level sets |
| broken, of other levels, or without any set | the log says why, and the menu does not offer the chapter |

## Why it is safe
These sets describe candidate residency for cooking. They give no instructions to load, hide or evict a level.
Kismet and the streaming volumes own those decisions. For each arriving level choose collision and volume
files by the ALC3 identity computed from the actual linked providers. Directory order alone cannot validate a file.

## Proof
The host table test rejects duplicate, out-of-order and unknown providers and rejects a live set as a restore.
The SP02–09 restore rows matched the previous survey. The extra groups cover 20 previously omitted levels.
Five-second host tests at 30 Hz reached the missing visible arrivals at Gate1 (frame 6), Subway_Station
(frame 5) and Atrium (frame 4). Run me_campaign_play with the table after cooking the relevant E and L
collision sets. Its standard error reports each change while standard output retains the issue rows.

Ported on g16 for chapter 2 (25 Dec 2026). Red: the g16 program stops at Gate1 with "unstaged collision
Stormdrain_StdP_Bac.alc". Green: the same start stands 60 s, and the 36 other checkpoints of Stormdrain_p end at the
same place and frame as before. The live rows of the table are the switch, a table without them behaves as before.

Reader of the console (25 Dec 2026): the case me_campaign_table_on_the_card covers no file, a good file, broken files (cut,
zeros, empty, other levels, no sets), names and numbers of 100,000 characters, a chapter with names of 300 characters, and
two chapters one after the other, where the second has none of the sets of the first. The table that
`me_chapter_table.py --table` makes for SP02 gives 9 live sets, 9 loads and 17 volumes. No console run yet.

## Limits and reuse
A table cut exactly at the end of a row is still a good table with fewer rows: the hash check of the install finds that one.
An authored group proves a possible request. Actual overlapping lifetimes and their timing need runtime traces.
The host and PC must each build their own files. This contract does not establish byte parity across platforms.
