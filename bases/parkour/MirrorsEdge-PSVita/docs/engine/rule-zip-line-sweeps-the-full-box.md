---
title: The zip line sweeps the full box of the player
kind: rule
scope: game
status: host-proven
commits: [5af6e434, 8251700f]
files: [src/core/me_parkour.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
At the end of a cable the player hung 8.8 units inside the wall and fell along it from there.

## Cause
`MoveActor` passes the box (R, R, H) of the cylinder to its trace (0x00c123e2, values from 0x00b9384f). A sweep in our
port uses .707 R unless the caller sets `td_move_extent`. `fly_zipline` did not, so a box 21 wide stopped at the wall, and
the next move measured with 30.

The old rule for a start inside a hull hid this: it kept her where she was in the wall. With
[the way out by the nearer side](rule-box-leaves-hull-by-nearer-side.md) decided for the whole hull, she sank further and
could not stand up after the landing.

## Change
`fly_zipline` sets `td_move_extent`. Its place is now taken by `me_fly`, which sweeps the same box.

## Why it is safe
Only the stop at the end of a cable moves. In Flight and Jacknife she stops up to 9 units earlier.

## Proof
`me_sp01_vita_rooftop_zipline` checks the place at the end of the cable: x 7045.86, her box at the face of the wall. This
number comes from the shape of the wall, not from a PC recording. Before: 7037.07.

Since [the whole flight of the PC](rule-flight-of-a-move-against-the-pc.md) she also spends the rest of that tick along the
wall, 3.3 units to the side. The test now holds x 7046.95.

## Limits and reuse
- `me_fly` now has the flag for the climb to a precise place and the fast way down a ladder. It is still missing in the
  sweeps of root motion, of the walk on a beam, of the swing, and of actors that are no pawns. With the flag in all of them, 4 of 18 seeds of
  Flight stop in Chase at (7942, 31827, 2781). Not explained, so they are unchanged.
- For another move that ends inside a wall, look at the width of its sweep first.
