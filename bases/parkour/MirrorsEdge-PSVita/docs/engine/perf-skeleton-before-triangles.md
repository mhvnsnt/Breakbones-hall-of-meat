---
title: The first tree of a mesh reads its skeleton and leaves the triangles
kind: perf
scope: engine
status: host-proven
commits: [02e1edd9, bfd7b977]
files: [src/core/animtree.cpp, src/core/animtree.h, src/vita/me_characters.cpp, src/vita/me_main.cpp, tests/unit/test_me_skelmesh.cpp]
games: [Mirror's Edge]
---
## Problem
The picture stood still when a guard or a weapon came for the first time: 60 to 104 ms in the `mesh` timer of r13 in Flight.

## Cause
A pose needs the bones of a mesh, which stand at its start. The first animation tree decoded the whole mesh with its triangles. The
console draws its own cooked files, so nothing used them.

## Change
- In Mirror's Edge `ensure_mesh` calls `load_skeletal_bind_pose`: skeleton, bounds, materials and the triangles that a shot meets
  (`PerPolyCollisionBones`). `skinned_vertices()` asks for the triangles when somebody needs them. Other games read the whole mesh as before.
- Once the skeleton is read, the kept bytes of the closed package go. Without that the heap grew by 1.3 MB.
- `full_skel_mesh.flag` on the console and `ME_FULL_SKEL_MESH` on the host bring the whole read back. `boot.log` says `ME full_skel_mesh=`.

## Why it is safe
The two loaders share their code; the short one stops before the triangles. The skeleton stays at its place when the triangles come later,
because poses point to it.

## Proof
- `me_trees_read_only_the_bones_of_a_mesh`: every mesh of the nine zones of Flight, from closed packages. Names, parents, places of the bones,
  bounds, materials and the triangles for shots are the same bytes as in the whole mesh.
- `me_trees_read_the_triangles_of_the_riot_shield`: the shield still stops shots.

## Gain
| | Host | Vita |
| --- | --- | --- |
| First guard or weapon | not measured here | 60 to 104 ms before (r13); after: not measured when this was written |

## Limits and reuse
After the kept bytes are gone, the triangles of a mesh from a closed package cannot be read any more. Only the preview of the host asks for them.
