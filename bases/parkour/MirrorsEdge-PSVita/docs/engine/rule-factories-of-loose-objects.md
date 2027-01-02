---
title: A level can make loose objects, moving meshes and still ones
kind: rule
scope: game
status: host-proven
commits: [e610347c, 67bc4f63]
files: [src/core/me_factories.cpp, src/core/me_factories.h, src/core/kismet.cpp, src/core/natives_engine.cpp, tests/unit/test_me_loose_bodies.cpp]
games: [Mirror's Edge]
---
## Problem
Pieces that a level makes while it plays never came: two counterweights of the lift in chapter 6, three pieces of wreck in the vents of chapter 7, the plate
that falls when it is shot. READ in the packages: 13 of these nodes are in a level and 11 of them can fire (the two of the exploding barrel in
chapter 4 have nothing that starts them); three more are in models that no level plays.

## Cause
`SeqAct_ActorFactory` hands the work to a factory. Ours knew the ones for people and for effects, and said "not implemented" for `ActorFactoryRigidBody`,
`ActorFactoryDynamicSM` and `ActorFactoryStaticMesh`. Two faults were behind it. `SetStaticMesh` of this game takes the mesh alone, ours read a second
value, so every call from the engine itself failed. And the action wrote what it made in the variable `Spawned 1`, which is the rule of
`SeqAct_ActorFactoryEx`: the plain action has `Spawned`, 13 places in 6 levels, lost since 33c798f5.

## Change
READ at 0x00ee1ea0, 0x00ee1d40 and 0x00ee1a00. The factory makes its actor at the place given, sets the mesh, the scale and the collision, then gives the speed and the
spin, in the axes of the actor when the factory asks for it, and wakes the body. The factory of the still mesh makes nothing: its class cannot be made while the
game runs. `SetStaticMesh` reads one value in Mirror's Edge. The plain action writes `Spawned` (READ, 0x00e26e70), the other ones the number
(0x00e26f30, 0x0125b970).

## Why it is safe
It is asked only where the node stopped with an error before, and only in Mirror's Edge. The factories that worked are asked first, as before.

## Proof
MEASURED on the host with the levels of the PC. `me_loose_prop_the_level_drops_weights_and_wreck`: the actions of chapter 6 make 2 weights that are awake; those of
chapter 7 make 3 pieces, and the level takes the 3 away after its 5 seconds. `me_loose_prop_a_broken_plate_falls`: the hanging plate is hidden, the new one
falls 296 units and rests after 72 ticks. `me_loose_prop_a_factory_gives_speed_and_spin`: the speed turned with the place, the spin and the scale.
The case of the levels was red for each fault: 0 made without the factory, 0 awake with the second value of `SetStaticMesh`, 3 left with `Spawned 1`.

## Gain
The objects exist, fall and push.

## Limits and reuse
Drawn since rule-pieces-made-in-play-are-drawn, once the scenes are cooked again.
