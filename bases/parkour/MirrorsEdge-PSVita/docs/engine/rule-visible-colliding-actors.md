---
title: The actors around a place that can be seen from it
kind: rule
scope: game
status: host-proven
commits: [1f5b69ca]
files: [src/core/actor_collision.cpp, src/core/actor_collision.h, src/core/me_trace.h, src/core/natives_engine.cpp, tools/pc_function_bench/cases_sight.py]
games: [Mirror's Edge]
---

## Problem

`foreach VisibleCollidingActors` (native 312) gave every actor in the radius, also those behind a wall or a door.
Nothing in chapters 0 to 9 shows it. READ: the only script that calls it is `Engine.Actor.HurtRadius`, which only
`Engine.Projectile.HurtRadius` calls. The grenades and the other projectiles of the game have their own HurtRadius in
`TdProjectile` and in the flash grenade, with `CollidingActors` (321) and their own line of sight.

## Cause

The function had the same body as `CollidingActors`.

## Change

`AActor::execVisibleCollidingActors` (0x00ef0c50) draws a line from the place to the middle of the box around the
components of the actor that collide (0x00b938b0), against the world and the movers (flags 0x2086, no width). The actor
counts when the line meets nothing or meets that actor. The question comes when the loop reaches the actor, so the work of
the loop on the actors before it counts.

`colliding_actor_in_sight` is this test, `me_trace::world_or_mover_ray` its line.

## Why it is safe

Only this native calls the two, and only in Mirror's Edge. The function for Alice was not read and stays as it was.

## Proof

- MEASURED: case `visible_colliding` of the function bench. The PC runs its whole loop, from the bytes of a script to the
  end. 4,000 inputs with four actors. Without the sight test 3,362 differ (in 2,272 the first actor of the loop is another).
  Now 0. The octree and what a line meets are answers of the case.
- Five more wrong rules are red there: other flags, a line to the place of the actor, an actor that hides itself, hidden
  actors, any class.
- `visible_colliding_actors_stand_behind_nothing`: a door, a wall, the door itself. Four wrong rules are red.
- `me_sp01_visible_actors_loop_leaves_out_who_is_hidden`: the native in the game, two policemen, a plate above the first.
  Three wrong loops are red, one of them the old one.

## Limits and reuse

- The box is that of the cylinders. The bounds of a mesh are not kept here: an actor without a cylinder is asked at the
  middle of its collision shape.
- The search in the radius is the one of `CollidingActors`, with boxes. The case does not compare it.
