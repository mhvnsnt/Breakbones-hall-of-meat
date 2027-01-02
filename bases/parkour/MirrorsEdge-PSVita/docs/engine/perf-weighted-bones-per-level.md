---
title: Evaluate and skin the bones used by each mesh level
kind: perf
scope: engine
status: host-proven
commits: [680684b8a]
files: [src/core/animtree.cpp, src/core/drawn_poses.cpp, src/core/drawn_poses.h, src/vita/alice_file.cpp, src/vita/alice_file.h, src/vita/me_sp01_vita.cpp, src/vita/me_sp01_vita.h, src/vita/skin_kernel.cpp, src/vita/skin_kernel.h, src/vita/me_skin.h, tests/unit/test_pose_plan.cpp, tests/unit/test_skin_neon.cpp]
games: [Mirror's Edge]
---
## Problem
A distant guard still paid for a full palette after the renderer chose a lighter mesh.

## Cause
The [PC mesh level rules](perf-pc-mesh-levels.md) change the triangles and weights while the underlying
pose stays the same. A reduced mesh can leave most of the skeleton unweighted.

## Change
At load time collect the root and every bone with a nonzero vertex weight for each VSK level.
Evaluate the required parent chains for deferred poses. Any selected joint of an arm or leg needs
the whole chain and its target space. Lids need the eye joint and head, and the head needs its chest.
Repeat until all inputs are available, including targets attached to another controlled limb.
Build only the required palette entries for both positions and scalar normals.
Keep the original bone indices so the vertex stream and cooked files stay unchanged.

## Why it is safe
The root supplies the common scale. Parent transforms precede their children. When a reused pose
changes level, finish the captured plan before building the new palette. Plans borrow masks owned by the
animation tree. Settle readers before removing a component, clearing a world or erasing an invalid
or departing tree, even when every clip and skeleton stays loaded.

## Proof
`me_skin_used_bones_exact_sparse_palette` compares the output vertex bytes against full skinning.
It covers the scalar normal rows, untouched unused slots, two weighted bones and a separate root.
With `ME_CHECK_DRAWN_POSES=1`, `drawn_poses_sparse_controls_match_the_whole_pose` also compares
every evaluated dependency with the full pose. The tree removal test observes the registry at
settlement on all three teardown paths.

## Gain
Host counted 3 matrix evaluations for the 108-bone test mesh, with identical output bytes.
No separate skin time was measured. Vita timing is pending.

## Limits and reuse
The count is specific to the test mesh. A full pose can still be needed for gameplay, physics or a
level transition. An empty list uses the full palette.
