---
title: A wall jump checks headroom on the free side of the wall
kind: rule
scope: game
status: host-proven
commits: [e155b987]
files: [src/core/me_parkour.cpp, tests/unit/test_me_phase1_parity.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
A jump off a wall run can lose all upward speed beside a thin wall in Flight.
The case that exposed it was `Escape_St1.StaticMeshActor_29`. At a second
wall in Chase, a jump lost more than half of its vertical speed.

## Cause
The upward box sweep can start inside the wall. A hit on the back face
points the normal into the wall. The centre probe then looks for the wall
on the free side and the overlap consumes the clearance above the pawn.

At the second wall the first hit came 19.38% into the sweep. The centre
ray found `Escape_R1.StaticMeshActor_362`, but the box hit the detailed
triangles of trim on `StaticMeshActor_64` above it. Changing the wall
normal alone cannot remove that hit.

## Change
For an immediate side hit, trace from the centre against the normal for
twice the horizontal extent. If that ray misses, reverse the normal.
Use the confirmed wall distance to move the clearance sweep sideways.

For a jump off the wall (state 12), use the same local box query as
FindWall for both upward sweeps. The PC call at 0x011f9787 goes to
0x011f3f40. It sets the world collision flag, adds 0x400 to the trace
flags and uses the component collision policy. The trim has no blocking
body for this query.

## Why it is safe
Only a vertical sweep upwards in movement states 4, 5 or 12 takes this path.
The centre trace still has to find a wall before the sweep can move.
The second box sweep retains the original extent and checks for a ceiling.

## Proof
Case 2b of `me_parkour_phase1a_natives_and_crouch_parity` supplies the
initial overlap and a missed probe, then puts the opposite wall 30 units
away. The final sweep has clear headroom and returns unblocked.

`me_flight_jump_clears_the_wall_trim` runs onto the wall and supplies
the position and velocity from recording 2026-12-22_202832_Start at tick
15242. It presses jump with the recorded time step. On tick 15243 the
PC reached (7484.731, 34624.074, 3528.907) with vertical speed 621.063.
The host reached z 3523.067 at 259.013 before the change. Both checks
failed. The corrected sweep matches all three coordinates and speed.

## Limits and reuse
This is a correction to the game's movement query. General collision
queries retain their existing handling of rays that start inside solids.
