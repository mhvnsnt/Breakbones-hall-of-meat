---
title: Remember mesh paths and class fields between two searches for the drawn actors
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [086e3583, dfb5d365]
files: [src/vita/me_sp01_vita.cpp, src/vita/me_sp01_vita.h, src/vita/me_main.cpp]
games: [Mirror's Edge]
---
## Problem

On 479 of the 18,103 ticks of Flight (seed 1) the list of actors changes: a shot, an effect, a level. After each change the picture capture looks through about 4,000 actors again for those that it can draw, at 393,000 host instructions.

## Cause

`Sp01VitaCharacters::bind_npcs` asked each class again whether it has a mesh field, with a table of 64 places that forgot everything after the search. It also built the path of the mesh of each candidate as a new text in lower case.

## Change

`NpcScan` lives as long as the characters do.

- Classes: one question per class, kept in a table without lists. It is emptied when a package comes or goes, because classes leave memory only then.
- Paths: the text is kept per mesh with the names it was made of. Each use compares these names, from the mesh up to its package, and builds the text again if one differs.

Everything else is read from the actors as before: which are alive, their component, their mesh, their flags.

`npc_scan_slow.flag` (host: `ME_NPC_SCAN_SLOW`) brings the old search back. The log prints `ME npc_scan_slow=`.

## Why it is safe

A mesh that took the address of a freed one has other names, so its text is built again. The kept pointers are only keys, never followed.

## Proof

`ME_CHECK_NPC_SCAN=1` compares every kept answer, class or path, with a new one. Code of 36044aef, on a stage with all nine zones.

| Run | answers | wrong |
| --- | --- | --- |
| Flight seed 1 | 1,831,315 | 0 |
| Flight seed 2 | 1,878,201 | 0 |
| Flight seed 3 | 1,914,621 | 0 |
| deaths | 674,188 | 0 |

The game and the picture are the same with the flag on and off, alone with the [looping props](perf-prop-clip-bounds.md) and together with the 50 older speed switches that keep the game the same. The table is in that sheet.

Unit case `npc_scan_keeps_paths_and_classes_only_while_they_hold`. Three mutations each make it fail: names not compared, a longer chain accepted, classes kept over a change of packages.

## Gain

Host: MEASURED, Flight seed 1, two runs each way, instructions of the part of the capture that holds the search.

| | before | now |
| --- | --- | --- |
| on a tick that changes the list | 393.9 and 392.5 k | 288.3 and 287.4 k |
| mean of all ticks | 27.6 and 27.5 k | 24.3 and 24.6 k |

The saving on those ticks is 106 k at the median, 153 k at p90, 189 k at most.

Vita: not measured. COMPUTED: 0.4 to 0.6 ms on the median tick that changes the list (3.3 ms per million for work on texts, 5.4 for the rest), nothing on the others. Part of what is left is the host settling poses, which the console does on the render thread.

## Limits and reuse

A first version kept the paths only and gained 4 %: the cost was the question to each class, 4,000 times per search.
