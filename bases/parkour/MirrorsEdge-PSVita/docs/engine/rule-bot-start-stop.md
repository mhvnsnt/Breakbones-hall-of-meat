---
title: A policeman is carried by a clip when he starts and stops, and turns before his node
kind: rule
scope: game
status: host-proven
commits: [4980f123, d257cce5, 334c604d, c1d14521, 7b4dfda1]
files: [src/core/me_path.cpp, src/core/me_bot_motion.h, src/core/me_navigation.h, src/core/me_parkour.cpp, src/core/me_sp01.cpp, src/core/animtree.cpp, src/core/animtree.h, src/core/world.cpp, tests/unit/test_me_sp01_vita.cpp, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
Policemen went round in circles, or turned on the spot, before the lift `Elev_R1-St1` (end of E6) and in the Plaza. On
the PC they run at the player or back to the door he came by, and none circles.

## Cause
Five rules of the PC were missing. The first two make the circles.

1. **Nodes.** Ours had to touch every node of its route. A policeman who ran past one turned round it, at a radius set
   by his speed and his turn rate. The PC takes the next node before this one is reached.
2. **Heading.** `TdBotPawn.TdSetRotation` turned the body only. He then ran along his old direction.
3. **Start.** From rest, ours had its full speed at once and turned while running. The PC plays a start.
4. **Stop.** Ours ran onto its goal and stood. The PC starts a stop ahead of it.
5. **Order.** Ours moved the meshes after all the actors. The PC ticks the meshes of a policeman right after him.

## Change
- `pass_node` (0x012347c0, 0x01234d10, 0x011ee920): a running policeman takes the next node when what is left of the leg
  is under his look-ahead, max(100, `MaxLookAhead` * speed / run speed). He does not skip the last point of an order, nor
  a node that is not skippable. `path_aim` (0x012349e0) steers to the same distance ahead.
- `start_moving` (0x01237600): move 42 for a walk, 43 for a run, 45 to turn on the spot when there is no room.
  `EnoughSpaceForStartMove` measures the route (0x011e9710), with the constants of the PC as they are.
  A policeman in a crouch does not play the start of a walk: the PC asks the state of his animation (0x01232f80), and
  `bIsCrouched`, which ours read, is the flag of the player. The point he looks at for move 45 is one unit away, on his way.
- On the last leg he runs up to the node before a sharp turn, marked with `bRunPastNode` even when he has no `MoveTarget` (0x012348d3).
- `stop_moving` (0x01237ba0): move 41 one stopping distance ahead of the last point.
- `me_tick_bot_gait` (0x0120b3b0, 0x011fdfd0): the turn of the body and of the legs during these moves.
- `TdSetRotation` (0x01232ee0): the direction of movement follows, the turn in progress stops.
- A policeman's meshes tick after him and before his controller. He uses the root motion of the tick before (0x00d23e73,
  0x00efc460). With `bUseLegRotationHack1` it follows the matrix of the legs.
- A policeman nobody has drawn for a second keeps the root motion mode of his last clip (0x00d24d64, `PreviousRMM`), so
  the next clip holds him for one tick: off screen, a stop is 17 units shorter.

## Why it is safe
- Every rule and constant comes from the code of the PC. Nothing was tuned.
- Only `TdBotPawn` is concerned. The player, the training partner and other games keep their order.
- Work per tick is the same: the same meshes, at another moment of the tick.

## Proof
- `me_flight_plaza_policemen_start_and_stop_as_on_the_pc`: first squad of the Plaza against the PC recording. Starts at
  ticks 12, 40 and 68; end of the start at ticks 43, 71 and 99 within 0.1 unit, at (5018.56, 63348.56),
  (4575.59, 63539.30) and (5005.71, 63581.98). Without the change no start is ever played: 23 checks fail.
  The first stop ends within 1 unit of the PC along his way, 17 units too far without the rule of the undrawn body.
- `me_flight_lift_policemen_run_as_on_the_pc_first_play` and the two next ones: the three policemen of the lift against
  three recordings, tick by tick. Limits and numbers in rule-guard-controller.md.
- Bench, 4,000 inputs each. `start_moving`: 354 differ before, then none by more than 0.00013 unit. `next_node_first`: 2 before,
  none after. `next_node` and `stop_moving`: none. The bench marks no input of `start_moving` as inside the range of the
  game, so it does not say how often the difference is met in play.
- `me_sp01_bot_heading_follows_a_set_rotation`: 11 checks fail without the change.
- Circles, by one program on the rows of the PC and ours: at least 330 degrees without going anywhere, a return trip, or
  a spin, in windows of 5 and 10 s. Policemen concerned per 100 s of life:

| | PC | Before | After |
|---|---|---|---|
| Lift, straight at them | 0.00 (4 runs) | 0.86 | 0.39 |
| Lift, by the right | 0.00 (human player) | 0.98 | 0.30 |
| Plaza, player who does not move | 0.07 to 0.09 | 1.31 | 0.33 |

  Two recorded games of a human, from the lift to the end of the Plaza: 56 policemen, 1,338 s, no walking policeman
  circles.
- The heading alone (4980f123) does not remove the circles: 1.56 at the lift.

## Limits and reuse
- What remains after these commits is short, 5 to 6 s. [The start of a route](rule-policeman-route-start.md) removes most
  of it.
- The second policeman of the Plaza stopped 14 ticks late, because he could not [pass beside the third one](rule-policeman-sidestep.md).
  He now stops at the tick and the place of the PC ([the place of the body](rule-body-keeps-its-place-for-a-tick.md)).
- Move 44 (turn while running), the start of a crouched policeman and the heading of a focus are not done.
- For another game: a character that must reach the exact point of a node turns round it as soon as
  speed / turn rate is larger than the reach.
