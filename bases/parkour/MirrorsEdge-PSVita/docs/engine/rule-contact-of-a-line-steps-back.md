---
title: Every line check of the game gives a place before the contact
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [8bff255b]
files: [src/core/me_trace.h, src/core/me_parkour.cpp, src/core/natives_engine.cpp, tools/pc_function_bench/contacts.py, tools/pc_function_bench/contacts.h, tools/pc_function_bench/cases_pursuit.py]
games: [Mirror's Edge]
---
## Problem

The hang and the wall run of a policeman's link, his place before a vault and the dust under the helicopter were computed from the
contact itself. The PC computes them from a place a little before it. `Actor.Trace` of the scripts had the same fault, but only on the
BSP of a level and on brushes.

## Cause

`UWorld::SingleLineCheck` (00C14910) returns what the component reports, and a component steps back along the way: half a unit for a line
on the BSP, at most one unit before a brush or a simple shape, at most four before the triangles of a mesh (00DBB52B, 00F0C8E4, 00F0DC28).
`me_trace::movement_hit` did that only when its caller asked for it with two flags, and ten callers did not.

`UTdMove_VaultBot::GetPreciseLocation` (011F91B0) also keeps a point 25 units before the policeman, not a direction. The place is rounded
where he stands before it is divided. Ours divided the direction itself, and did not make it flat first when he looks up or down.

## Change

- The two flags of `movement_hit` are on unless the caller turns them off. The one that does is the line of the picture that
  Faith looks along, which keeps its own shape rule and has the step back.
- `Actor.Trace` uses the same step back for every kind of thing.
- The vault place takes its steps in the order of the PC. A heading along the wall still gives the start place: the PC divides by nothing there.

## Why it is safe

The rule is not new: moves, the walk test of the guards and most checks of Faith had it already. Other games keep their own step back.

## Proof

Beside the PC program. In the bench a made-up contact is a mesh on half of the inputs and a simple shape on the others.

| Case | Place in our code | Inputs | Before | After |
| --- | --- | --- | --- | --- |
| `link_jumpintograb` | hang of a policeman's link | 4,000 | 1 unit off on 1,481 | same within .001 |
| `link_wallrun` | wall run of a policeman's link | 4,000 | 1 unit off on 1,478 | same within .001 |
| `bot_vault_place_at_a_wall` (`bot_vault_place` in the lane) | place before a vault | 4,000 | differs on 1,032 | same within .04 |
| `helicopter_tick` | dust under the rotor | 13,071 | differs on 2,572 | same within .001 |
| `fall_after`, `soft_landing` | Faith near the ground, the soft landing | 4,000 each | same | same |
| `reached`, `reached_pawn`, `reached_node`, `reach_pawn`, `reach_node` | floor under a goal, start of a way | 3,000 to 4,000 | same | same |
| `find_base` | base of a pawn | 4,000 | same, it had the flags | same |

The checks of Faith herself read only yes or no, the normal or the actor, so nothing of hers moves.

`me_script_trace_steps_back_from_every_kind_of_contact` asks `Actor.Trace` for four kinds of things. Without the change it is red for the
BSP and for a brush.

Of the other bench cases that ask the world, 13 ran with contacts of a mesh. `leg_placement`, `wall_side`, `wall_forward`, `adjust_grab`,
`hand_plant` and `wall_climb_tick` are the same as the PC. `auto_moves` and `grab_tick` differ as they did before. Five differ in one bit of the
trace flags, see [a level needs its solids](rule-level-needs-its-solids.md). The rest of these cases, the routes and the unit suite have not run on this code.

## Limits and reuse

- `Actor.TraceComponent` and `Actor.TraceActors` still give the bare contact. No case compares them yet.
- The rays of the bodies that lie down (`me_rigid_body.cpp`, `me_ragdoll.cpp`) ask our own solver and not a line check of the PC.
