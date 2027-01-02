---
title: The bytes that a closed package kept are there for one read
kind: rule
scope: engine
status: host-proven
commits: [6081ec9c]
files: [src/core/skelmesh.cpp, src/core/package.cpp, src/core/collision.cpp, tests/unit/test_me_riot_shield.cpp, tests/unit/test_package.cpp]
games: [Mirror's Edge]
---
## Problem
The riot shield stopped no shot when its package was closed, as it is on the console. No message said so.

## Cause
A closed package keeps some assets as compressed bytes, and a full read uses them up. `load_mesh_data` read the shield whole, and
`add_bone_triangles` then asked the package a second time. It got nothing, and took that for a mesh without triangles. The unit
case of the shield kept its packages open, where a second read works.

## Change
- The triangles come from the body that the loader has just read. A read of the bones alone still uses up nothing.
- `peek_native_export`, the read of a part, remembers in a test program which bytes were used up. Asked for them again, it throws
  `a second read of bytes that a closed package kept: <asset>`. The console program does not have this check.
- `parse_body_tags` asks it before it answers with nothing.

## Why it is safe
Only a mesh that names `PerPolyCollisionBones` takes the changed way, and the shield is the only one of the campaign. It is read once
instead of twice. **It moves the game, as on the PC: a riot policeman is safe from the front on the console too.**

## Proof
- `me_riot_shield_keeps_its_triangles_in_a_closed_package`: 1086 triangles from the bones alone and from the whole mesh, then a third read
  stops the program. With the old loader the case stops at the second read.
- `package_retained_native_export_survives_release_and_is_consumed` expects the stop too.
- `me_riot_shield_stops_a_shot_from_the_front`: unchanged.
- READ, all callers of the reads of a package in `src/core`, `src/vita` and `src/host`: a full read of used up bytes already reports an
  error. The two silent places were the read of a part and `parse_body_tags`. The other caller of the read of a part, the skeleton of a mesh,
  goes on to a full read and reports.

## Limits and reuse
- `static_mesh_first_material` does not look at the answer of its read. The decoded mesh is asked before it, so a used up mesh does not
  come there.
- Not played: no chapter up to Flight has the shield.
