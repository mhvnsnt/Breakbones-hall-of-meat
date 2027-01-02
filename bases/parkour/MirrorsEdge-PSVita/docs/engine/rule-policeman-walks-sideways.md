---
title: A policeman who looks at something keeps his body turned to it while he walks
kind: rule
scope: game
status: host-proven
commits: [d09ccd6a]
files: [src/core/me_path.cpp, src/core/me_sp01.cpp, tools/pc_function_bench/cases.py, tools/pc_function_bench/host_path.cpp]
games: [Mirror's Edge]
---
## Problem
A policeman who walked with his eyes on the player turned his whole body to his way. On the PC he goes sideways, or
backwards, with his gun on the player. At Rooftop_Action the policeman near the first wall walks sideways in 12 of 12
recordings of the PC, and did it in 0 of 36 runs of ours.

## Cause
The step of a walk turned his body at each tick. The PC (0x01238bdc) turns it only when nothing holds his heading. The
turn of the controller towards the point (0x011e8fe0) was right, and lost a tick later. Each step before the turn had its
own case in the bench. The turn had none.

## Change
- `keeps_heading`: a start animation (moves 42 and 43) holds his heading, and so does `TdFocusHandler.HasFocus`
  (0x01239820): a point, the player or an actor. "Where he goes" (kind 3) and "nothing" (0) do not.
- While it is held, he is pushed straight to the place of his order, his turning speed is 0, his direction of movement is
  the way he faces, and he is not asked for the next node of his route (0x012347c0, 0x01234d10).
- `ME_GAZE_WALK_OFF=1` gives the walk before this rule, for a comparison.

## Why it is safe
- There is one condition, and the scripts of the game choose it: `UpdatePawnFocus` gives kind 3 to a man who runs, and
  the classes with their own version (the heavy gunner, the helicopter, the riot shield in its melee state) run it as it is.
- Nothing is tuned. The speeds, the turn and the damping are the ones he had.

## Proof
Case `walk_on` of the bench runs the whole PC function 0x01238760 with the steps before the turn answered: 4,000 inputs
over the six kinds of focus and five moves give the same body, direction, push and questions about the next node. On four
inputs the turn ends one place of the sine table away. With `ME_GAZE_WALK_OFF=1` 2,716 of the 4,000 differ.

With the player held on the path of the PC at Rooftop_Action, he walks sideways in 36 of 36 runs, and his next start has
the same two choices of node as in the 12 recordings.

Two unit cases of the policemen in the lift changed with the rule, both in the test only. In the turn case the player is
protected and changes sides, because he no longer turns away from her to walk: 172 full turns. The case of rifle and chest
leaves out the rows where a shot starts while the last shot of the walk still holds his arms: 4 of 680. The other 676 are
within 0.9 degree of the PC.

## Limits and reuse
- A man who walks sideways plays the walk clips of his side. Their look on the console was not seen yet.
- For another game: compare the end of a step too, not only the decisions before it.
