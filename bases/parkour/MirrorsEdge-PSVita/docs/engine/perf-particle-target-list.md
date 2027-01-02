---
title: Give the rays of particles the short list of what they can hit
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [cfa793f2]
files: [src/core/actor_collision.h, src/core/actor_collision.cpp, src/core/linker.cpp, src/core/world.cpp, src/core/kismet.cpp, src/vita/me_main.cpp, tests/unit/test_actor_collision.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
Each emitter whose particles collide looked at all actors with collision, to find those near its rays.

## Cause
The list of candidates is made for all kinds of trace. A particle asks for the targets of a projectile only: pawns, world geometry
and actors with `bBlockActors` or `bProjTarget`. On Flight these are 63 of 236 actors.

## Change
The index that keeps the actors of a trace also keeps the targets of a projectile, in the same order. A store into `bBlockActors`
or `bProjTarget` is now reported (`Property::aims`), and the actor joins the list before its next use. An actor that loses
the flags stays in the list and is refused when he is read. Traces at projectile targets that do not ask for blocking use the
same list. `particle_scan_slow.flag` (host `ME_PARTICLE_SCAN_SLOW=1`) walks all actors as before, and boot.log prints
`ME particle_scan_slow=0/1`.

## Why it is safe
Every candidate still passes the whole test, in the order of the actors. While a function holds one of the two flags by reference
the old walk is used, because it stores without a report. Two actions of Kismet wrote `bBlockActors` without a report and now
use `World::set_bool`.

## Proof
`ME_CHECK_PARTICLE_SCAN=1` compares each list and each answer with the walk of all actors and stops at the first difference. Whole
Flight: 8,914 lists, 2,107,474 actors, 0 differences. State hash every 60 ticks and skin hash of every tick are the same with
and without the flag (17,149 ticks). `actor_collision_particles_find_the_targets_of_now` compares both ways over 300 random
stores and spawns. It fails when the report of the two flags is taken out. `me_sp01_patrol_disarm_fire_and_drop` wrote the
two flags straight into the memory of the actor, which no script and no native of ours does, so it failed with this list. It
now stores them with `World::set_bool`, and it too fails without the report.

## Gain
Host, instructions per tick (MEASURED), whole Flight, one seed:

| Stretch | Search before | Search after |
|---|---|---|
| Whole route | 12.7 k | 9.4 k |
| Office fight | 31.0 k | 25.8 k |
| Avenue | 32.3 k | 25.2 k |
| Chase | 17.7 k | 9.6 k |

COMPUTED for the Vita with 10.3 ms for a million: 0.05 to 0.08 ms in these stretches. Not measured on the Vita.

## Limits and reuse
At most one emitter per tick has particles that collide on Flight, so a list shared by the emitters of one tick gave nothing and was
dropped. The rest of the search walks the bones of the guards near the rays.
