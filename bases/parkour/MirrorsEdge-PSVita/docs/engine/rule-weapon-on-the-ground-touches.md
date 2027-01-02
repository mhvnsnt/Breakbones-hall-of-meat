---
title: A component switched off leaves its actor on, and a weapon on the ground touches with its cylinder
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [5e3032a2, da8d0d9a]
files: [src/core/actor_collision.cpp, src/core/natives_engine.cpp, tests/unit/test_me_sp01_vita.cpp, tests/unit/test_me_parkour.cpp]
games: [Mirror's Edge]
---
## Problem
Faith could not pick up a weapon that lies on the ground, neither the one she threw away nor that of a dead policeman.

## Cause
The button looks for a weapon among the actors that touch her. Two faults kept the weapon out:
1. `PrimitiveComponent.SetActorCollision` (PC 0x00D32520) writes two flags of the component. Ours wrote them on the owner too. The
   script of a thrown weapon turns off the collision of the mesh, so the whole pickup stopped touching.
2. The primary component of a pickup becomes its mesh, which has no simple shape. `AActor::IsOverlapping` (PC 0x00B93A80) then asks all
   the components, and finds the cylinder (radius 300, half height 64). Ours looked at the primary one alone.

## Change
1. In Mirror's Edge the owner keeps its flags.
2. `touch_shape` falls back on a cylinder among the components, with `CollideActors` and `BlockNonZeroExtent`. Only the touch pass uses
   it: bullets, moves and the places where an actor can stand keep `actor_shape`.
3. A pair starts only if the component that touches collides. The PC sweep that starts it asks the same flags. Its end asks none.

4. An actor and what it stands on never touch each other (0x00B93A80 asks 0x00B52710 both ways).

## Why it is safe
- A dead policeman keeps `bCollideActors` and `bBlockActors`, as on the PC. `FullBodyRagdoll` turns off his two cylinders, and moves,
  line traces and guards ask the flags of the component. READ in our code: she and the guards still walk through him.
- **It moves the game, as on the PC**: a shot now reaches the meshes of a dead policeman. That was not compared with the PC.
- **It moves the game**: no touch with the lift or the actor under her feet.
- Cost, MEASURED on the host, five places of chapter 1: of 3,305 to 4,395 actors, 9 to 16 have another primary component than a cylinder, a mesh
  or brushes. Only these have their list of components searched. Not measured on the console.

## Proof
| | Old | New |
|---|---|---|
| The shotgun she threw away, touched and picked up with its 5 shells | no | yes |
| The shotgun of a dead policeman, 5 shells | no | yes |
| 0x00D32520, 4,000 inputs | 3,012 differ | same bits |
| 0x00B93A80, 4,000 inputs, weapon on the ground | 122 differ | same bits |
| 0x00B93A80, 4,000 inputs, two cylinders | 180 differ | same bits |

- READ, 0x00C12050: on the PC her move sweeps over the cylinder of the weapon, which does not block, and starts the touch.
- Cases of the player with the old rules and the new: 324 cases, none newly red, 16 red with both.
- `me_parkour_sp00_component_switched_off_keeps_its_owner` asserted the old rule. It now asserts the one of the PC.

## Limits and reuse
- The weapon falls since the sheet `rule-grenade-and-dropped-weapon-body`. Before, it stayed at the height of the hand.
- On the PC a touch starts in a move. Ours compares the shapes each tick, so she touches a weapon that appears around her while she
  stands still. Not compared.
- Any UE3 game: ask all the components of an actor when its primary one has no shape.
