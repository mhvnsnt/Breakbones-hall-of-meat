---
title: Keep each pose as a plan and evaluate only the bones asked for
kind: perf
scope: engine-in-game-file
status: vita-measured
commits: [622bc9dc, 6c3cdae9, a5736ed8, 1dcd9055, 25297eae, 23010b33, 02619e15]
files: [src/core/pose_plan.cpp, src/core/pose_plan.h, src/core/animtree.cpp, src/core/animtree.h, src/core/actor_collision.cpp, src/vita/me_main.cpp, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem

In the fights of Flight the bones of the characters take 57 to 65 % of the animation time. Each tick built them whole: both bodies of the player, every weapon, every policeman whose clip carries him. Then a question about one bone, such as where a weapon is, built another policeman.

## Cause

Nearly all of these bones had no reader. The body `Mesh3p` of the player is never drawn and answers two questions about one bone. Root motion needs the clips but no bone. A place in the space of the component needs only the bones between the root and the one asked for, about ten.

## Change

A tick no longer evaluates bones. `pose_chain_slow.flag` (`ME_POSE_CHAIN_SLOW` on the host) builds each pose whole, as before. It walks the tree once and writes a plan: the clips with their times and weights, the masks, the aims, the swing and the controls that turn one bone. Root motion comes out of the same walk. A reader then gets its bone from the plan:

- a bone, a socket, a socket of an effect: the bone and its ancestors
- a trace against the bodies of a character: these bodies and their ancestors, in one go
- a drawn character: what is still missing

A bone is evaluated once per plan. The evaluation goes backwards through the plan first, to learn which bones each clip has to give. Where a mask takes a bone from one side only, the other side does not sample it. The drawn body of the player costs 99 k instructions that way, 119 k before.

The plan holds copies and decoded clips, nothing live. The nodes can move on after it. A level that leaves evaluates the waiting plans first, because they may name its clips.

A policeman without root motion has no plan until the first question of the tick, as before, so a script that changes a node in between still counts.

`GetBoneLocation` and `GetBoneMatrix` ask the same question after the pose is made. They composed the matrices of the whole skeleton and kept one. They now compose the ancestors of the bone only, with the same operations in the same order. The same switch gives the whole skeleton again. A component that hangs on a socket still composes everything.

## Why it is safe

The plan uses the operations of the tree in the same order, through the same functions (`ClipPose::bone`, `mask_bone`, `AimPose::apply`). Each bone depends on its own tracks and weights only. A Matinee pose of the player, a trace observer and a skeleton above 256 bones keep the old path.

## Proof

`ME_CHECK_POSE_CHAIN=1` builds the pose at once from the live tree when the plan is written, then compares each bone the plan gives with it, byte by byte, and the root motion too.

| Route | Seed | Plans | Bones | Different bones | Different root motions |
| --- | --- | --- | --- | --- | --- |
| Flight, Start to Plaza | 1 | 100,700 | 1,591,608 | 0 | 0 |
| Flight, Start to Plaza | 2 | 100,321 | 1,580,497 | 0 | 0 |
| Flight, Start to Plaza | 3 | 100,121 | 1,577,484 | 0 | 0 |
| Office with two deaths and restarts | 1 | 47,867 | 709,385 | 0 | 0 |

On these four runs the hash of all actors and the hash of all drawn poses equal those of the old path on every tick. On the three Flight seeds that old path is the program before this change. The 79,317 hashes of skinned meshes of `ME_ROUTE_DRAWS=1` on Flight seed 1 are the same too. The address and undefined-behaviour sanitizers report nothing on Flight seed 1 and on the route with deaths, with the drawn poses. On Flight seed 1 no question of the gameplay builds a whole pose any more. `test_pose_plan.cpp` holds the public cases.

Of the 578 selected cases of Mirror's Edge, on data cooked for this revision, 548 pass with the check on and no byte differs. 23 are skipped for lack of data and 2 names are not in the host program. Five fail, with the same messages as on the program before this change: `me_audio_sp00_first_course_has_no_cold_wave_variants`, `me_controls_30fps_sp00_intro_and_gap`, `me_fall_death_sp00_first_gap`, `me_ledgewalk_sp00_pad` and `me_walking_sp00_plank_edge_and_railings`.

`ME_CHECK_BONES=1` compares each answer to a script with the whole skeleton, byte by byte: 4,073, 4,065 and 4,089 bones in the Office fight, seeds 1 to 3, no difference. `me_sp01_one_bone_has_the_bytes_of_the_whole_pose` does it for 753 bones of seven meshes, with a scaled component and actor, bones on sockets, and a policeman whose controls force a bone. It fails when the chain leaves out the pivot or is used on a socket. All 17 routes of `tools/vm_compare.py` are the same.

## Gain

Flight seed 1, Office ticks with policemen, instructions of the game thread per tick.

| Part | Host | Vita |
| --- | --- | --- |
| Animation tick, median | 1,043 k to 331 k | -3.06 ms |
| Animation tick, p95 | 2,359 k to 1,320 k | not measured |
| Snapshot, median | 151 k to 249 k | not measured |
| Snapshot, p95 | 676 k to 761 k | not measured |
| Tick and snapshot together, median of the difference | 885 k fewer | not measured |

By the fit of `fps-tick.md`, 885 k instructions are about 4 ms on the Vita.

The console measured more than that. Office, 90 s, three runs with the plans and three without, over bd73f32b, taken in turn. The spread is the largest difference between runs of one arm:

| Phase | Median, ms | Spread | p90, ms | Spread |
| --- | --- | --- | --- | --- |
| Pose | -4.95 | 0.22 | -7.48 | 0.29 |
| Tick | -5.38 | 0.75 | -7.21 | 1.42 |
| Streaming | -0.18 | 0.05 | +1.54 | 0.37 |

The frames under 20 FPS fall from 15.0 - 17.1 % to 8.3 - 8.9 %, those held at 30 FPS rise from 23 - 25 % to 38 - 41 %. The rise of the streaming is not explained.

An earlier version, a chain of bones for the one question of a policeman, was not proven in the Office: median tick -0.84 ms, with 0.84 ms between two identical runs. In the Avenue, 45 s, two runs each of e1530d98, it is:

| Phase | Median, ms | Spread | p90, ms | Spread |
| --- | --- | --- | --- | --- |
| Pose | -1.35 | 0.06 | -1.92 | 0.13 |
| Tick | -1.26 | 0.12 | -2.01 | 1.40, not proven |

The median frame of the Avenue is held at 30 FPS, so it does not change.

The snapshot pays more than before: the drawn poses are now evaluated there and no longer in the tick.

One bone for a script, host instructions, Office fight, seeds 1 to 3: the mean went from 3.951 M to 3.935 M per tick. That is 0.08 ms by the usual fit, COMPUTED. Two identical runs differed by 0.003 M. The heaviest 10 % shows no gain, 6.236 M against 6.256 M.

## Limits and reuse

What is left of the full pose is that of the drawn characters. In the rest of the animation the nodes themselves dominate. `pose_plan.*` knows nothing about the tree. Another game needs its own walk that writes the plan.
