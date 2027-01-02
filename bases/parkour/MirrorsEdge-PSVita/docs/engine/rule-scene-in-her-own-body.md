---
title: A scene plays in Faith's own body and gives it back when it ends
kind: rule
scope: game
status: host-proven
commits: [a3c61679, 3553cfcb, d64f2ba5]
files: [src/core/animtree.cpp, src/core/animtree.h, src/core/matinee.cpp, src/core/me_matinee.cpp, src/core/me_matinee.h, src/core/pose_plan.cpp, src/core/pose_plan.h, tests/unit/test_me_sp01_vita.cpp, tools/pc_function_bench/cases_scene.py]
games: [Mirror's Edge]
---
## Problem
A cutscene replaced the pose of her arms in one tick, and at the end her arms jumped back. Her eyes, which hang on the same
bones, jumped with them. Her whole body, the one in shadows and mirrors, kept its old pose for the whole scene.

## Cause
The scene had a pose of its own beside her animation tree. The PC has none. It writes the clip in the slots of her tree that
have the name of the track, in `Mesh1p` and `Mesh3p`:

| When | PC | What it writes |
|---|---|---|
| start | 0x012be6d0 | the slots of both meshes |
| each step | 0x012be9a0, then 0x00cf30f0 | clip and place, not playing, root options 2 |
| each step | 0x012b9fd0, then 0x00cefc10 | the weights of the track |
| end | 0x012beab0, then 0x00ceff80 | weight 0 in 0.1 s |

## Change
`MeMatineeCast::pose_player` gives the clip of the track to `scene_clip` and `scene_weights` of both trees. No scene is named.
Three rules of the PC came with it:

- A node with weight but no clip gives the reference pose (0x00d05080, 0x00cedcb0). Ours gave nothing.
- `Matinee::terminate` calls `FinishAnimControl` on the player (0x00e3fe00). The input comes back later by its own delay,
  one second in the bag scene, and does not hold her body.
- What moves her with a bone turns her controller too in cinematic mode (0x00d1db08), so her view does not swing by 47 of
  65,536 every second tick.

This changes the game.

## Why it is safe
Outside of a scene the slots have the weights that they had. Skipping a scene uses the same end, so no half pose stays.

## Proof
The opening of Boat links both the player's pawn and a full skeletal actor to a single animation group.
The PC initializes an instance for each linked actor (0x00e4f688 to 0x00e4f793). Checking the name of the
other actor's mesh dropped the player's BeginAnimControl. After the attachment to the root, walking physics
then changed to falling in tick 0 and cleared the base. The rig reached the far side of the door alone.

`me_boat_opening_carries_the_player_through_the_door` checks the attachment at ticks 30, 150 and 390 and the
return of control at Truck. Before the change the pawn stayed at (7868, 23561). With the change the pawn
reaches (7517, 22212) at tick 150 and (6988, 22233) at tick 390. These are host observations. No PC recording
of this opening was used.

`me_scene_fades_into_her_body_and_out_of_it` plays the bag scene of the first chapter at 30 and 60 Hz, and once with a skip in
the first fade. With `ME_SCENE_BAG` it compares 95 ticks with a recording of the memory of the PC game:

- the weight is the same on every tick of both fades,
- her eyes are 0.007 units off at most and her view 1 of 65,536, from the first tick on the rig to a second after the end,
- the 74 bones of her arms are 0.16 units off at most in the scene and 0.15 after it,
- the place of the pawn moves by 0.0000 when the control comes back.

A skip leaves her at the same place, 0.0000 units and 0 of 65,536 from the end of the whole scene. One tick later the level
itself moves her: a gate that only a skip opens leads to its `SeqAct_Teleport`, 1.69 units and 1.1 degrees away.

The weights are the same bit for bit as the PC function on 4,000 inputs (`scene_weights`). Six wrong programs were red: a fade
of 0.2 s, her body kept until the input, the controller not turned, no reference pose, no fade, no root options.

Not played yet.

## Limits and reuse
Cost at 60 Hz, counted by `work::Counts` without drawing: 23.0 bones per tick in the scene, 11.3 before it and 27.4 in the
second after it. The bones for `Mesh3p` when it is drawn are not in these numbers.

The roll of the view and her right hand differ by up to 0.7 degrees in the first and last half second: the spring that leans
her view (bb965b03) is on another branch. The first fade in the office takes 0.5 s and was not recorded against ours yet.
