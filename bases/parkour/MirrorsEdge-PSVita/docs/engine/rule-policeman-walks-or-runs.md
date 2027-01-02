---
title: A policeman walks or runs by his own rule, not by the speeds of the player
kind: rule
scope: game
status: host-proven
commits: [358f68c3]
files: [src/core/me_sp01.cpp, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
At the first lift the policeman in front fired a second burst 50 ticks after the first, in 7 games of 10. On the PC he
never does, in 10 games.

## Cause
`TdBotPawn.UpdateWalkingState` was sent to the rule of `TdPawn` (0x012b1660), which compares the speed with the walk and
the run of the player. The PC has another rule for the policemen (0x01236450).

At 120 units a second, just before he stops, a policeman who has to run was "walking" here. He stopped with the clip of a
walk, 0.7 s, where the PC plays the clip of a run. So he stood 20 ticks too early, and a policeman who stands may fire.

The two natives looked the same in the executable because the wrapper is the same for both: it calls a virtual function,
and the class of the policemen replaces that function.

## Change
The rule of the PC, in `td_bot_update_walking_state`:

| `OverrideWalkingState` | Speed | `bIsAccelerating` | State |
|---|---|---|---|
| set | any | any | the override |
| none | up to 0.1 | any | stands (0) |
| none | above | no | walks (2) with `bIsWalking`, runs (4) without |
| none | above | yes | walks (2) up to `AnimationWalkSpeed` + 100, runs (4) above |

## Why it is safe
- Only `TdBotPawn` has this native. The player keeps the rule of `TdPawn`.
- The order to walk (`bIsWalking`) comes from the scripts of the game, as before.
- A few reads for each policeman, instead of the longer rule of the player: no cost.

## Proof
Ten seeds at the lift and seven in the Office, same places, same pad, normal difficulty, one program for both sides.

| First life | | Second burst | First hit | Dead | Hits |
|---|---|---|---|---|---|
| Lift | PC, 10 runs | 0 of 10 | +98 to +123 | +129 to +249 | 38 of 127 |
| | before | 7 of 10 | +53 to +119 | +140 to +237 | 40 of 113 |
| | after | 0 of 10 | +115 to +121 | +170 to +249 | 42 of 92 |
| Office | PC, 7 runs | | +423 to +466 | +476 to +521 | 53 of 384 |
| | before | | +381 to +449 | +486 to +550 | 55 of 359 |
| | after | | +424 to +440 | +472 to +520 | 54 of 329 |

Ticks at 30 Hz from the first round. The runs "before" and "after" are on two neighbouring versions; the second burst was
counted on the direct parent too, 7 of 10.

- The first policeman of the lift, tick by tick: same moves as the PC and at most 8 units away up to +90, in 4 of 5 seeds
  compared. In seed 100 his second burst starts one tick before the PC's, at +117. Before, he left the PC at +28.
- `me_sp01_bot_walks_or_runs_by_his_order` checks the table above. It fails without the change.

## Limits and reuse
- `bIsAccelerating` is never set here: the speed a policeman is given before a jump (0x01233c10) is not in the engine.
  On the PC only the pursuit cops get it, in chapters 6 to 8.
- The second policeman of the lift still differs. On the PC he fires a burst that misses at +96 in 6 games of 10. His
  orders come from the script of the level, which is one to four ticks late here: he is not told to walk again in time.
  With the branch that runs a chain of script actions in one tick, he fires at +96 too, in 6 games of 10.
- A native whose wrapper calls a virtual function is not the same for two classes. Look for a class that replaces the
  function before one is sent to the other.
