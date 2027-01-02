---
title: The hands take the pose of the weapon in the clips made for all weapons
kind: rule
scope: game
status: host-proven
commits: [e752c542, 874269e8]
files: [src/core/animtree.cpp, src/core/pose_plan.cpp, src/core/pose_plan.h, tests/unit/test_me_sp01_vita.cpp, tests/unit/test_me_slide_pose.cpp, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
The hands did not close on a shotgun or a machine gun; repaired from the machine code, not compared with a PC recording.
The game has one set of clips for every weapon, made with one rifle in mind, and one set for each weapon. When a clip of the shared set
plays, the arms of whoever holds a shotgun or a machine gun stay as they are with the rifle: the hands do not close on
the weapon. Five bones of the arms were 10 to 46 degrees away from the pose of the weapon.

## Cause
`TdAnimNodePoseOffset` in the trees of Faith and of the policemen had no code. It passed the pose of its child on.

## Change
The node follows the machine code of the PC (GOG addresses).

- 0x0121BBF0, 0x0121A240: each weapon has a profile, a pair of poses: one from the shared set and one from its own set.
- 0x012106E0: the profile keeps, for each bone, the turn and the move from the first pose to the second.
- 0x012104E0: a clip of a set marked `bIsCommonAnimSet` gets that turn and that move, bone by bone. A clip of the weapon
  itself gets nothing, because it already has the right pose.

The turn is in the space of the bone. The PC works on the stored keys, which hold the opposite of the bone's rotation, and
turns those in the space of the parent: seen from the bone, the side is the other one.

## Why it is safe
- A profile is built once, when its weapon is first drawn. A clip of the weapon's own set costs one test.
  Measured on two fights: 0.01 % and 0.08 % more instructions, at most 0.1 ms a tick on the console by the usual rule.
- Only the trees of Mirror's Edge have this node.
- `ME_CHECK_POSE_CHAIN=1` builds each pose both ways: 2270 plans and 4184 bones, none different.
- **A bone drives the game in three places**: `turn_bot_aim` (0x012329D0) reads `RightWeapon` to aim the shot of a policeman, and
  the scripts read `GetBoneLocation` and `GetSocketWorldLocationAndRotation`. Two fights in the Office and two in the lift, 4000 and
  2700 ticks: every actor in every sample, every shot and every hit are the same with and without the pose. The numbers
  of some objects differ, nothing else. Those policemen hold the rifle whose pose is the shared one, and the gunner of the
  helicopter was not changed. A fight with shotguns or machine guns can change, and is not measured.

## Proof
- `me_flight_shared_clips_take_the_grip_of_the_weapon`: with a shotgun and with a machine gun, a shared clip puts five bones
  of the arms within 0.5 degree of the pose of the weapon. Without the node the case has 10 failures. With the turn on
  the side of the parent it has 10 too.
- The rifle of the policemen recorded on the PC stays at 0.0 to 0.1 degree. This recording cannot prove more: the
  pose of that rifle is the shared one, so its offset is zero. It was also green with the turn on the wrong side.
- **The tables of the game itself.** The packages hold the table that the editor of the PC made with 0x0121BBF0, and the PC
  plays that table. A script made the 34 tables again from the clips with the formula of `build_weapon_pose` and compared
  them, MEASURED on the PC data: 33 have the same bones, every turn within 0.04 degree and every place within 0.005. The
  tables turn bones by up to 98 degrees, so the shotguns and machine guns are in this proof. The script holds the
  formula a second time, it does not run our C++.
- The one that differs is the taser in the hand of Faith seen from outside: the game lists 22 bones, the names give 27
  (shoulder and arm). Not repaired.
- The PC finds the bones by number, ours by name. Bodies with 79, 80, 81 or 102 bones have other numbers, but no policeman of
  `DefaultAITemplates.ini` has such a body and a weapon with a table.
- The 67 cases of the movement pass, and the cases of the policemen give the same results as before.

## Limits and reuse
**The bones of a shotgun or of a machine gun were never recorded on the PC.** The proof is the machine code and the poses of
the game itself. A recording of Faith with each of the two weapons would settle it.
