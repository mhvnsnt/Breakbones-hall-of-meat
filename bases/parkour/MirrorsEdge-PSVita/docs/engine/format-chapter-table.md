---
title: Chapters read from a generated table
kind: format
scope: engine-in-game-file
status: host-proven
commits: [07614adc]
files: [src/core/me_campaign.cpp, src/core/me_campaign.h, tools/me_chapter_table.py, tools/me_campaign_survey.py]
games: [Mirror's Edge]
---
## Problem
Each chapter was written by hand in C++: about 100 lines of level, zone, checkpoint and unload names
read from the packages. Nine chapters had no description, so nothing could cook or load them.

## Cause
`campaign::chapter_for_map` searched a fixed array.

## Change
`tools/me_chapter_table.py --table` reads the persistent map of each chapter: levels from
`WorldInfo.StreamingLevels`, zones from the `TdCheckpoint` and `SeqAct_StreamingZone` level sets,
unload groups from the unload pin of `SeqAct_MultiLevelStreaming`, the end from
`SeqAct_TdLevelCompleted`. `campaign::add_chapters` reads the table. Rows are tab-separated:

    chapter     id  title  persistent map  number of zones
    level       name  zone...
    checkpoint  name  zone  weight
    default     checkpoint
    completion  next map  next checkpoint
    unload      level...
    asset       loose package that the levels import
    volumes     level that has trigger volumes

`asset` and `volumes` rows come from `tools/me_campaign_survey.py`: the linker names each import that
no loaded package has, and the collision cook says which levels have volumes.

## Why it is safe
A table with an unknown level, zone or checkpoint is refused as a whole. Chapters written in C++ win
over the table. The storage never moves, so pointers to a chapter stay valid.

## Proof
`me_chapter_table.py --check` against the three written chapters: Escape_p and Stormdrain_p are the
same, Edge_p differs only by a weight changed on purpose. Unit test `me_campaign_table_adds_chapters`.
Cranes_p, which has no line of C++, cooks its six zones.

## Gain
Not a speed change.

## Limits and reuse
`TdCheckpoint` and the `SeqAct_Td*` classes belong to Mirror's Edge. Another game needs its own
generator but can keep the table. Titles are the map names for now. The fields that hand control to
the player after an opening cutscene are not generated.
