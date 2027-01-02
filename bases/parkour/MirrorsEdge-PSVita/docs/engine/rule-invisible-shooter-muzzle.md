---
title: An invisible shooter fires from the muzzle of its gun
kind: rule
scope: game
status: host-proven
commits: [563d252e]
files: [src/core/me_parkour.cpp, src/core/world.cpp, src/core/natives_engine.cpp, tests/unit/test_me_glass.cpp]
games: [Mirror's Edge]
---
## Problem
Kismet fires at things with invisible shooters, `SeqAct_TdDummyWeaponFire`. In our engine every one of these shots left
from the origin of the map, wherever its marker stood. They hit nothing that they were aimed at.

## Cause
`TdDummyPawn.GetPawnViewLocation` gives the start of the shot. It returns the place of the gun's muzzle flash, which is
`PrimitiveComponent.LocalToWorld`. We write that matrix for the bodies of pawns only. For a flash it stayed zero.

## Change
`me_place_flash` writes it: the socket `MuzzleFlashSocket` of the gun's third person mesh, the frame in which that mesh was
imported, then the component and the gun. It runs when the flash is attached, because the first shot comes inside that
same action, and after each tick of the shooter, whose script has just put the gun at the marker and turned it.

The mesh comes from the gun. Mirror's Edge has no `AttachedToSkelComponent`, so our table of what hangs on what stays
empty for this game.

## Why it is safe
Only a gun whose `Instigator` is a `TdDummyPawn` gets the matrix. Among the scripts, only `TdDummyPawn` and a policeman's
body that falls dead read the place of a component this way.

## Proof
`me_glass_dummy_gun_fires_from_its_muzzle` starts the eleven shooters of the footbridges before the Plaza. The muzzle is
within a rifle's length of the marker before the first tick, and lies in the direction of the target after it. It fails
without the change. It also failed on a first version that left out the frame of the import: the muzzle was 71 units above the
gun instead of in front of it.

This changes the game as it is played today. Escape_Off-R1_Spt has 29 such shooters and Escape_R1_Spt 35, and most need no
hardware: the gunfire over the roofs and from the helicopter. Flight from start to end, seeds 1 to 4, with and without the
change: all eight plays end. The first difference comes when they fire, at frame 9,844 with seed 2. With that seed one of
these shots hit Faith at frame 8,928 and took 17 of her 100 health. She was not hit so in the other three.

## Limits and reuse
- Nobody has compared the gunfire over the roofs with the PC, where a shot can hit her too.
- The muzzle was computed from the packages, not compared with a recording of the PC.
- The first shot of such a shooter decodes the mesh of its gun. The script asks for a socket of that mesh anyway.
- A muzzle flash that is drawn one day needs this place for every gun, and each tick.
