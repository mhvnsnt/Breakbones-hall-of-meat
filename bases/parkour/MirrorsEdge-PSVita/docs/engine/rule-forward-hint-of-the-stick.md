---
title: A stick up to 30 degrees off is still "forward" for her moves, as on the PC, with forward_hint.flag
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [1a9cd1d3, f288226f, 47d18138]
files: [src/core/me_parkour.cpp, src/core/me_parkour.h, src/core/me_world.h, src/vita/me_main.cpp, tools/me_auto_player.cpp, tests/unit/test_me_sp01_vita.cpp, tests/unit/test_me_parkour.cpp]
games: [Mirror's Edge]
---
## Problem
On the Edge, before Rooftop_Action, she jumps at a wall. The PC goes over it, ours hung on it and pulled herself up, 35 ticks later. The
stick was 21 degrees off forward.

## Cause
`TdPlayerController.SetInputHint`, a script of the game, says which way the stick is held. Forward is above .8, but a side above .3 wins.
The PC cuts 30 % off each axis before that, so a side of .3 is a raw .51. Our round dead zone of 15 % leaves it at .3
([the dead zone](rule-vita-stick-dead-zone.md), a choice of the owner).

| Stick pushed to its edge | PC | Ours |
|---|---|---|
| "forward" up to (COMPUTED) | 30.7 degrees off | 17.5 degrees off |

Between the two, ours said "side". The functions behind the vault are right: both find the same ledge.

## Change
`forward_hint.flag` in the data folder of the console, `ME_FORWARD_HINT=1` for the automatic player. **Without the file nothing changes**: the
script of the game runs as before.

With it, `TdPlayerInput.PreProcessInput` runs in `input_with_forward_hint`. It asks `SetInputHint` as before. When the answer is neither
forward nor back, it asks again with the axes of the PC, and takes that answer only if it is forward or back. The axes and the "stick was
let go" of the controller get their values back. So a half push to the side and the dodge jumps stay as they are.

The automatic player ignores the switch with `ME_ROUTE_PC_STICK`: that stick has the cut of the PC already.

The file is empty, or holds the word `keep_ours` (`ME_FORWARD_HINT=keep_ours`). With the word, the answer of the port stays where the cut
of the PC takes something away:
- A slide, short or long, steers as before. The active move is asked: `TdMove_Slide`, `TdMove_RumpSlide`.
- The run along a wall still looks beside her first in the 30 units after a jump. `side_hint` holds the side that became "forward" in this
  tick, and `FindWallForward` looks there before it looks ahead, as the script does with a side.

Vault, wall climb, the reach up, steps, ladders and ledges get the cut of the PC.

## Why it is safe
Without the file the script of the game runs as before. With it, the walk, the turn and the look keep their values: the axes are put back.

**With the flag it changes the game, not played yet.** Only with the stick 18 to 30 degrees off forward or back. READ in the scripts and in our code:

| Who asks | What she does there now |
|---|---|
| `TdMove_SpeedVault.CanDoMove`, speed vault and vault (8, 9) | goes over the wall |
| `me_parkour` can_wall_climb (6) | runs up the wall |
| `TdMove_GrabTransfer`, grab_transfer (31) | reaches the ledge above, no longer the one beside her |
| `TdMove_AutoStepUp.CanDoMove` | steps up |
| `TdMove_IntoClimb.CanDoMove`, `TdMove_Climb` | takes the ladder, leaves its top, goes down fast |
| `PlayerGrabbing.ProcessMove` | pulls herself up, or lets go |
| `TdMove_Landing.LandNormal`, `TdMove_LayOnGround` | the landing and the getting up for "forward" and "back" |
| slide, uncontrolled slide (38) | **steers only from 30.7 degrees off, today from 17.5** |
| swing, barge, the edge check of the walk | "forward" or "back" in place of "side" |

With the empty file two things of today get harder, as they are on the PC:
- The long slide down the glass in the chase needs the stick further to the side. The automatic player, whose stick was tuned to our rule, slides
  too straight there and falls to her death, 3 of 3 times. With the stick of the PC (`ME_ROUTE_PC_STICK`) it does the same, 3 of 3.
  With `keep_ours` it passes, 3 of 3.
- The run along a wall asks for a side in the first 30 units after a jump (`TdMove_WallRun.CanDoMove`): with a side it looks for a wall beside
  her, else ahead. A stick 18 to 30 degrees off now looks ahead, and can miss a wall that is beside her. `keep_ours`
  finds it.

The dodge jump wants .96 to the side and the dodges off a wall .8. No answer changes there.

## Proof
- `me_flight_forward_hint_as_on_the_pc`, every place of the stick, with and without the wait for the stick to be let go: 131,072 places. The PC
  says forward or back in 4,680. Ours missed 1,906 of them, with the flag 0. The flag changes these 1,906 and no other, and the four axes in none.
- `me_flight_forward_hint_climbs_and_reaches_up`, "PC" is the same game with the cut of the PC:

| Stick off, either side | Ours | With the flag | PC |
|---|---|---|---|
| 0, 14 degrees | climbs, reaches up | climbs, reaches up | climbs, reaches up |
| 20, 28 degrees | no climb, goes to the ledge beside | climbs, reaches up | climbs, reaches up |
| 35 degrees | no climb, goes to the ledge beside | the same | the same |

- The wall before Rooftop_Action, 12 tries with the seeds 1-9 and 21-23, flag on: over it in 12 of 12, on her feet at tick 224 after her first
  step. Without it 259. The PC 211, by another line, because the walk keeps our dead zone.
- `me_parkour_sp00_forward_hint_and_a_wall_beside_her`, the first units after a jump, a wall on her left within 50 units, the stick 0 to 45
  degrees to that side: of 1,932 questions 1,178 give a wall run with our hint and 983 with the one of the PC. All 195 that are lost lie
  where the two hints differ, most when she faces along the wall (65 of 140). None is won.
  With `keep_ours` 1,178 again, the same answer in each of the 1,932, while her hint stays "forward" for the other moves.
- `keep_ours`: the glass slide of the chase 3 of 3. The wall before Rooftop_Action 12 of 12, each tick the same as with the empty file.
- The search for a wall moved out of its native for `keep_ours`. Switch off, against a587587a: the whole Flight to its end, 16,452 ticks,
  and the Edge, 10,385 ticks, are the same in what is drawn and in her pose in every tick, and in the whole world in every 60th. The tests of
  the wall run in the training and on the lift pass.
- The first commit, switch off, against the build before it (94764af3): the whole Flight, 14,333 ticks, and the Edge, 10,268 ticks. What is drawn and her pose are
  the same in every tick, the whole world in every 60th. The Flight stops in both at line 259 of the route, where the dodge jump of
  that base takes a jump that was a plain one. It does not come from this change.
- Switch on: the Edge reaches the last line of its route. The Flight in 11 sections from its checkpoints, each with the switch on and off: 6 pass in both. Three stop
  in both at the same place (lines 77 and 259, and the lift to Avenue). Two pass only with it off: the slide (line 142), and
  line 185, where the vault (9) now takes an edge that the route wants her to stop on. The stick of the PC misses both too, 3 of 3.
- The tests of the stick, the ladders, the ledges and the kick pass with the switch off. The whole suite has not run.

## Limits and reuse
No recording of the PC with a stick in this range at a wall: the PC side is its script with its own axes.
A comparison with a PC recording still needs `ME_ROUTE_PC_STICK=1`.
