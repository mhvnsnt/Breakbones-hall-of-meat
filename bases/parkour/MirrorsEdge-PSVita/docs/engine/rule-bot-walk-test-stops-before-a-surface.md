---
title: The walk test of a policeman stops a little before a surface
kind: rule
scope: game
status: host-proven
commits: [04d106de, 4b29275b]
files: [src/core/me_navigation.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
The first policeman of the Plaza began to run one tick late once boxes met whole hulls. His test of the way said no at the
top of the stairs.

## Cause
`ATdBotPawn::vf_3AC` (0x01232d60) asks `SingleLineCheck` (0x00c14910), and a component gives its time a little before the
contact. Our test went on from the exact contact. On the slope of the stairs that put the box .00002 inside the hull under his
feet, and the next step met it at time 0.

## Change
`probe_step` asks for the time of the component and for the simple shapes, like the other checks of the PC functions.
It has no switch of its own. With the old checks (`ME_HULL_TRIANGLES=1`, a switch that is gone) the answer was the same.

## Why it is safe
Only the test of a policeman's way uses it. The body of nobody moves there.

## Proof
`me_flight_plaza_policemen_start_and_stop_as_on_the_pc`: MEASURED, start at tick 12 and at 4884.82 as on the PC, 13 and
4886.48 before.
`me_sp01_vita_rooftop_escape_sp00` had the same fault in the test itself: it began its moves at exact contacts. MEASURED with
the move of the game: 0 of 3327 contacts of the roof hold her, 65 of 2742 with exact contacts.

## Limits and reuse
The second policeman of the same squad reaches the end of the stairs 7 ticks later than on the PC. He passes beside the third
one along the tangent of his cylinder, and .04 of a unit decides whether they touch again. The way of the PC was not recorded
tick by tick there.
