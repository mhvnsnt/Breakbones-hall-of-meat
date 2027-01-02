---
title: The bone masks of an animation tree are made for the body that uses it
kind: rule
scope: game
status: host-proven
commits: [80764736]
files: [src/core/animtree.cpp, src/core/pose_plan.cpp, src/core/pose_plan.h, tests/unit/test_pose_plan.cpp, tests/unit/test_me_pose_pc.cpp, tools/pc_function_bench/cases_anim.py, tools/pc_function_bench/cases_nodes.py, tools/pc_function_bench/host_anim.cpp]
games: [Mirror's Edge]
---
## Problem
Changes the game, not played yet. Celeste, Kreeg, Miller, Jacknife, one runner and the female patrol officer have 102
bones, and the female pursuit officer has 81. Their trees `AT_C3P` and `AT_Cop` hold masks for a body of 108 or 88 bones.
We used the stored list by number, so the edge of a mask was at the wrong bones. The mask of the chest (`Spine2`) also
took both legs of Celeste. Eight of the ten masks of `AT_C3P` are wrong on her.

## Cause
A mask names its first bones. When a tree starts, the PC makes the weights again from these names, on the skeleton of its
component (0x00cf59d0, 0x00cf56f0). The list in the package is only what the editor left there.

## Change
- `BoneMask::set_branches` makes the weights and the list of the edge on the body, each time a tree gets a body: 1 for a
  first bone and what hangs from it, with `bOnlyJointsBelowParent` only for what hangs from it. The edge is each bone whose
  weight is not that of the bone before it in the list, with all its parents.
- The second child of a mask gets its share of the weight, `Child2Weight` (0x00cee220). It got the whole weight. Two masks
  weigh less than 1. The weight decides which clips move on and send their marks.
- The place of a clip in a group is worked out in 53 bits and rounded once (0x00cf2480, 0x00cf17f0, 0x00ceed00,
  0x00ceed60). In single precision a clip could fall on the other side of its end.

## Why it is safe
No name of a body or a tree is in the code. On the body that a tree was drawn with, the rule gives the stored list, bit for
bit, so Faith, the Fixer and the male officers look the same as before.

## Proof
- MEASURED: `me_pose_masks_are_made_on_the_body_that_wears_them`: 24 of 24 masks, weights and edge, equal the package on
  their own body; 8 of 10 differ on Celeste. `pose_plan_makes_a_mask_from_its_first_bones` needs no game data.
- MEASURED on the bench, 4,000 inputs each, bit for bit: `mask_share` (3,965 differed before), `synch_tick` (1,260 before),
  `clip_place` and `clip_time` (0 before).
- READ, not run beside the PC: 0x00cf56f0 as a whole, and the use of the shared place in 0x00cf17f0.

## Limits and reuse
A mask with more than 32 bones around its edge mixes every bone against its parent, and the log says so. No body of the game
comes near that. No pose of a 102-bone body was compared with a recording of the PC.
