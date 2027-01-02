---
title: Natives that a lower class declares again, the size of an actor, the physical material of a material
kind: rule
scope: engine-in-game-file
status: proposed
commits: [33de17c5, 6726b53a]
files: [tests/unit/test_vm.cpp, tools/pc_function_bench/cases_level.py, src/core/vm.cpp, src/core/me_training.cpp, src/core/natives_engine.h, src/core/natives_engine.cpp]
games: [Mirror's Edge, Alice]
---
## Problem
Four calls of a script in the first chapters ended with "native not implemented". A weapon on the ground stopped its
script when it landed (`DroppedPickup.AddToNavigation`), and an air barge stopped at a thing whose materials name their
own physical material (`MaterialInterface.GetPhysicalMaterial`). `NavigationPoint.GetBoundingCylinder` was missing
although `Actor` has the same function.

The size of an actor was also wrong for a script: the radius of its cylinder, where the PC takes half the diagonal of the box.

## Cause
A class may declare a native of its parent again. The PC binds each one by class and name (0x010fce50), so each has its own
entry, and the entries call the same virtual method. Ours looked only for the function itself.

## Change
- `Vm::native_of`: a native without a registration of its own uses the one of the nearest class above that declares it.
  A registration that a test takes away stays away.
- `GetBoundingCylinder`: the box around the cylinders that collide (0x00b965e0), also for a pawn of a level (0x00f36d80).
  A node of the paths gives its own cylinder first (0x00eaa0e0).
- `GetPhysicalMaterial`: the material's own, or for an instance the first one on the way up to the material (0x00e969e0).
- `AddToNavigation` does nothing. The PC (0x00fa7530) looks for a node that the player reaches within 1200 and writes
  the weapon to it, for bots that pick things up. No script and no other function of the game reads
  `InventoryCache`, `InventoryDist` or `PickupCache` (READ), except `RemoveFromNavigation`.

## Why it is safe
The rule of the lower class applies only where a call failed before.

## Proof
MEASURED on the function bench, each on 4000 inputs, all the bits of the PC: `size_of_a_node`, `size_of_a_pawn`,
`size_of_an_actor`, `physical_material`, `physical_material_circle`. Red with a wrong rule: the radius without the diagonal,
a node without its own cylinder, an instance that does not ask its parent.

The unit case `vm_a_native_declared_again_uses_the_one_of_the_parent` covers the general rule: the nearest class first, a
script body in between, a registration of its own, and one that a test takes away. Red when the search goes on past a script
body.

`AddToNavigation` has no bench case. It does nothing here on purpose.

## Gain
Changes the game, not played yet: a dropped weapon keeps its script, and an air barge at such a thing goes to its end.
The aim help of a dodge jump and the damage of a blast at a distance use the size of an actor.

## Limits and reuse
- `Teleporter.CanTeleport` and `Vehicle.GetTargetLocation` differ from the parent's on the PC (0x00eb0670, 0x010259c0).
  They are not written: no level has a teleporter or a vehicle.
- The PC counts the mesh of a body in its box. Ours counts the cylinders only.
- The PC takes the default material of the engine when the parents turn in a circle.
