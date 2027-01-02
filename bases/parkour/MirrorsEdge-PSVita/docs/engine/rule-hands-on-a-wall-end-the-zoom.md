---
title: Hands on a wall end the zoom
kind: rule
scope: game
status: host-proven
commits: [8af89f88]
files: [src/core/me_player.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
She looks through the sight of a rifle and walks up to a wall. Her hands go to the wall, and the picture stayed zoomed.

## Cause
`ATdPlayerPawn::UpdateAgainstWall` (0x012bd860) ends with a call that ours lacked. When a hand has found a wall, `MyWeapon`
has `bCanZoom` and the controller is a `TdPlayerController`, the PC calls the script event `UnZoom` (0x012b2860), each tick.

## Change
`update_wall` does the same. The script starts the way back only while the weapon is zoomed, and else writes the normal
angle of view.

## Why it is safe
Only a weapon with `bCanZoom` gets there. Without a wall nothing changes.

## Proof
`me_flight_hands_pass_a_volume_and_find_the_wall` has four places of a run of the PC at a wall. With a weapon that zooms the
wanted angle goes back at the one place where the hands find the wall. It stays at the other three, and at all four with a
weapon that has no zoom. The case is red without the call and without the test of `bCanZoom`.

## Limits and reuse
READ in the PC program, not recorded there with a rifle in her hands.
