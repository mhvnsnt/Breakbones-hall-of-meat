---
title: The arms stay behind a turn of the view, and sway
kind: rule
scope: game
status: host-proven
commits: [6fd7af10]
files: [src/core/animtree.cpp, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
Faith's arms and her weapon were glued to the view. The chest of a policeman did not run ahead of his turn.

## Cause
`TdSkelControlLazySpring` and `TdSkelControlRandom` ran for the eyes of Faith only (`rule-camera-lean-in-a-turn.md`,
`rule-camera-shake-action.md`).

## Change
The same two ticks (0x01223210, 0x01223560) now run for every bone that has these controls: `SpineX`, `RightHand`, the
two `Spine` arms and the neck of Faith, the chest of the policemen. A control with `bSetStrengthFromAnimNode` takes the
weight of the nodes it names (0x00D132A0). The two `Spine` arms name the same pair of sways: a control that two bones
share ticks once in a tick (`ControlTickTag` on the PC).

## Why it is safe
- Two controls of each class were already compared with the machine code, number by number. The code is the same.
- `ME_CHECK_POSE_CHAIN=1`: no bone of 41159 differs.
- The noises of the arms and of the camera draw from the C rand, as on the PC. The rand of the game is not touched.

## Proof
- `me_arms_stay_behind_a_turn_of_the_view`: in a steady turn each of the six springs has its angle, and the two bones
  turn by exactly their product. Red with the old code.
- `me_arms_sway_once_in_a_tick`: red when each bone ticks the shared sway.
- Recording of the PC in the Chase, first person, while she turns: right hand 7.5 degrees from the PC before the two
  changes of this day, 0.3 now; left hand 6.0, then 0.2.
- Cost: counted with `rule-faith-pose-nodes.md`, about 0.06 ms for both together on the host count.

## Limits and reuse
- In a run the hands are 1.5 degrees from the PC (95 %: 2.5). The PC draws other random numbers than we do, so two sways
  of the same size do not match tick by tick. Their spread is 211 and 299 units on the PC, 248 and 363 here.
- The head of the outer body is up to 6 degrees off on the axis of its own sway, 0.1 on the two others.
- The chest of the policemen is not compared with a recording.
