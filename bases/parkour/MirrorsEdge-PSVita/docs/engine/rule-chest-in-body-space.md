---
title: The chest keeps its own direction when the legs play another clip
kind: rule
scope: engine
status: host-proven
commits: [92bcf045]
files: [src/core/pose_plan.cpp, src/core/pose_plan.h, src/core/animtree.cpp, src/core/animtree.h, tests/unit/test_pose_plan.cpp, tests/unit/test_me_pose_pc.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
A body that walks or turns with one clip and holds a gun with another one had its chest, arms and gun turned by its
hips. The armed policemen and the outer body of an armed Faith have such trees.

## Cause
`AnimNodeBlendPerBone` takes some bones from its first child and the others from the second one. The port mixed each
bone relative to its parent. A chest from the second child then sat on the hips of the first child, with their
direction added to its own.

## Change
The rule of the PC (0x00cf8d40). The asset lists the bones around the edge of the mask and their ancestors, in
`LocalToCompReqBones`. Their rotations are mixed in the space of the component and written relative to the mixed parent.
Their positions, and all the other bones, are mixed as before. `bForceLocalSpaceBlend` keeps the old way for one node,
as on the PC. The limits below and above which one side is taken whole (0.00001 and 0.99999) and the way between two
rotations (the short one, normalized) are now those of the PC too.

`mask_pose` does this for the live tree and for the pose plan. A plan asks each child only for the bones it needs.

## Why it is safe
- The lists hold 2 to 8 bones per node in this game, all with weights of 0 or 1. The code takes up to 32 bones.
- A list that does not fit its skeleton is refused, the node keeps the old way, and the log names it. The tree of a
  policeman is made on the default body of 108 bones, then he gets his own of 88: the lists are fitted again there.
  `me_flight_policemen_mix_their_chest_in_the_space_of_the_body` checks that his three masks have the rule.
- Other games keep the old way: the rule is asked for with the profile of Mirror's Edge.
- Bones that drive the game move with it: the start of a policeman's bullet (`RightHandIndex2`), the bodies that a shot
  can hit, the weapon he drops, sounds and effects on a socket.

## Proof
`me_pose_chest_of_armed_faith_follows_the_pc`: the outer body of Faith with a rifle, recorded in the PC game, against
two masks and one aim of her tree made here from the game data. Furthest bone of the hips, spine, chest, shoulders,
right arm and legs, in degrees:

| | Ticks | With the rule | Without it |
|---|---|---|---|
| Still, aims from 46 degrees down to 34 up | 52 | 0.08 | 25 |
| Chest and arms in a turn of the legs | 19 | 0.08 | 106 |

- `pose_plan_mask_mixes_rotations_in_the_space_of_the_body` fails without the list of bones.
- Live tree against pose plan (`ME_CHECK_POSE_CHAIN=1`): Flight seed 1, 97,622 plans, 458,576 bones, none different.
  Office seeds 1 to 3: 74,617 bones, none different.
- `me_flight_policemen_aim_with_their_chest`: the pitch of a policeman's rifle against the numbers of the PC, worst
  2.4 degrees at rest as before, 1.2 in the recoil instead of 1.4.
- Actors, tick by tick, against the build before: they part at a shot, whose start is on the gun. Office seeds 1 to 3
  at ticks 373, 474 and 502, Chase at 507, Flight at 6,997.

Instructions of the game thread per tick, MEASURED on the Mac:

| | Median before | after | Heaviest 10 % before | after |
|---|---|---|---|---|
| Office, seed 1 | 2,294 k | 2,316 k | 5,119 k | 5,166 k |
| Office, seed 2 | 2,276 k | 2,302 k | 21,775 k | 21,651 k |
| Office, seed 3 | 2,284 k | 2,310 k | 21,921 k | 21,890 k |
| Chase, player still | 1,857 k | 1,879 k | 5,737 k | 5,746 k |
| Flight, seed 1 | 1,747 k | 1,729 k | 9,467 k | 9,423 k |

The median of the Office costs 0.10 to 0.12 ms on the console, COMPUTED from the instructions.

## Limits and reuse
- **Not compared with a PC guard.** The recordings hold guards who walk and fire, but the PC does not refresh the pose
  of a character nobody sees: their bones stay the same from tick 240 to 288 while their clips go on. The recording
  that would do it: the Office, player still, eyes on the fourth guard while he walks and fires (8 to 12 s), or
  the same tape with the poses of all characters refreshed at each tick.
- What moves the legs of Faith in a turn is another node, not made here. Only her chest and arms are compared there.
- The part of the cost in the render job is not measured.
- Not seen on the console.
- For another UE3 game: the same function serves, once its own `AnimNodeBlendPerBone` is known to have the list.
