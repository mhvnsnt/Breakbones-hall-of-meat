---
title: A native never makes the call around it take its default
kind: rule
scope: engine
status: host-proven
commits: [1577a198]
files: [src/core/vm.cpp, src/core/vm_decoded.cpp, src/core/me_parkour.cpp, src/core/animtree.cpp, tests/unit/test_vm.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
She goes round the outside corner of a ledge and the player presses jump. On the PC the first jumps of that turn (tick 29 to 38 of
the shimmy) do not reach the roof: she comes back down in front of the ledge and falls to 3900. In ours she stood on the roof, at
4301. Later jumps did reach the roof in both, but ours was 5.8 to 6.4 units beside the PC.

## Cause
`TdMove_GrabPullUp.StartMove` calls `PlayMoveAnim(2, 'HangHeaveUp', 1, 0.1, 0.2, PawnOwner.IsLocallyControlled())`. The last value
is optional, and it asks for the root motion of the clip.

- On the PC only an empty argument in the code (0x0113eed0) sets the mark "this argument was left out". The end of the arguments
  (0x0113eee0) does not, and a native clears the mark after each optional argument that it reads (0x00ef7282 for example).
- Ours also sets it when a native asks for an argument and finds the end. `IsLocallyControlled` does that, and nothing cleared the
  mark. The script function around it then took its default, false, for a value that the code did give.

So the pull up had no root motion in the pose graph. `MeParkourInput` made up for it and read the clip `HangHeaveUp` alone, at its
whole weight. On the PC the clip starts on top of the corner clip and takes .1 s to blend in: for that time the weights mix the
movement of both, and she still goes round the corner a little.

## Change
- After every native call the mark is cleared, in the original and in the decoded form of the code.
- The pull ups and the corner of a shimmy no longer read their clip in `MeParkourInput`. The pose graph moves her, with the weights.
- The path of the movement goes along the matrix that her body had after its last tick (0x00d23916), for her as for a policeman.

## Why it is safe
There is no name of a move or of a clip in the rule. A native that reads its own optional argument still sees the mark: it is
cleared after the native has returned. **It moves the game, as on the PC.**

## Proof
Recordings of the PC of 25 Dec 2026 (30 Hz, 40 jumps, 20 with the view to the wall and 20 away from it), the same keys on our
host, compared by a program at each tick. The gunner of the helicopter is taken out in ours. MEASURED:

| Jumps | Before | After |
|---|---|---|
| Move at each tick | 4 of 40 end elsewhere (jumps at 29, 32, 35, 38 to the wall) | the same at all ticks of all 40 |
| Place, view to the wall | up to 401 units off, 6.4 for the later jumps | .022 units at most |
| Place, view away | last bits, up to .5 at the end of a flight | last bits, up to .45 at the end of a flight |

- `me_flight_a_jump_in_a_ledge_corner_as_on_the_pc`: three of these jumps. 10 checks are red without the change.
- `vm_native_argument_does_not_become_the_default`: both forms of the code, a native by its name and by its number. Red without it.
- 439 cases of movement, clips and scripts: 384 pass, none red, 52 skipped for data or variables that this run did not have, 3 not
  registered in the program.

## Limits and reuse
- **Open:** during `HangTurnRight` her yaw is up to 25 units (.14 degrees) beside the PC. It was so before this change. The cause is
  not known, and nobody works on it now (25 Dec 2026).
- In the 439 cases a native left the mark behind at 406 different call sites. At one of them, the one above, the code around it gives
  more arguments after it. 47 end an argument list. Most of these belong to `&&`, which has no default, but they were not read one by one.
- The ladders and the fall from a beam still read their clip themselves.
- Host only. Not played on the console.
- For another UE3 game: the same two opcodes, check that its natives clear the mark.
