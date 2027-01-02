---
title: Faith's hands reach the weapon, the wall, the ledge and the place of the script
kind: rule
scope: game
status: host-proven
commits: [790560e8, 8381c335]
files: [src/core/animtree.cpp, src/core/pose_plan.cpp, src/core/pose_plan.h, src/core/skelmesh.cpp, src/core/skelmesh.h, src/core/me_ragdoll.cpp, src/core/me_player.cpp, tests/unit/test_me_sp01_kismet_ai.cpp, tests/unit/test_me_sp01_vita.cpp, tests/unit/test_pose_plan.cpp]
games: [Mirror's Edge]
---
## Problem
Faith's left hand floated up to 7 units beside her rifle, and a policeman held his with one hand. In front of a wall her
hands stayed 11 units from the place they touch on the PC, and they came up 6 ticks early. A pistol did not throw her hand back. On a ledge or in a vault
the hands were where the clip puts them, not on the edge. When she looked down in a run, her hips did not move back.

## Cause
The controls of `AT_C1P`, `AT_C3P` and `AT_Cop` that do this had no code. Scripts and nodes wrote their strength and their
place, and nothing read them. The two box traces that look for a wall (0x012B4F10) stopped at every
volume and at the triangles of every mesh.

## Change
A control applies at the end of the pose, whole or bone by bone, after the clips and the masks. Each one follows the
machine code of the PC (GOG addresses).

| Control | What it does |
|---|---|
| all that pull a hand, 0x00D15120 | the two bones of the arm turn so that the hand is at the place, or as near as the arm allows |
| `TdSkelControlLimb` 0x012229D0 | `bDisableRotationAdjustment`: the upper arm keeps its roll |
| `LeftHandLocalIKController`, with the node 0x012128C0 | the left hand holds `LeftHand_GameIK`, unless the weapon is a pistol or she throws it away. A policeman asks `bEnableInverseKinematics` |
| `TdSkelControlRecoil` 0x01222B60 | a shot with a pistol puts the hand back, it waits, then comes home |
| `TdSkelControlAgainstWall` 0x012246B0 | each hand goes to the place it touches, inside a box in front of her; each tick covers a share of the way that is left, 6 times the length of the tick |
| `LeftHandWorldIKController`, `RightHandWorldIKController` | the script puts the hands on a ledge or on the edge of a vault |
| `HipsControl`, `OneHandedRightShoulderOffset` 0x00D134C0 | the script moves the hips along the axes of the actor, the shoulder along its own |

The two traces ask what a move would (0x011F3F40 with 0x22C6): simple collision, the volumes that stop her, one unit back
from the surface. A hand does not rest on a `BlockingVolume`.

The order is that of the PC (0x00D1E430): the branch of `LeftHand_GameIK` first, because it hangs from the right hand.
A request for a control that is on starts its whole blend again (0x00D0FCA0), so the hand comes quickly, then slowly.

`faith_pose_old.flag` and `ME_OLD_POSES` of `rule-faith-pose-nodes.md` turn the controls off too, not the wall traces.

## Why it is safe
- A control without strength is one read of a number a tick. It has no part in the pose.
- `ME_CHECK_POSE_CHAIN=1` builds each pose both ways in the Office fight: 6118 plans, 42315 bones, none different.
- Office, six seeds, and Chase, two seeds: the actor hash of 600 ticks is the one of the parent commit. The controls
  alone, also with `ME_OLD_POSES=7`. She stands still there; in front of a wall `AgainstWallState` changes later than before.

## Proof
Recording of the PC in the Office with a rifle, played with its input. Left hand against the PC, degrees, median and 95th
percentile.

| | before | now |
|---|---|---|
| first person, at rest | 1.5 / 7.7 | 0.0 / 0.0 |
| first person, turns | 0.9 / 1.6 | 0.0 / 0.0 |
| first person, walk | 1.7 / 8.6 | 0.4 / 1.0 (the sway, the same as the right hand) |
| outer body, turns | 1.9 / 4.0 | 0.1 / 0.1 |
| outer body, walk | 1.4 / 7.7 | 0.1 / 0.4 |

From tick 12 on the PC the hand is 0.00 units from `LeftHand_GameIK`; ours was up to 7.3, now 0.00.

Recording in the Chase, she runs into a wall and stays there. Largest distance of the hands from those of the PC,
in units, left / right.

| | before | now |
|---|---|---|
| first person, ticks 324 to 335, she comes near | 36.4 / 32.4 | 5.5 / 4.5 |
| first person, ticks 336 to 349, she stands there | 27.8 / 21.3 | 1.0 / 0.8 |
| outer body, ticks 324 to 335, she comes near | 35.3 / 32.6 | 1.8 / 1.8 |
| outer body, ticks 336 to 349, she stands there | 24.5 / 22.5 | 0.6 / 0.6 |

The game finds the wall in tick 330, as on the PC, at y 3837.0 for both hands. Before, it found a mesh in tick 324 and a
volume in tick 326. `me_flight_hands_pass_a_volume_and_find_the_wall` asks again at four places of the recording: red
before, with the hands at 3768 and 3728.

Cases, green now and red with `ME_OLD_POSES=7`: `me_a_shot_throws_her_hand_back`, `me_the_left_hand_holds_the_weapon`,
`me_a_policeman_holds_his_rifle_with_both_hands`, `me_the_hands_reach_the_place_of_the_script`,
`me_the_hips_and_the_shoulder_follow_the_script`, `me_the_hands_rest_on_the_wall`.
`arm_recoil_bends_the_arm_like_the_pc`: 12 random arms, solved by the machine code of the PC in an emulator: axes 0.0004
apart, places 0.0008 units. Red without the line that keeps the roll.

Cost on the host over the parent commit, animation alone: +0.003 million instructions a tick in the Office (+0.001..+0.005,
six seeds), +0.001 in the Chase: 0.01 ms by the formula of `rule-faith-pose-nodes.md`. The wall traces also look at the
movers near her now: +0.012 million a tick in the Office (+0.010..+0.014, collision alone, six seeds), +0.007 in the Chase,
0.06 ms. The console has not measured it.

## Limits and reuse
- When this was written no recording of the PC showed a pistol, a ledge, a vault or a look down in a run. Those were read from
  the machine code and tested against its formulas. `rule-arms-and-camera-follow.md` has the recordings.
- The feet (`TdSkelControlFootPlacement`, PC 0x01223770) have [their own entry](rule-feet-on-the-ground.md).
- The eyes, the heads and the eyelids of the policemen are in `src/core/me_training.cpp`.
- `SkelControlLimb` belongs to the engine. A tree with other axes than `X` and `Y`, or with `bMaintainEffectorRelRot`, is
  left alone with a note in the log.
