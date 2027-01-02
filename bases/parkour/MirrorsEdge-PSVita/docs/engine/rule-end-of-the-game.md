---
title: After the last chapter come the logo, the names and the title
kind: rule
scope: game
status: host-proven
commits: [27b738a1, 08a4504f]
files: [tools/me_menus_play.cpp, tests/test_me_menus_play.py, src/automation/menu_hint.h, tools/me_route_menus.h]
games: [Mirror's Edge]
---
## Problem
Nobody had checked what follows the last chapter. With our old menus the game goes straight to the title.

## Cause
Nothing was wrong with the default retail menus: only the check was missing. The scripts of the game open the logo of the end
from the last level and then the credits, and ask for the title when these are over or left with a button.

## Change
No code of the game. The program that walks the menus has new steps: `last` gives the open level the place of the last chapter, `credits` tells how far the names
have gone, `seen:<frames>` also draws, because the names move only while they are on the screen, `scene:<path>` opens a scene as a level does.

The two automated players now share the button for the credits. The console route used to close
hints only. The credits can scroll for longer than the final route step allows. The reader sends
Circle on the topmost credits scene every 30 menu frames until it closes.

## Why it is safe
Only automated inputs change. In the session, `completion_` stays empty with these menus (`src/core/me_sp01.cpp`), so the console does not leave the
level before the credits are over: READ, the console runs the same code.

## Proof
`test_the_last_chapter_ends_with_the_names_and_the_title` in `tests/test_me_menus_play.py`: the names start black, move, and the title comes at
their end and also after CIRCLE; the logo opens. Passed on the Mac by the lane that wrote it (25 December), before g19 was merged into its branch.

In `Scraper_Heli_Spt`, the Fade_Out of Matinee 6612 starts fade 6664. Its Completed output runs
`SeqAct_TdLevelCompleted` 6670 with destination `tdmainmenu`. The full host route with real menus
reaches the logo, the credits and the map order. The menu test `test_route_waits_for_the_credits_and_leaves_with_the_menu_order`
leaves the credits open without input, then checks the console reader on the same sequence.

## Gain
A check that was missing.

## Limits and reuse
- The isolated menu test uses a substitute level. The host chapter replay also plays the actual ending.
- With our old menus there are still no credits.
- Not seen on a console.
