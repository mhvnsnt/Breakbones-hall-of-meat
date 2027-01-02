---
title: A spawner whose factory is a pickup lays a weapon down
kind: rule
scope: game
status: host-proven
commits: [29b0a313, 0ca27d4e]
files: [src/core/kismet.cpp, tests/unit/test_me_sp01_kismet_ai.cpp, tools/reference_stores.txt]
games: [Mirror's Edge]
---
## Problem
Two spawners of the campaign make a weapon on the ground, not a man: the Barrett M95 in `Convoy_Chase_Spt` and a Colt
1911 in `Cranes_Off_Spt`. Ours had no `TdActorFactoryPickup`, so no weapon lay there.

## Cause
`factory_create_actor` knew the factories of men, of the helicopter and of emitters. For any other it wrote one line in
the log and made nothing.

## Change
As the PC does, 011bd460:

1. It makes the weapon of `InventoryClass` at the spawn point.
2. It makes the pickup of the weapon's `DroppedPickupClass`, or of `NewActorClass` when the weapon has none. Without a
   pickup it takes the weapon away again.
3. The pickup gets the weapon, its class and the mesh `DroppedPickupMesh`.
4. It lies there for ever with `bLiveForever`, else for `LifeSpanInSeconds`.
5. If the action is a `SeqAct_TdActorFactory`, the ammunition comes from its three numbers, by difficulty.

The class of the weapon can come with a level (`Convoy_Chase_Spt` has the Barrett). When that level leaves, its classes and
what their defaults need stay in memory, so a weapon on the ground stays whole. The store of the class in the pickup is
reported to the [list of holders](perf-departure-holders.md) like every other store of a reference.

The spawning of men in stages, a choice of the console, leaves such a spawner alone: there is no pawn to build.
This changes the game and nobody has played it yet.

## Why it is safe
Only a factory of this class takes the new way. There is no name of a map in the rule.

## Proof
`me_flight_spawner_lays_a_weapon_down` gives such a factory to a spawner of the escape and checks the weapon, the class,
the mesh, the time and the 3 rounds. It is red without the change.

`me_flight_level_leaves_while_its_weapon_lies_there` lays down the FNSCARL whose class came with `Escape_R1_Spt`, then that
level leaves. The pickup keeps its class, weapon and mesh, and the check behind the list of holders finds nothing. This case
is green without the report too, because the class does not leave. The check that is red without it is
`tools/reference_stores.py`.

## Limits and reuse
It costs two actors, once for each such spawner.

The PC function is read, not run on the bench, because it makes actors. The two levels were not run. Nobody has compared
the place where the weapon lies with the PC.

While its level is away, such a class cannot be found by its path. The PC side of that is not looked at.
