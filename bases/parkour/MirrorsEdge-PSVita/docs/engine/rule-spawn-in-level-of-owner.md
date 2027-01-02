---
title: A spawned actor belongs to the level of its owner and leaves without a script call
kind: rule
scope: engine
status: host-proven
commits: [0b0a42ff]
files: [src/core/world.cpp, src/core/vm.h]
games: [Mirror's Edge]
---
## Problem
Memory grew with each death and each Continue, until the console refused an allocation in normal play. Each pass through
the checkpoints of Flight left 177 more live actors: emitters, emitter pools, decal managers, timers of volumes, teams.

## Cause
Script makes these actors for an actor of a script level and gives it as `Owner`. `World::spawn` put every new actor in
the persistent level. The script level left and came back, its actors made new ones, and the old ones stayed for ever.

## Change
A spawned actor gets the `Outer` of its owner. Without an owner it goes to the persistent level, as before. When that
level leaves, the actor leaves with it, and `World::remove_level` calls no script for it.

## Why it is safe
Both are the rules of the original. The references to the actor become None, by the same code as for the actors placed
in the level. While the level of its owner is loaded nothing changes.

## Proof
PC, the level of a new actor. `UWorld::SpawnActor` 0x00c156a0 reads the owner at 0x00c15794: with one it takes
`Owner->Outer` (offset 0x28), else `CurrentLevel` of the world (offset 0x54). The result is the outer given to the
construction at 0x00c0f260.

PC, no script when a level leaves:
- The name `Destroyed` (0x01ff8d00) is read in two places: a function that nothing calls or points to (0x00c0f5e0), and
  `UWorld::DestroyActor` (0x00c14120, read at 0x00c14273).
- `RemoveFromWorld` (0x00b85110) ends the physics of each actor (virtual, offset 0x23c), takes the controllers of the
  level off their list and calls one event, `ServerUpdateLevelVisibility`. No direct call below it, and no function in
  the two actor slots that it uses, gets to `DestroyActor`. The same is true for the collection (0x011317a0). One way
  was missed at first: the virtual 0x14c of each sequence of the level. It destroys what some actions made, and never an
  actor placed in the level. See [the actions of a leaving level](rule-actions-clean-up-their-level.md).
- `LostChild`, `Detach` and `BaseChange` are read in 0x00b8f630, 0x00b8f460, 0x00b8f4b0 and 0x00b94230. The removal and
  the collection do not get there either.
This was read in the code, not traced in a running game.

Host: `me_flight_spawned_actors_leave_with_their_level`, with an owner in a script level, an owner that was spawned, and
no owner. It also has a controller whose `Destroyed` would end another actor. It fails without each half of the change.
The Flight route from start to Plaza takes the same path, with the same orders, enemies and doors.

## Limits and reuse
An actor that must survive the level of its maker must be spawned without an owner, as on the PC. The policemen of a
level are spawned in this way, and [its actions end them](rule-actions-clean-up-their-level.md). The actors placed in
a level [leave in the same way](rule-level-leaves-without-script.md).
