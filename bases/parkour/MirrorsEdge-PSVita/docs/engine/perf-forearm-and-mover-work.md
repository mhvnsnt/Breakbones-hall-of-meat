---
title: Share forearm transforms, blend each vertex once and reuse an empty mover box
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [d0c6e6700]
files: [src/core/actor_collision.cpp, src/core/animtree.cpp, src/core/animtree.h, src/core/drawn_poses.cpp, src/core/me_player.cpp, src/core/mover_push.cpp, src/vita/mesh_shapes.cpp, src/vita/mesh_shapes.h, tests/unit/pose_cost.h, tests/unit/test_matinee.cpp, tests/unit/test_me_sp01_kismet_ai.cpp, tests/unit/test_mesh_shapes.cpp]
games: [Mirror's Edge]
---
## Problem

The same number of skinned vertices can take more work when arm shapes change.
A player tick also asks for four related bone matrices and checks contacts with moving geometry.

## Cause

The four [arm shapes](rule-arm-shapes.md) have 973 deltas on a mesh of 4,037 vertices.
Three passes over the relevant delta lists restored, accumulated and wrote some vertices twice.
Each forearm and roll query started a new component transform and ancestor chain.
Full poses walked a bit mask. Foot placement rebuilt each control's ancestor mask.
A mover that could both push and touch could scan the same distant pawns twice.

## Change

Index the moves by bind vertex at load time, preserving target order within each row.
Decode the starting normal once. A changed weight selects the affected rows.
Accumulate each row from its starting values and write it once. Keep the existing
unchanged-weight exit and the counters in units of target deltas.

Borrow one BoneMatrices for all four arm reads, with stack indices. Prepare the union
on a planned mesh without remapping. Compose complete drawn poses in ascending order.
Bind the [foot chain](rule-feet-on-the-ground.md) once per control.

Keep the result of an empty box scan until the end of one encroachment check.
Skip the pawn flag lookup for a stationary contact list with no registered movers.

## Why it is safe

A released shape may be the last writer. When its normal falls back to the authored bytes,
revisit its rows on the next change so that remaining contributors can repack the normal.
Two shapes sharing a mask bit can only cause extra work. Unused vertex bytes stay intact.
Keep missing-bone identities and use the existing parent map on each remapped read.
Each foot still evaluates after the previous pull, including the original ray and contact policy.

Only a successful broad phase with zero pawn boxes in range permits the early return.
There can be no push or script callback in this case. A nearby non-blocking pawn,
a mover without a push pass or a callback that can move a pawn still needs the touch pass.
The second brush ray remains necessary when a body starts inside a volume.

## Proof

- Compare every byte in the split and interleaved streams against a shape-major reference,
  including four simultaneous shapes, overlapping deltas and releases. Repeat on the real
  4,037 vertices with the four package targets. Check all four weights against single-bone
  reads on fresh and cached poses, with planned and full pose evaluation.
- The distant mover test reads two boxes on 810644f20 and one now. Moving the pawn into
  that box still gives a non-blocking contact. The chapter 4 grating and train checks pass.
  All 44 logged foot rays match the reference. The optional whole-pose audit of the train
  reports one root difference on both revisions and zero differing bones.
- Repeat the host routes with ME_ROUTE_STATE_HASH=1000, unsliced streaming and private
  collision fixtures. Compare the state tables byte for byte and the final world hashes.
  Training reports only the final world hash. Chapter 2 uses scene bindings without display geometry.

All eight runs passed with zero deaths and identical tick counts, state tables and final hashes.

| Route | Seed | Ticks | Final world |
| --- | ---: | ---: | --- |
| Training | 1 | 8219 | 4db832d6bd7be9d2 |
| Training | 2 | 8219 | 1f03d6696d486510 |
| Training | 3 | 8219 | 5f68551b6cfd06e2 |
| Flight | 1 | 16481 | 48f6b02f7b67952b |
| Flight | 2 | 16481 | 5e7a470e8baedaec |
| Flight | 3 | 16327 | e8ddcea7ce13bc5e |
| Chapter 2 | 1 | 30093 | 2a28320b941a0bb5 |
| Chapter 2 | 2 | 30117 | c69626ec3e4cfb43 |

A temporary host probe repeated each of the four matrix reads independently on seed 1
of Flight and chapter 2. All 186,296 matrices matched byte for byte. The probe also counted
the calls to the mover touch pass that could return after the push scan. Flight skipped
25,486 of 26,741 second scans, including 1,714 of 1,718 at Office_AfterCS. Chapter 2 skipped
41,645 of 155,229, including 1,157 of 1,410 at Waterfall. Both instrumented state tables
and final hashes matched the reference.

## Gain

Host medians of seven alternating pairs on macOS ARM64 Release with other build work running.
Run the same unit fixtures on the reference and candidate with ME_POSE_COST=1.
Use mesh_shapes_of_the_player_fit_her_cooked_arms, me_update_arms_matches_four_independent_bone_reads
and matinee_me_distant_mover_checks_the_box_once. The benchmark excludes fixture setup.
Both active arm weights change on every iteration of the two-target case.

| Operation | Calls per sample | 810644f20 ns/call | Updated ns/call |
| --- | ---: | ---: | ---: |
| Four changing targets | 10,000 | 9,201 | 3,849 |
| Two changing targets | 10,000 | 4,721 | 3,746 |
| Update1pArms event on the same pose | 20,000 | 1,881 | 944 |
| Distant solid mover and one pawn | 100,000 | 98.1 | 49.6 |

Vita timing still needs a console run. Skin includes parallel list work and can overlap
the next tick. These host measurements cannot establish the change in frame time.

## Limits and reuse

No pose, matrix or collision result survives its validity window. Only the skeleton indices
and bind data persist. The arm display switch continues to leave script-visible weights intact.
The mover shortcut applies only to a mover with both a push and a touch pass.
