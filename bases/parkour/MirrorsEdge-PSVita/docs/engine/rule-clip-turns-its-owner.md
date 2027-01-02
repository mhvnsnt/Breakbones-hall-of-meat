---
title: The turn of a clip turns whoever owns the mesh, Faith too
kind: rule
scope: engine
status: host-proven
commits: [4fd17517, a141194d]
files: [src/core/animtree.cpp, src/core/me_parkour.cpp, tests/unit/test_me_sp01_vita.cpp, tests/unit/test_me_pc_oracle.cpp]
games: [Mirror's Edge]
---
## Problem
In the kick from above (move 82) Faith kept her heading. On the PC the clip turns her by 465 units, 2.6 degrees, while she
comes down.

## Cause
`USkeletalMeshComponent::UpdateSkelPose` (0x00d235c0, from 0x00d23c28 on) gives the turn of a clip to the owner of the mesh when
the mesh has root motion and its `RootMotionRotationMode` is 1. It does not ask whose mesh it is. Ours asked: guards took that
path ([their entry](rule-clip-turns-policeman.md)), and she was turned by hand from her own copy of the clip in six moves: the
ladder top (22), the turns on the ground, in the air, off a wall and on a bar (24, 25, 50, 60), and the corners of a ledge. A
clip in any other move turned nobody.

## Change
- `clip_inputs` reports the turn of a clip that gives it away (`RootRotationOption` 2) for her as for a guard. `turn_with_clip`
  runs for both, in the tick of her mesh.
- The turning by hand in `take_root_motion` is gone, so nothing turns her twice. What stays there is the movement of the clips
  that the tree does not read, and the end event of the turns on a bar and in the air.
- Five clips are no longer decoded for it at the start.
- The controller takes the yaw of her body, as the PC writes it. The old code added the turn to the yaw it had.

## Why it is safe
Old and new were compared tick by tick over the tests that reach these moves, on one build but for this change:

| Move, test | Ticks | Her place | Her yaw |
|---|---|---|---|
| Ladder top, `me_ladder_sp00_ladder_top_and_descent` | 157 | same | 1, and 67 in the last tick of the clip |
| In the air, `me_parkour_sp00_air_turn_and_get_up` | 138 | same | 1 |
| Off a wall, `me_parkour_sp00_wall_turn_and_jump_to_grab` | 64 | same | 1 |
| On a bar, `me_pc_oracle_sp00_bar_turn` and `me_swing_sp00_vita_pad` | 1,829 | same | 2 |
| Corners of a ledge, `me_shimmy` | 4 corners | 0.005 units | 1, and 10 to 21 in the last tick of the clip |

No test reaches the turn on the ground (24).

The PC part of the rule is the same code for a guard, which was proven before.

## Proof
- Bench case `clip_carries_her` (0x00d235c0) of `me/bench-animation`, in a trial merge: 4,000 states, the same as the PC but for
  0.0005 in the speed. Her yaw was wrong on 1,376 of them. `clip_carries`, the same for a guard, stays the same as the PC. The
  host of that branch has to set `td_player` for her and ask `clips_turn` in place of `td_bot`.
- `me_flight_the_kick_from_above_carries_her_down` compares her yaw and the one of her controller with a PC recording in each
  tick, within 1 unit: 70 checks red before, green now. The place to the side is now held to 0.2 units in place of 1.5.
- `me_pc_oracle_sp00_air_turn_look`: four air turns against a PC recording, after no look, 20 degrees to each side and 45 degrees. All 920
  ticks agree in place and speed, her yaw and the one of the view within 1 unit. The yaw of the look tick is set from the recording.
- `me_pc_oracle_sp00_bar_turn`: four turns on a bar against a PC recording, green before and after.
- 48 runs of the touched tests, none skipped, all green: pull-ups, bars, ladders, swing, shimmy, kicks and falls.
- Three whole routes with and without the turn, on the same base. The Edge ends at tick 9,179 in both, the Flight at 16,352 and
  the tutorial at 8,219 in the last room. In the Edge and the Flight the pose is the same in every tick and the whole world is
  the same in every 60th tick. The tutorial has no such hash: its 35 rows and its trace of place, yaw and move are the same.
  These routes play the moves 22 and 60, not 24.
- The three training tests with the partner are green with and without the turn.
- The whole suite has not run. Not played yet.

## Limits and reuse
- The air turn drops a look away from her body when it starts. `me_parkour_sp00_air_turn_and_get_up` sets such a look by hand, 20
  degrees. In the PC recording it does not arise: in the air her body follows the view in the same tick.
- The last tick of a clip does not turn her when its end event switches the mode off, 67 units on the ladder top and 10 to 21 on a
  corner. The script then sets her body to the ladder or the wall. The order is the one of 0x00d24b60, nodes and scripts before
  the pose. No recording shows such a last tick.
- On the bar her yaw drifts from the PC by up to 34 units, 0.2 degrees, over the fast part of the turn. It did before, so this is
  not the rule but how the turn of one tick is read from the clip. Not looked into.
