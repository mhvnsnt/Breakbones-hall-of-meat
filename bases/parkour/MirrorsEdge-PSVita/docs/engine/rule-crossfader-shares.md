---
title: A crossfader mixes its two clips even when no blend runs
kind: rule
scope: engine
status: host-proven
commits: [ac8544c9]
files: [src/core/animtree.cpp, tests/unit/test_me_swing.cpp, tools/pc_function_bench/cases_nodes.py, tools/pc_function_bench/host_anim.cpp]
games: [Mirror's Edge]
---
## Problem
While Faith hung under a bar, her legs were in the wrong place: the left foot up to 38 units, the right foot up to 24, the hands
about 1. The player sees her legs on every bar.

## Cause
`AT_C1P` holds the pose under the bar in one `AnimNodeCrossfader`: `swingposefronttop` at .744 and `swingposebackstraight` at
.256. Our tree did not know the class and took the first child alone. The test of the bar had the same mistake in its
expectation, so it was green.

## Change
The node is a kind of its own. Its shares are 1 - `Child2Weight` and `Child2Weight`, as UAnimNodeBlend::TickAnim (0x00CEE0D0)
writes them when no blend runs. Both clips tick, and both enter the pose, the plan of the pose and the question of how far a
pose can reach. This changes the game and was not played yet.

## Why it is safe
One node of the whole game has this class, in the first person tree of Faith. Elsewhere nothing changes.

## Proof
- Bench case `crossfader`, 0x00CF5590 with 0x00CEE0D0, 0x00CEDEF0 and 0x00CEDEA0: 4000 inputs, same bit for bit.
- `me_swing_sp00_first_person_bar_pivot` mixes the clips of the package itself and compares both hands and both feet, over a whole
  swing. Before, mean and largest distance: left foot 17.0 and 37.9 units, right foot 11.3 and 24.1, hands .6 and 1.1. Now .000.
- No recording of the PC holds her body on a bar. The weights are proven, the picture is computed from them.

## Limits and reuse
- Cost: two clips instead of one while she hangs under a bar. Not measured on the console.
- A blend that a script starts (PlayOneShotAnim, BlendToLoopingAnim, SetBlendTarget) is not written: the names of the two functions of
  the crossfader occur in no script of `TdGame.upk`.
- The other classes that our tree passes to the first child, in all packages: `AnimNodeBlend` (the rat of the Scraper, its second share
  is 0, so the first child is right), `TdAnimNodeIKEffectorController` (one child, right) and `TdAnimNodeWeaponPoseOffset` (one child;
  its offsets are applied elsewhere). The selectors of the game are known only for Faith, the guards and the training figures. A tree
  of these on another actor would take its first child.
