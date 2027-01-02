---
title: A pull-up follows her legs, and comes out of the ledge where the PC puts her
kind: rule
scope: game
status: host-proven
commits: [4d80b37e, 86301c7f]
files: [src/core/me_parkour.cpp, src/core/movement.cpp, src/core/animtree.cpp, tests/unit/test_me_walking_collision.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
At C12 of the training she pulls herself up onto a roof while the player looks to the left. In ours she drifted 16 units to the
side. Then she stood still in the air for 18 ticks, and stood on the roof 32 units short of the PC. The triangles of the roof let
her through before, its hull does not.

## Cause
A pull-up runs without collision until a timer of the script turns it on (`TdMove_GrabPullUp.EnableCollision`, .6 to 1.4 s). Three
rules of the PC were missing.

1. `StartMove` sets `bUseLegRotationHack1` on the mesh and turns the legs to the wall. While it is set, the movement of the clip
   goes through `LocalToLegRotatedWorld`, else through `LocalToWorld` (0x00d23846). Ours always took the yaw of her body.
2. The clip is sampled before the mesh follows the turn of the tick, so her path is two ticks behind her body. Ours was one behind.
3. The move is `physFlying` (0x00f00c30). Its `MoveActor` puts a player who begins inside a hull one unit off, along the normal and
   up, and looks for a free place there (0x00c12494, `FindSpot` 0x00c14ea0). `MeParkourInput::move_by_clip` made one sweep of its own
   and gave up.

## Change
- `MeParkourInput::take_root_motion` and the root motion of the pose graph read the matrix of the legs while the flag is set, for her
  as for a policeman.
- Without the flag, a clip that this class samples goes along the yaw that her body had one tick before.
- `me_fly_by` is the flight with the speed of a step of a clip. `move_by_clip` calls it. The sweep of its own
  is gone. Any other clip is read by the flight itself ([entry](rule-a-flying-body-flies-in-every-tick.md)).

## Why it is safe
There is no name of a move in the new rules. The moves that go through `move_by_clip` are the pull-ups, both ends of a ladder, the
corner of a ledge and the fall from a beam. A ladder and a corner keep their own frame of the turn.

## Proof
MEASURED at 30 Hz against recordings of the PC game, place by place.

| Case | Recording | Off now | Off without one rule |
|---|---|---|---|
| Straight at the wall, 41 ticks (C12 of the training) | `g15-walls/c15a` | .0000 | 14.9 without the legs |
| Out of the roof, to the end of the clip | `g15-walls/c15a` | .008 | 30.9 without the flight |
| Over the fence of the roof with the cranes, 28 ticks, she turns and slides along a wall | `e7-fall/fall-p3` | .0000 | 34.5 without the flight, 4.6 with her path one tick behind |

- The PC's own check gives time 0, already inside, for her box at the place where she stood still. Our hull gives the same digits.
- `me_edge_she_lets_go_of_the_railing_and_falls_to_the_roof_as_on_the_pc` (`g15-walls/colD`): she hangs at 7108.2, jump does
  nothing, crouch lets go after 10 ticks, and she lands at 6861.15 on tick 27. It was right before, and had no case.
- Function bench: `flight_blows`, `climb_flight`, `zipline_flight` and `precise_flight` are the same as before.
- Routes: the training plays to its end, C33. It stopped at C15.

## Limits and reuse
- On her feet after the pull-up of C12, the PC does not take the stick for three ticks. Ours does at once, as before. After
  `fall-q2` the PC takes it at once, so the rule is not known.
- The pose graph moves her in a pull up now, along the matrix of her body's last tick
  ([its entry](rule-native-clears-the-empty-argument.md)). `take_root_motion` only samples the ladders and the fall from a beam.
- The time was not measured on the console. A tick without a contact costs one sweep, as before.
