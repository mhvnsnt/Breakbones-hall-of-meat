---
title: A mesh without simple collision answers with its triangles
kind: rule
scope: engine
status: host-proven
commits: [3cbfdac6]
files: [src/core/collision.cpp, src/core/collision.h, tools/pc_function_bench/sweep/sweep.py]
games: [Mirror's Edge]
---
## Problem
A floor of the storm drain let every box through, and a glass wall of the lobby let boxes and lines through. Both are in chapters 2
and later.

## Cause
`UStaticMesh` has `UseSimpleLineCollision` and `UseSimpleBoxCollision`, both true unless the package says no (0x00be3dda). The
check of the component reads them (0x00dbaf6d). True sends it to the body, false to the kDOP triangles. We read the two values
but sent every check that was not complex to the body. These meshes have no body, or one that is not meant for it.

## Change
The cook marks the groups of such a mesh with `RayFaces` or `BoxFaces`. A line or a box that is not complex then meets the
triangles and passes the hulls. The rule holds only for packages of the PC game.

## Why it is safe
Only marked meshes change. The tutorial has none of 2,411 placed meshes, Flight none, the Edge one of 4,418, which nothing meets.

## Proof
MEASURED with the sweep bench in Stormdrain_All, 3,000 boxes and 3,000 lines near faces of the three things there that are
marked, `--only "mesh by its triangles"`. The PC has 1,883 contacts of boxes and 1,162 of lines.

| Contacts | Without the rule | With the rule |
|---|---|---|
| boxes that only the PC stops | 1,883 | 606 |
| lines that only the PC stops | 1,162 | 10 |
| lines with another place | 0 | 109 |

## Limits and reuse
- The numbers for boxes above are of the first version. A box is equal to the PC since [the function of the PC](rule-box-meets-a-triangle.md).
- [Meshes that are cooked with their flags for another game](../LEVEL_COLLISION.md) keep their own bits.
- It needs collision of [version 6](format-collision-materials.md).
