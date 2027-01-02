---
title: The man who shoots from the helicopter of the last chapter
kind: rule
scope: game
status: host-proven
commits: [5faf0c58]
files: [src/core/me_sp01.cpp, src/core/me_sp01.h, src/core/natives_engine.cpp, src/core/world.cpp, src/core/world.h, tools/pc_function_bench/host_td.cpp, tools/pc_function_bench/cases_td.py]
games: [Mirror's Edge]
---
## Problem
Scraper_Heli_Spt has a man who shoots at Faith from a helicopter (template AITemplate_HeliSniper, pawn
TdBotPawnNoPhysics). Ours treated him as any policeman: he turned his aim at the speed of a man on foot and turned
his body to his focus, and his pawn could get the physics of a fall.

## Cause
Two functions that only this man has were missing.

## Change
- 0x011eb420, for a TdAI_HeliSniper, in place of 0x011e8fe0: the aim goes straight from 50 units above his centre to
  the centre of Faith, and the rotation that he wants is the one that he has.
- 0x012334d0: any physics that a TdBotPawnNoPhysics is given becomes none.

## Why it is safe
Both ask for the class of this man, which one level holds. The other guards take the code of before. The class of a
controller is found once per class and tick table, not in each tick.

## Proof
`bench.py heli_sniper no_physics`: 4000 inputs each. The aim is the same but for one unit of 65536 in 7 inputs, the
physics the same bit for bit. NOT PROVEN: the scene itself, nobody has played it.

## Gain
None in time.

Older test changed: the respawn loop of `tests/unit/test_me_respawn_reload.cpp` waits 900 ticks and not 600. On the soft mat she
survives the fall of 2,500 and only the gunner can kill her; he does at tick 538 (441 before the policemen and the gunner followed the
functions of the PC). MEASURED on the host. There is no recording of this place: how long the PC takes is not known.

## Limits and reuse
What the base of an actor does when its physics changes is not part of the case.
