---
title: Apply PrePivot before actor scale and rotation when placing brushes
kind: rule
scope: engine
status: host-proven
commits: [c92d63be]
files: [src/core/actor_collision.cpp, src/core/collision.cpp, src/core/collision.h, src/core/scene_binding.cpp]
games: [Mirror's Edge]
---
## Problem
Flight skipped RPA_Lower. In the office the three AIMoveToActor actions ran twice with empty targets.
The factory wired to TdTouch_2 never ran. The old box of Escape_Off_Spt.TdTriggerVolume_9
was centred at (7952,21280,-6464), far from the corridor.

## Cause
Both the model box and brush hull used Location as the brush origin. The PC uses
`Location + R((local - PrePivot) * DrawScale * DrawScale3D)`. In GOG 41238 the routine
at 0x00b5f1f0 reads the three pivot components at actor offset 0x164, scales and rotates
the offset and writes the translated origin at 0x00b5f4da, 0x00b5f52d and 0x00b5f560.
The live PC component has translation (8896,1664,12880), from Location (8448,17504,-6336)
and PrePivot (-448,15840,-19216). The corrected box centre is (8400,5440,12752).

## Change
Share the shifted origin across actor placement and component composition. Use it for
local hull tests too. Watch raw pivot stores in cached volume shapes and mover poses,
and reindex a moved volume before searching the destination cells. The first volume query
of each world tick checks all cached pivot values, even zeroes. A script can change a zero
pivot, and Matinee movement of Location or Rotation does not imply a pivot change. No
native gameplay writer of PrePivot was found. A raw write after the poll can take until the
next tick to reach the grid. Direct shape lookups still validate their own cached pivot.
The synthetic case writes the vector after a poll, queries the destination immediately,
then advances a tick and sees the entry. Instrumenting the VM assignment path found
zero PrePivot assignments through After_Office (8,175 frames). This observation covers
the exercised Flight scripts only. A native raw write or a single field assignment
through an alias can escape that measurement.

During the continuous E3 walk there were 170 indexed volumes and 13,499 volume queries
in 1,711 ticks (7.89 per tick, maximum 31). One poll per tick reduces the upper bound
from 2,294,830 to 290,870 comparisons. The counts come from the host. Vita timing remains unmeasured.

## Why it is safe
A zero pivot leaves the old arithmetic intact. Absolute translation still clears the parent
translation. Component composition applies the pivot once. Scene bindings keep the original
actor frame because baked vertices already include PrePivot. Rebuild the collision cooks.
ALC3 rejects a stale placement with `ALC3: source/config/placed-input identity`.

## Proof
The synthetic rotated, nonuniformly scaled case and real office case failed eight checks before
the fix. Run `amr_unit_tests prepivot` with ME_SP01_DATA and ME_FLIGHT_STAGE set.
The PC touched the office volume at frame 859 from Office_AfterCS and activated factory 0
one frame later. Walking from Start on the host fired the touch at 6887 and factory at 6888.
All three office BlockingVolume boxes agree with live PC component bounds, including the
thin wall at (4088,2044,12920) with half extents (120,4,200). A longer run-up on top of
the box cleared the vent in both games. The retail run reached After_Office at frame 3163.

## Limits and reuse
The inventory below covers placed actors in all nine Flight sets, including ChaseFlyby,
deduplicated by package and object path. Numbers are object suffixes. No PhysicsVolume
had a nonzero pivot. The four reverb volumes are included separately for completeness.

| Package | Class | Suffixes |
| --- | --- | --- |
| Escape_p | TdTriggerVolume | 3 |
| Escape_LookAt | TdTriggerVolume | 4 |
| Escape_Off_Spt | TdTriggerVolume | 0, 1, 2, 4, 5, 6, 7, 8, 9, 10 |
| Escape_R1_Spt | TdTriggerVolume | 0, 1 |
| Escape_R1-R2_Slc | TdTriggerVolume | 0, 1 |
| Escape_Off | BlockingVolume | 0, 2, 4 |
| Escape_Off_Bac | BlockingVolume | 27 |
| Escape_Off-R1_Slc | BlockingVolume | 6, 7, 8, 9, 18, 20 |
| Escape_R1-R2_Slc | BlockingVolume | 0, 1, 6 |
| Escape_R1_Art | BlockingVolume | 0, 3, 9, 12 |
| Escape_St1 | BlockingVolume | 22, 27 |
| Escape_St1_Art | BlockingVolume | 2, 13 |
| Escape_R1-R2_Slc | TdAIPawnBlockingVolume | 15, 16, 17, 18, 19, 20 |
| Escape_Off-R1_Aud | TdReverbVolume | 0, 1, 2, 5 |
