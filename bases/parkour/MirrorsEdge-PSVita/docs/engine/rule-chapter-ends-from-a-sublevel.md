---
title: A chapter can end from a sublevel
kind: rule
scope: game
status: host-proven
commits: [39289fd7]
files: [src/core/me_sp01.cpp, src/core/me_sp01.h, src/core/me_campaign.cpp, src/vita/me_main.cpp, tools/me_chapter_table.py, tools/me_sp01_graph.py, tests/unit/test_me_campaign.cpp]
games: [Mirror's Edge]
---
## Problem
With our own menus, chapters 4, 6 and 9 never end: she reaches the last place and nothing follows.

## Cause
`SeqAct_TdLevelCompleted` is in the persistent map of the chapters played so far. In Subway_NxtPlat_Spt, Factory_Pursu_Spt
and Scraper_Heli_Spt it is in a sublevel. Our session listened to the persistent map alone, and the chapter table read
that map alone, so those chapters had no `completion` row and the game knew no next chapter.

## Change
- The session hears the action in any level. A chapter without a row takes the map and the checkpoint of the action.
- `me_chapter_table.py` looks in the `_Spt` sublevels when the persistent map holds no end. The row of the last chapter
  names a map and no checkpoint, and the parser takes it.
- The next chapter is found by the lookup of the chapters: the actions write `mall_p` and `factory_p`, the maps are
  `Mall_p` and `Factory_p`. A comparison letter by letter sent chapters 3 and 5 back to the menu.
- The first checkpoint takes the letters of its own map: the ends write `Start_point_subway`, `start_point` and
  `Kates_convoy` for `Start_Point_subway`, `Start_point` and `kates_convoy`.
- `me_chapter_table.py --check` follows the story over the ten chapters. It is red when an end, the next map or its
  checkpoint is missing.

## Why it is safe
The rows of the ten other maps are the same, and `--check` finds the three written chapters the same. A row that says
something else than the action still stops the game with a message.

## Proof
READ in the packages: ten actions in the campaign, one for each chapter. The table gains three rows, mall_p LevelStart,
Boat_p Start and tdmainmenu. Unit tests `me_campaign_table_adds_chapters`, `me_campaign_every_chapter_leads_to_the_next` and `me_campaign_jacknife_canals_30`, where the
action passes for one of a sublevel: passed. With the old table `me_campaign_every_chapter_leads_to_the_next` fails.

## Gain
A correction. It lets chapters 3, 4, 5, 6 and 9 go on to what follows.

## Limits and reuse
- Not played: chapters 3 to 9 are not cooked. Their `chapters.tsv` must be made again.
- With the default retail menus the scripts of the PC start the next chapter, and nothing here changes that.
- After chapter 9 our own menus go to the title, without the credits. With the menus of the PC they come: rule-end-of-the-game.md.
