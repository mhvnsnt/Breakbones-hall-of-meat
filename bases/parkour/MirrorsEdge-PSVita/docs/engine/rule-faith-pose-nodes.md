---
title: Faith's body follows her aim, her turns, her landings and her moves
kind: rule
scope: game
status: host-proven
commits: [6fd7af10, 7302dad5]
files: [src/core/animtree.cpp, src/core/animtree.h, src/core/pose_plan.cpp, src/core/pose_plan.h, src/vita/me_main.cpp, tests/unit/test_me_sp01_kismet_ai.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
In a turn on the spot Faith's hips and feet turned with the view: her feet slid on the ground. Her chest did not look up
or down, she did not dip when she landed, and several moves always showed their first pose: hands to the right on a
ledge, no look over the shoulder while she hangs, no lean on a sloped ledge, no swing under a bar.

## Cause
The nodes that do this in `AT_C1P` and `AT_C3P` had no code. An aim node left the pose alone, and a node that chooses or
mixes the poses of a move took its first child.

## Change
Each node follows the machine code of the PC (GOG addresses).

| Node | What it reads |
|---|---|
| `TdAnimNodeDirBone` 0x01212E30, `TdAnimNodeAimOffset` 0x01212040, 0x01211E50 | legs against body, view against body |
| `TdAnimNodeTurn` 0x01214B80, 0x012134E0, 0x01213540 | past `ExtendedRegionLimit` she steps with a clip of a quarter turn, and her legs follow at its pace |
| the same node, 0x012133D0, 0x01213540 to 0x01210020 | the clip of the step comes in and goes out over the longer of `BlendWeight` of the new child and `BlendOutWeight` of the old one, 0.2 s when the node gives none |
| clips of that step, 0x00D03200 from 0x00D05080 | `RootRotationOption`: the root keeps the turn of its first frame, because the legs already turn |
| `TdAnimNodeLandOffset` 0x01213A50 | `Landed`: down in `LandInto`, back in `LandOut`, a little too far, then at rest |
| `TdAnimNodeAimState` 0x01210E80 with `ATdPawn::GetAimMode` 0x012BA920 | how the arms aim in this move |
| `TdAnimNodeLedgeWalk` 0x01213350, `TdAnimNodeGrabTransfer` 0x01211B60 | `StrafeFactor`, `TransferHint` |
| `TdAnimNodeGrabbing` 0x012118A0, `TdAnimNodeGrabSlope` 0x01213ED0, `TdAnimNodeSwing` 0x01213950 | the look over the shoulder, the slope of the ledge, the angle under the bar: they mix |
| `TdAnimNodeCustomBlend` 0x01214090 | the weights and times that the script writes in `Activate` |
| `TdAnimNodeBlendList` 0x012117E0 | `bScaleBlendTimeBySpeed`: a slow walk blends slowly |

`faith_pose_old.flag` on the console, or `ME_OLD_POSES=7`, gives the old poses back. Of this number, 1 is the first
person, 2 the outer body, 4 the policemen.

## Why it is safe
- A node acts only while it plays. One that rests costs nothing.
- Only the trees of Faith and of the policemen have these nodes. Alice is not touched.
- `ME_CHECK_POSE_CHAIN=1` builds each pose both ways on Flight: 5961 plans and 41159 bones in the Office fight, none different.
- With `ME_OLD_POSES=7` the actor hash is the one of the parent commit in every tick of the Office and Chase fights, two
  seeds each.

## Proof
A recording of the PC in the Chase, played with its input: turns, looks up and down, a run, a curve, a stop, a jump. Angle of each
bone against the PC, median and 95th percentile, in degrees.

| | before | now |
|---|---|---|
| first person, turns: hips | 38.5 / 40.6 | 0.1 / 0.1 |
| first person, turns: left foot | 53.8 / 56.7 | 0.1 / 0.2 |
| first person, turns: right hand | 7.5 / 15.2 | 0.3 / 0.5 |
| outer body, turns: hips | 50.6 / 62.3 | 0.1 / 0.1 |
| outer body, turns: chest (`Spine1`) | 30.7 / 41.9 | 0.1 / 0.1 |
| outer body, turns: right hand | 37.6 / 41.9 | 0.1 / 0.1 |
| outer body, run: left hand | 1.8 / 37.3 | 0.0 / 0.1 |
| outer body, end of the stop: left hand | 37.3 / 52.3 | 0.0 / 0.1 |
| first person, landing: eye | 1.3 / 2.6, 1.8 units high | 0.0 / 0.0, 0.0 units |
| outer body, landing: hips | 2.3 / 3.8, 4.0 units | 0.1 / 0.1, 0.0 units |
| outer body, after the landing: left hand | 13.1 / 45.4 | 0.0 / 0.1 |

A second recording, in the Office with a rifle. Her legs have the angle of the PC in every tick.

| | before | now |
|---|---|---|
| first person, step: hips | 61.3 / 71.7 | 0.1 / 0.1 |
| first person, step: left foot | 94.7 / 97.7 | 0.0 / 0.1 |
| first person, turn: right hand | 3.9 / 13.2 | 0.0 / 0.0 |
| outer body, stands: hips | 16.4 | 0.0 |
| outer body, step: hips | 58.3 / 77.4 | 0.1 / 0.1 |
| outer body, step: chest (`Spine1`) | 31.5 / 42.1 | 0.1 / 0.1 |

The first version changed to the clip of the step in one tick. The chest was then 18 degrees off when the armed step began
and 23 when it ended, and came right in six ticks. The PC gives the clip a sixth of its weight in each of six ticks, at both
ends (`me_flight_armed_step_fades_in_and_out`, red with the first version).

The start of the Chase: the level puts her legs 86 degrees from her view, and one step brings them to 26608, the value of
the PC (`me_flight_chase_starts_with_a_step_of_her_legs`; the legs stayed at 10922 before).

Unit cases, both ways to build a pose, red with the old code and green now: `me_faith_steps_when_she_turns_on_the_spot`,
`me_faith_dips_when_she_lands`, `me_faith_pose_nodes_follow_the_move`.

Cost on the host, with the sheet `rule-arm-springs.md`, against `ME_OLD_POSES=7` of the same build. Office fight, 600 ticks,
the mean of six seeds and the lowest and highest seed, in millions of instructions a tick (one is about 4.8 ms on the
console).

| new | whole tick, mean | heaviest tenth | animation alone |
|---|---|---|---|
| first person | +0.013 (-0.005..+0.043) | +0.032 (-0.066..+0.165) | +0.007 (+0.005..+0.009) |
| outer body | +0.005 (-0.007..+0.020) | +0.026 (-0.026..+0.103) | +0.002 (-0.001..+0.004) |
| policemen | -0.006 (-0.019..+0.018) | -0.037 (-0.206..+0.100) | +0.004 (+0.001..+0.007) |
| everything | +0.006 (-0.005..+0.022) | -0.008 (-0.076..+0.098) | +0.012 (+0.009..+0.017) |

The whole tick moves by more than the poses cost, because a fight goes another way. The animation column is the cost:
0.06 ms. Chase, two seeds: animation +0.012. The console has not measured it.

## Limits and reuse
- The poses of the ledges and of the bar are read from the machine code and tested against its formulas. No recording
  holds them.
- The poses drive the game in a few places: a shot at Faith aims at a bone of her outer body, and so do the hits of a
  punch, the sound and the dust of a slide and of her steps. A fight can go another way than before.
- `TdAnimNodeWeaponPoseOffset` still leaves the pose alone. The hands have their own sheet, `rule-hand-controls.md`.
- For another UE3 game: `AnimNodeAimOffset` and `AnimNodeBlendList` are the engine's, the rest belongs to this game.
