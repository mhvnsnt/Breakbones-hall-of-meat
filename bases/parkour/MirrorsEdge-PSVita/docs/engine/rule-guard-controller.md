---
title: The controller of a policeman stops with him, cuts his corners and remembers his route as on the PC
kind: rule
scope: game
status: host-proven
commits: [35e4e6c2, fb1cb805, dd2f6ead, 405f2b06, ab4c59ab, ab2cc2e1, 5bedf49f, dacd67dc, b30c68b4]
files: [src/core/me_path.cpp, src/core/actor_collision.cpp, src/core/me_ai.cpp, src/core/me_cover.cpp, src/core/me_sp01.cpp, src/core/world.cpp, src/core/me_helicopter_route.cpp, src/core/natives_engine.cpp, tests/unit/test_me_sp01_vita.cpp, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
The functions of `TdAIController` and `TdAIAnimationController` that the PC calls in chapters 0 and 1 had no comparison with
the PC. Read whole and run beside ours, six of them differed.

## Cause
They were written from the scripts and from what was seen, not from the whole functions of the PC.

## Change
| PC | What differed | Now |
|---|---|---|
| TdAIController.Tick 0x011e7b30 | The controller of a dead policeman still ran its state, its timers and its script tick | Without a living pawn it does nothing (`me_bot_ticks`) |
| GetDestination 0x00eae440 with ShouldOffsetCorners 0x011e9f40 | A policeman who patrols at a walk went to the middle of each node | He goes to the side of the node where the next link leaves, by the free width of the link. Not when he runs, nor before a special move. The helicopter had this rule already: both share it |
| SetRouteCache 0x011ef6a0 with 0x011ef480 | A jump ahead was refused during a melee move; a node that asks for a new path after its move did not order it; the radius of a missing link was not cleared | One function, `set_route`, in the order of the PC |
| IsBusyCrouching 0x0120d170 | A pawn without any mesh was not taken for a first person one | Same test. The game has no such pawn |
| execMoveToward 0x00fa7b00 with IsOnPath 0x00fa0c30 and 0x00fa6560 | The link of a leg counted as soon as it existed. With the rule of the corners above, a policeman off his link aimed at its side | The link counts only while he is on it or his anchor holds; the place comes first from the links of the leg before (`take_leg`). The next link is searched in the whole route |
| setMoveTimer 0x00f2ee30 and 0x01232e50 | The time that a move may take was measured to the side of the node, and the order of the products differed | To the goal itself, in the order of the PC |
| CheckRemainingPathLength 0x011e9710 | Absent: the script of the runner policeman (`TdAI_Pursuit.ReportNearMiss`) asks it | Native. `EnoughSpaceForStartMove` uses the same code, now in double as the x87 code |
| CoverGroup and TdCoverGroup: EnableGroup, DisableGroup, ToggleGroup, Contains (0x0122db30, 0x0122dbe0, 0x0122dc90, 0x0122e400) | Absent. Five groups in the game: one in SP03, two in SP04, two in SP05 | Natives |
| TdMove_BotStop.PrePerformPhysics 0x011fdfd0 | Before the clip of his stop, a policeman went on along the way his body faces | He goes on along the way he moves (`VelocityDir`, 0x4cc) |
| moveToward 0x01238760 with 0x01232730 and 0x01234d10 | While a policeman stepped aside, he never passed a node of his route: he came back for it | He passes and drops nodes while he steps aside too |
| execPollMoveToward 0x00fa8370 | He stepped aside until he stood on the place at the side | He also stops when his speed leads away from that place, and has finished when he is at the node itself |
| The end of the same function, 0x00fa877e | Over a place he cannot reach, his time ran at the normal speed | It runs out faster by `AvgPhysicsTime` a tick. Too high above it with something else in between, he gives up |
| MoveActor 0x00c12050 with IsBlockedBy 0x00b91db0 | Two policemen who blocked each other got `Touch` as well as the bump | `Touch` only for a body that does not block him |

`me_hears_noise` holds the rule of 0x011e86c0 and 0x00fa67e0 out of `MakeNoise`, so that the bench can run it; its products
are in the order of the PC. This changes the game.

## Why it is safe
A dead policeman's body still ticks: only his controller stops, and every class of `TdAIController` has this same tick on
the PC. The other changes only act where the PC acts.

## Proof
`tools/pc_function_bench`, `controller_cases.py`: each function and ours get the same bits, 1,500 to 23,000 inputs per
function, every answer the same. One field aside: in 3 of 1,500 searches of an anchor (0x011e7f00) ours also notes
`LastAnchoredPawnTime` on a node; nothing in ours reads it.

Against recordings of the PC game:
- First policeman of the Plaza, ten recordings of ten seeds: he passes (5601.63, 63364.90) and stops at (5884.91, 63360.66).
  Ours passes the same place and stops at (5884.90, 63360.67). `me_flight_plaza_policemen_start_and_stop_as_on_the_pc` had
  its stop from another game, 1.1 units aside: it now has the one of the ten recordings.
- The three policemen of the lift against three recordings of the PC, at the times of its ticks
  (`tests/unit/lift_tracks.h`): `2026-12-22_230157_Chase_SolarPanels`, `2026-12-22_230317_Chase_SolarPanels` and
  `2026-12-22_202832_Start`. The time of `TestAdvanceMovement` is a throw of dice (0.1 to 0.2 s): the test takes the throws
  of each recording. Largest distance, in units, for the first, second and third policeman:

| Recording | Until | First | Second | Third |
|---|---|---|---|---|
| 230157 | 6.3 s | 0.7 | 1.0 | 2.7 |
| 230317 | 4.6 s | 0.6 | 3.3 | 3.4 |
| 230317 | 6.3 s | 0.6 | 2.5 | 38.5 |
| 202832 | 3.6 s | 0.4 | 2.8 | 2.5 |
| 202832 | 8.4 s | 6.3 | 18.8 | 12.8 |

  Tests `me_flight_lift_policemen_run_as_on_the_pc_first_play`, `_second_play` and `_third_play`. The old limits were 400
  and 450 units.

## Limits and reuse
Not played yet. The clear ways and the links under his feet are answered in the case of the route. No script sets
`bUsingPathLanes`, so the lanes of GetDestination are not written.
A link with `bCheckForObstructions` asks 0x00fa1fd0 on the PC: not written, and not counted in the maps.
The third policeman of the lift walked until 3.4 s on the PC and only 1.5 s in ours. The rule of the walk was right
(`IsAIBlockingPath`, 0x011ea650): the way he stopped, the touches, the missing `NotifyBump` and the nodes that he did not
drop put him in another place.
Not explained: in 230317 the third one leaves his last place about two ticks later than on the PC (38 units); in 202832 the
first one ends his start one tick earlier, and slows to 470 units/s for 0.15 s only on the PC.
Not written in execPollMoveToward: a goal in water (0x00fa891d), ladders and swimming.
