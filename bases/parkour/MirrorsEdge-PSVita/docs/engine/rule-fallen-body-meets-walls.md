---
title: The body of a fallen policeman stops at walls and railings
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [af381ac4, 1c48d720]
files: [src/core/me_ragdoll.cpp, src/core/me_ragdoll.h, src/core/me_trace.h, src/vita/me_main.cpp, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
A policeman who was shot beside a wall fell into it. At the edge of a roof he went through the parapet or the railing.

## Cause
Each of the 16 parts of the body asked for the floor below it and for nothing else. On the PC every part has its shapes
from the PhysicsAsset, and PhysX makes contacts with all that stands around them.

## Change
- One box sweep for a part, at most once a tick. A cube that lies inside the part goes the way of the next tenth of a
  second, and as far beyond as the shapes of the part reach. What it meets stays a plane until the part leaves that way by
  the size of the cube. A part that lies still asks nothing, a body asleep asks nothing.
- The first sweep starts on the axis of the pawn, because a pose of a clip can hold a hand behind the wall.
- The plane acts as a contact with the friction and the bounce of the part. It is known only near the point that was met, so
  an arm can lie across a railing. A part bounces once, not in each step.
- A bar between two parts that belong together pulls their joint open. After .2 s one of them passes the bar.
- After two seconds on its support the body slows down more and more, so it always comes to rest.

`ragdoll_open.flag` in the data folder of the console gives the old fall back, without the sweeps and without the slow-down.
`boot.log` prints `ME ragdoll_open=1`. On the host it is `ME_RAGDOLL_OPEN=1`.

The solver is ours and not PhysX. The same place of rest as on the PC is not the aim.

## Why it is safe
The floor ray, the joints and the push of a bullet are as before. The sweep uses the world groups of the floor ray (0x86), so
other pawns and moving objects do not hold a body. Without a wall the open roof case gives the same falls as before.

## Proof
Unit cases with the retail policeman and his PhysicsAsset, seven speeds from 100 to 700 units a second, at 30 and 60 Hz:

| Case | Checks |
| --- | --- |
| `me_sp01_bot_dead_body_stops_at_a_wall`, `..._stops_at_a_parapet`, `..._does_not_pass_a_railing` | no part crosses the obstacle, the body sleeps within 6 s and then asks nothing, joints stay together |
| `me_sp01_bot_dead_body_on_an_open_roof` | the same without an obstacle |
| `me_sp01_bot_dead_body_holds_together_at_the_bars_of_a_catwalk` | the joints only, see the limits |

The railing is the plate of `S_H112_Rail_L2u`, 10 units thick and 96 high. READ in the packages: most railing meshes have one such
plate as their simple collision. With the sweep taken out, wall, parapet and railing are RED (22, 21 and 17 checks), and the open
roof gives the same falls to the last digit. `ME_RAGDOLL_OPEN=1` gives the same three REDs with the same counts.

The first face of each obstacle stands 65 units from the policeman (45 at first). His pose before the fall depends on where Faith is
when he appears, because he turns to her at once. On g5 she still stood at the start of the chapter and he fell in the pose of a run.
Now the film of the opening carries her along, so he turns, finds no floor (the case loads no level) and plays `HitMeleeOverEdge`, as
`TdBotPawn.Falling` asks. That clip holds the left hand 53 units in front of him, inside the old wall. MEASURED: with Faith held at her
old place, g15 gives the pose of g5 to a tenth of a unit. A part that starts inside an obstacle now fails the case with its own text.
With the new places `ME_RAGDOLL_OPEN=1` gives 20, 27 and 24 red checks. At 100 and 200 units a second he comes to rest before the
obstacle. No recording of the PC shows this clip, so its pose is not compared with the PC.

Two bodies of the PC, one each at a wall and at a parapet of the Edge (`reports/ragdoll-pc`). Ours, dropped from the same pawn places
with the same speeds but from another pose, end 41 and 49 units away from the hips of the PC. At the wall theirs sits with the head on
the bricks after 4.3 s, ours lies flat beside it after 2.1 s. At the parapet both lie with the head on it, after 2.2 and 2.3 s.
Nothing was tuned on them.

While it was written, 42 falls were made for each obstacle, from 100 to 700 units a second in steps of 30. Wall and parapet: no part
passed, all slept. Railing: all slept, in one fall an elbow sat 2 units inside the plate for one tick. The case allows a bone 3 units
in the plate of the railing, 2 in a wall or a parapet.

## Gain
MEASURED on the host in the Edge, two bodies that fall at the same time towards 16 walls, instructions of the thread:

| | Before | Now |
| --- | --- | --- |
| Mean of a tick with awake bodies | 1.09 M | 1.31 M |
| Dearest tick | 1.96 M | 3.37 M |
| Dearest tick, wall within 1000 units | 1.90 M | 2.47 M |

COMPUTED for the console at 444 MHz and .7 instructions a clock (a GUESS): .7 ms more on average for two bodies, 4.5 ms more in
the dearest tick. Not measured on the Vita.

The dearest tick is one of the first six: all 16 parts of a body ask at once, and the first questions build the trace windows. At most
eight questions a tick was tried. It gave 2.91 M instead of 3.37 M, other falls, and one body that never slept, so it was left out.

## Limits and reuse
- Thin bars are open. At the two bars of a catwalk (`S_Catwalksystem_05_Railing*`, 8 by 4 and 2 by 8 units) an arm or a leg passes in 36
  of 42 falls, and in 14 some part of the body comes to lie on the other side. The cube of a part goes between the bars and its
  shapes do not. Before this change every body went through.
- A joint can open by up to 15 units for less than .2 s when a fast body hits the top of a parapet or a railing.
- The parts still do not meet each other, other pawns, or movers.
