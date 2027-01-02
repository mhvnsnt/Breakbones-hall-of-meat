---
title: Particles that meet the world: shells and glass bounce, stop and are heard
kind: rule
scope: engine
status: host-proven
commits: [8fcce64b]
files: [src/core/particle_collision.cpp, src/core/particle_collision.h, src/core/particle_life.cpp, src/core/particle_life.h, src/core/particle_program.cpp, src/core/particle_program.h, src/core/actor_collision.cpp, src/core/actor_collision.h, tests/unit/test_me_sp01_vita.cpp, tools/pc_function_bench/cases_particles.py, tools/pc_function_bench/host_particles.cpp]
games: [Mirror's Edge]
---
## Problem
A shell that leaves a weapon fell through the floor and made no sound. The same holds for pieces of glass.

## Cause
The runtime left the collision module of a particle out: no particle asked the world anything.

## Change
- An emitter whose module asks for it keeps, beside each particle, its last place, its size, its damping, its flags and the
  collisions it has left. The other emitters keep nothing more and do nothing more than before.
- Each tick such a particle sends one ray, from its last place to a point ahead of it by its size. On a hit it bounces with
  the damping of the module. When its collisions are used up it dies, freezes, or keeps its place or its rotation, as the
  module says. A particle that froze, or that ignores collisions, asks nothing.
- A module of this game can name a kind of shell. The material that was hit gives the sound, then its parents, then the
  material that the module names.
- `actor_trace_candidates` collects once per emitter and tick the actors that such rays can hit. The rays share it, and one
  group of movers.
- The size of a particle is computed for these emitters only: the ray needs it.
Trial switch: no_particle_hits.flag on the console, ME_NO_PARTICLE_HITS=1 on the host. No particle asks a ray then.

## Why it is safe
Nothing in the game reads a particle: no guard, trigger or movement depends on it. Nothing moves between the rays of one
tick, so that the shared list gives the answer of the full search.

## Proof
- `particle_meets` and `particle_piece_meets` run UParticleModuleCollision::Update (0x00f6afc0) of the PC beside
  `collision_ray` and `collide`, 6,720 inputs each: the same bits. An error of 0.001 put into the speed on purpose is red.
- `particle_sound` runs the choice of the sound (0x012ca640, 0x012cb6d0, 0x012ca750), 4,000 inputs: the same.
- `me_flight_weapon_effects_find_their_templates`: she fires the Minimi in the Office for 5 seconds. At most 17 shells live at
  once, 9 rays in a tick, 182 landings are heard. With and without the shared list 1,400 rays gave the same hit.

## Gain
Not a gain, a cost. Host, thread time, mean of the 200 ticks with live shells while the Minimi fires: 45 us a tick, of which
the rays 24 us (3.5 rays), and the sounds 17 us (0.7 a tick, 18 us each). Before the shared list the actors alone cost
25 us, now 13. A tick without such a particle costs nothing.

## Limits and reuse
- Not measured on the console. The bounce is not drawn before the branch that draws particles.
- The birth (0x00f6ad70) is read, with its four draws in the order of the PC, and has no case of its own.
- The PC can push the object that a particle hits (AddImpulse, 0x00d459e0). The engine has no such call: it is noted once.
- The PC lets an emitter in local space go on from the end of the tick and the others from its start. That is kept.
- The same sound at once is limited by the sound code, not here.
