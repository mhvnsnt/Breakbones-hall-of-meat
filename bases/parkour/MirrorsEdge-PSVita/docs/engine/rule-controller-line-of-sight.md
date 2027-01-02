---
title: LineOfSightTo looks at the middle, the head and two corners of a body
kind: rule
scope: game
status: host-proven
commits: [cb812570, 54834a73, 0f6a398d, 1390e3f3]
files: [src/core/me_ai.cpp, src/core/me_ai.h, src/core/actor_collision.cpp, src/core/natives_engine.cpp]
games: [Mirror's Edge]
---
## Problem
The pilot of a helicopter saw the player later than on the PC when she was partly hidden.

## Cause
He used the look of a policeman (0x011ebaa0), which tries corners of 0.2 unit and only at very close range. His own is the
common `AController::LineOfSightTo` (0x00fa8a90). The native of the same name fired one ray at the eyes.

## Change
`me_line_of_sight`, for the pilot and for the native: the middle of the body; for the enemy his eyes, for anybody else the top of the body
within 2000 (8000 for a player's controller); then two corners of the body if it is wide enough at that distance.
`actor_bounding_cylinder` is 0x00b965e0: the radius is half the diagonal of the box, not the radius of the cylinder.

## Why it is safe
At most five rays, and only while the player is hidden. The pilot stops looking once he has his enemy. The other user is the list of recent
targets of the player, one per tick.

## Proof
PC function run beside ours, 4000 drawn inputs from his eyes and 4000 from a given place: the same bit for bit. The old rule fires other
rays or gives another answer on 1533 of 2000, of which about half are the enemy he already has, which the old code never asked. No level was played.
Function bench, cases `line_of_sight_pilot`, `line_of_sight_player` and `line_of_sight_thing`: the same answer and the same rays on 4,000 inputs each. They came
with 0f6a398d. Its rule for `CanSeeByPoints` left in 1390e3f3 for the one of me/flash-sight and came back with the merge of both, because its ray
has the flags and the asker of the PC: cases `see_by_points`, `see_past_a_volume_for_walks`, `see_past_a_volume_for_policemen`. The played test is the one of me/flash-sight.

Played: `me_flight_a_flash_does_not_pass_a_wall`. The native without a place read a number that nobody had set, and the ray started at the origin of the
level: a flash behind her back did nothing. The bench calls the rule and not the native, so it could not see this.

## Limits and reuse
The PC also counts the bounds of the third-person mesh in the box of a body; they are not kept here, so the corners lie a little nearer.
`GetBoundingCylinder` of the scripts still answers the plain cylinder.
The native of a policeman goes to his own look, as on the PC.
