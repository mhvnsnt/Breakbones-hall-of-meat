---
title: A blocking volume that moves stops bullets and people
kind: rule
scope: engine
status: host-proven
commits: [1dfbb921]
files: [src/core/collision.cpp, src/core/collision.h, src/core/me_sp01.cpp, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
Chapter 8 ends when nobody stops the convoy. She takes the sniper rifle, hits the van, and nothing happens: the van
drives away and the game loads the checkpoint `Sniper` again, for ever.

## Cause
The script waits for damage on `DynamicBlockingVolume_0` of `Convoy_Chase_Spt`, which hangs on a bone of the van. The cooked
collision of a level holds what stands still, so this volume was in no collision at all. The other games read such volumes
from the level when its collision arrives (`bind_moving_brushes`). The loader of the campaign never asked for it.

## Change
- `PreparedCollision::attach` hands the volumes of the level that are a `BlockingVolume` and not `bStatic` to
  `bind_moving_brushes`. The start and every later arrival pass there, before the package lets its bytes go.
- `bind_moving_brushes` has a form that takes the volumes already found. The arrival has that list, so no table is walked a
  second time. A level without such a volume does nothing more than before.
- Polygons that cannot be read stop the arrival with the name of the volume. Before, they were skipped in silence.
- Templates of prefabs are left out by their archetype flag. Five levels carry one (`SPT_OnewayDoor_Arc3`, at 0, 116, 0); the
  older form, which walks all exports, takes them for placed volumes.

## Why it is safe
The volumes meet a trace through the same path as in the other games, with the flags of the live actor, so
`SeqAct_ChangeCollision` switches them. Nothing changes in the cooked file.

## Proof
`me_convoy_stops_at_the_second_hit` starts at `Sniper`, takes the rifle from the ground, zooms and fires three times at the
volume. Two hits must count, the film of the crash must run once, and no checkpoint may load.

## Limits and reuse
Seven placed volumes of the campaign are of this kind: the van (chapter 8), a lift door (`Mall_R1_Spt`, chapter 5) and five in
chapter 2, two steam jets (`Stormdrain_All-std_Slc_Spt`), two gates (`Stormdrain_p`) and one in `Stormdrain_StdE_Spt`. They
were open for us and are now closed when the script says so. What the PC does at those six is not recorded.
