---
title: Faith's arms follow her view, and her clips move her view
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [1caa0f68, d94828f9, 228dab40, b64efbaa, f2f4d6cf, a8e4328d]
files: [src/core/animtree.cpp, src/core/pose_plan.cpp, src/core/pose_plan.h, src/core/me_parkour.cpp, tests/unit/test_me_sp01_kismet_ai.cpp, tests/unit/test_me_slide_pose.cpp]
games: [Mirror's Edge]
---
## Problem
- When she looked up or down with a weapon or in a run, her arms stayed level. With the machine gun they were 34 degrees off
  the PC at 34 degrees of view, in a run 70 degrees off at 70.
- Her view never moved with her body: no kick at a shot, no swing at a caught ledge, no roll when she stood up.

## Cause
1. The two controls `SpineXLeft` and `SpineXRight` (`TdSkelControlAim1p`, 0x01222D50 and 0x012220C0) had no code.
2. `ATdPawn::PlayCustomAnim` (0x012BAA50) sets `bDeltaCameraAnimation` on the clip that starts in `CustomCameraNode` or
   `CustomWeaponNode1p`. We did not. The two places that read the flag were there and never ran: the clip copies the bone of
   the eye onto the bone of the camera (0x01212590), and the view adds the turn between both (0x012B5690).

## Change
1. The mode of `ATdPawn::GetAimMode` (0x012BA920) says which arms follow: both in a run or with a heavy weapon, the right one
   alone with a pistol, none in a move that keeps its own arms. The strength changes over 0.5 s, 0.1 s in moves 17 and 63.
   The control turns the arm by the view and moves it by the reach of the neck.
2. `play_custom_anim` sets the flag after a clip has started in one of these two slots. The scripts and the two readers do
   the rest.

3. `arm_aim`: the turn (0x012220c0) and the reach of the neck (0x011b3a00) are one function for the game and the bench. The reach along the view is
   taken from the sine table of the PC (`rot_to_vector`) and no longer from a quaternion, which changes last bits (f2f4d6cf). a8e4328d keeps
   that version in the merge with the branch of the crossfader, which had one of its own.

## Why it is safe
- The arms do not move the game: with and without them the hash of every tick is the same on the whole Flight (3 seeds) and on
  the route with deaths.
- **The camera moves the game, as on the PC.** A shot starts at the view and goes along it (`GetBaseAimRotation` asks
  `GetPlayerViewPoint`), so a second shot during the kick leaves up to 8 degrees aside. The scripts are the same ones on both
  sides; only the turn was zero.

## Proof
| What | PC | Before | Now |
|---|---|---|---|
| Roll of the view while she stands up, 18 ticks, twice (level roof, slope) | 1.39 / -1.17 degrees | 0 / 0 | the same, 0.00 off in every tick |
| Pitch and roll of the view, every shot of the pistol | up to 0.57 | 0 | 0.01 off at most |
| `me_slide_pose_sp00_30hz`, `_60hz`, `_full_entry` | 1.39 / -1.17 | red, 0 / 0 | green, 1.39 / -1.17 (60 ticks a second: 1.39 / -0.99) |
| `me_her_arms_follow_the_view_up_and_down` | - | red | green |

Shots, five view angles from -46 to 46 degrees for the machine gun (15 aim lines) and three for the pistol (8), standing:

| Aim line against the PC | Before | Now |
|---|---|---|
| Start, from her place | 0.07 units at most | the same |
| First shot of a burst, single shots | 0.000 degrees | 0.000 |
| Second shot of a burst | 0.82 to 0.85 degrees off | 0.000 |
| Third shot of a burst | 0.82 to 0.85 degrees off | **0.26 to 0.29 off, open** |

Three pistol lines have no value: a policeman hit her on the PC 2 to 14 ticks before, which turns the view. The spread is random on
both sides, 1.2 degrees at most, and not compared further.

Function bench: `arm_aim` and `swan_neck` give the same bits as the PC on 4,000 inputs each, `arm_way` is near: only last bits differ.

The recordings have 30 ticks a second. The value for 60 is not recorded: it is the recorded clip times the weight of its fade.
Cost: none measured (1.990 against 1.991 million instructions a tick).

## Limits and reuse
- Open: in a burst the clip of the second shot and later ones starts one tick earlier than on the PC, so the third shot leaves
  0.26 degrees lower. The likely reason is the order in a tick: there the refire comes after the mesh of the pawn has moved, here
  before. It concerns everything a weapon starts, not this change, and is not repaired here.
- Her view when she is hit is another change (branch me/hit-turns-view).
- On the recording of the slope the view differs from tick 376 on. That is not the view: she catches a ledge on the PC, and
  falls in ours, because of a contact with a wall three ticks before.
- A test must compare the bone of the eye and the bone of the camera in the space of the mesh. They have different parents;
  in the space of the parents the roll is wrong by 0.1 to 0.5 degrees.
