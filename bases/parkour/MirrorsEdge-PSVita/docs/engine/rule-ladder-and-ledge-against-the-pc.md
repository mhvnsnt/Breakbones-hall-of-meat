---
title: On a ladder and on a ledge she moves by the numbers of the PC
kind: rule
scope: game
status: host-proven
commits: [3df6ee72, c9af95f6, b3f11d70]
files: [src/core/me_ladder.cpp, src/core/me_zipline.cpp, src/core/me_parkour.cpp, src/core/ue_math.h, src/core/me_player.cpp, tools/pc_function_bench/cases_moves.py]
games: [Mirror's Edge]
---
## Problem
The PC function bench put the ticks of Faith's moves beside those of the PC program. These rules differed:

1. On a ledge, the arm did not come free when she looked over her shoulder.
2. On a ladder without a clip under way, she kept her speed. The PC stops her.
3. A fast way down a ladder lost no speed to the air.
4. From a grip, with two ladders or pipes on the way, she jumped to the nearest. The PC takes the farthest.
5. The step that aims at a precise place rounded gravity too early, by one last bit on 2 of 4,000 inputs.

## Cause
Each rule was written from observation, or from part of the function. For the jump, our loop kept the smallest time of a
hit. The PC sorts the hits by time, goes through all of them and keeps the last ladder it meets.

## Change
- `get_aim_mode`: the rule of a ledge (0x011f2dd0), which asks for the kind of grip, and the one of a ladder (0x011f30e0).
- `climbs_down_fast`: the whole of 0x0120abe0.
- `me_flight` and `me_flown`: one tick of `physFlying` (0x00f00c30) with the speed of `CalcVelocity` (0x012b3050). The
  zipline and the precise moves had a copy each, the fast slide had none. All three now call it. It also limits the
  acceleration, which neither copy did, and rounds the limit of the speed once.
- `me_transfer_to_ladder` (0x01208520): the farthest ladder, and a direction taken from the whole rotation, then flattened.
- `rot_axes`: the products are in the order of 0x004a0d70. It shows in the last bit, and only with a roll.
- `me_pawn_gravity_wide`: gravity before its rounding to a float (0x012b0e90).

## Why it is safe
The three flights had the same formula, so only the last bits of a zipline and of a precise move can change. What a
player can see is computed, not played: a fast slide is 8 % slower after one second and 15 % after two. The map
Subway_Ren-RenCo has three pipes 48 units apart, where a jump can now end on another pipe than before.

The traces are the same as before. The time was not measured on the console.

## Proof
`tools/pc_function_bench`, cases `grab_aim`, `climb_aim`, `climb_tick`, `climb_flight`, `zipline_flight`, `precise_flight`,
`transfer_to_pipe` and `move_tick`: bit for bit the same as the PC on 4,000 inputs or more each. Before the repairs
`grab_aim` differed on 535 inputs, `climb_tick` on 3,452 and `transfer_to_pipe` on 7,164 of 9,534. A program with one
wrong number in each function is red in every one of these cases.

## Limits and reuse
- The world is answered by the case. How the PC gathers the ladders on the way was read, not run. Two ladders at the
  same distance follow the order of its list, which we cannot know. Ours takes the first of the level.
- `rsqrtss` gives both sides our own root: the last bits of a normal are not compared with an Intel processor.
- When a fast slide meets the floor, ours calls `Landed` as before. The collision part of `physFlying` was not compared.
