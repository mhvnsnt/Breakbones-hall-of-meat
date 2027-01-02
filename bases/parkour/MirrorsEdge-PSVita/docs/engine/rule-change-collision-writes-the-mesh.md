---
title: SeqAct_ChangeCollision writes the flags of the mesh too
kind: rule
scope: engine
status: host-proven
commits: [7747fca9]
files: [src/core/kismet.cpp, src/core/actor_collision.cpp, src/core/natives_engine.cpp, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
Resuming Jacknife at the checkpoint `construction` dropped the player through a girder, three times in a row. The save
could not be continued.

## Cause
The checkpoint event makes the girder solid with `SeqAct_ChangeCollision` (`BlockAll`) and raises it to the player. Our
node wrote the flags of the actor, and of the component only when it was a brush. The girder is a static mesh, whose
component stayed without collision.

On the PC `Actor.OnChangeCollision` calls `SetCollisionType` (0x00ba8e70), which writes the type and then the flags of the
collision component of any kind (0x00ba6e60).

## Change
The native `SetCollisionType` already followed that rule. Its body is now `set_collision_type` in `actor_collision.cpp`,
and the Kismet node calls it. An actor without a collision component keeps the previous path.

## Why it is safe
Scripts that call `SetCollisionType` run the same code as before. The old path of the node (`ObjInstanceVersion` lower
than the class, type `CustomDefault`) still writes the two flags of the actor alone.

## Proof
`me_campaign_change_collision_makes_a_mesh_solid` resumes at `construction`, waits 5 seconds without touching the pad and
reads the flags of the component. She must be alive and standing. It fails without the change.

Full suite: only the six cases that failed before still fail. The 159 cold starts of chapters 2 to 9 play as before, except `construction`:
11 deaths in a minute become 1, by gunfire. At `Train_Ride_End` the train now kills a player who stays on the track.
Flight Start to Plaza passes on seeds 1 to 5 without a death.

## Limits and reuse
For another UE3 game: a bridge or a lift that appears and lets the player fall through is this rule.
