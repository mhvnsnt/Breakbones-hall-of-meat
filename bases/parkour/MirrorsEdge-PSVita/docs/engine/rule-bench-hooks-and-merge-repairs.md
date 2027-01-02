---
title: Commits that move code for the bench or repair a merge, and leave the game as it was
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [d29eaadb, 102afe37, 4bac07c2, db56a7e4, 384a3ccf, f53b697d, c8dc75d6, a0649988, c683fd33, 1f9c270d, e5301841]
files: [src/core/me_native_gaps.cpp, src/core/me_navigation.cpp, src/core/me_parkour.cpp, src/core/me_ladder.cpp, src/core/animtree.h, src/core/matinee.cpp, src/core/me_path.cpp, src/core/natives_engine.cpp, src/core/ui/base_natives.cpp]
games: [Mirror's Edge]
---
## Problem
Eleven commits of the merge of 24 December 2026 touch `src/core` and had no entry. None of them changes a rule of the game.

## Cause
The function bench calls a rule by its name, so a rule in the middle of a longer function has to become a function. A merge can also leave a
brace in the wrong place.

## Change
Read from the diff of each commit:

| Commit | What it does | Why the game stays the same |
| --- | --- | --- |
| d29eaadb | puts the row of `TdHUD.TickSpecial` back into the list of missing natives | the list is text for the log |
| 102afe37 | removes `me_sp01.cpp.orig` | no program was made from that file |
| 4bac07c2 | `IsWide` asks `clients.data`, as the other readers of a list do | a list that does not exist still answers no |
| db56a7e4 | the way along a wall in a wall run is the whole cross product with the vertical | the added terms are a number times zero: only the sign of a zero can change |
| 384a3ccf | the search of a pipe from a grip is the function `me_transfer_to_ladder`, and the caller gives the trace | the same loop, box and order. Its rule was repaired later: [ladders and ledges](rule-ladder-and-ledge-against-the-pc.md) |
| f53b697d | a comment in `animtree.h`, with a test | no code |
| c8dc75d6, a0649988 | the end of `tick_pursuit_move` closes where the function ends | the same repair of one brace on two branches; the program did not link without it |
| c683fd33 | `me_level_on_its_way` (one level of 0x011c32e0) and `same_map` (0x00c31e10) are functions | the first is the old condition. The second now cuts the folder and the extension of the menu map too: the settings of the game name `TdMainMenu`, which has neither |
| 1f9c270d | `matinee_skip_place` (0x011c3910) and `me_level_on_its_way` are functions | the old lines, moved |
| e5301841 | the search answers with `route_node(0)` (0x011eaa40) | the first entry of the same list, or nobody |

## Why it is safe
The table gives the reason for each commit. Where it says nothing else, the reason is READ in the diff.

## Proof
- Function bench, the same bits as the PC on 4,000 inputs or more each: `wide_wall`, `wall_run_tick`, `transfer_to_pipe` (after its later repair),
  `level_loading`, `cutscene_skip`, `cutscene_check` and `first_of_route`.
- Not proven by a run before and after each commit: no trace of the whole game was compared around a single one of them.
- `same_map` has a comparison in `tools/ui_tree_bench`. It was not run again for this entry.

## Limits and reuse
A later commit of this kind should say it in its own message, or name itself in an entry, when it is written.
