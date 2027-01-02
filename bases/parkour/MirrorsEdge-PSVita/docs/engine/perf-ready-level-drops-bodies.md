---
title: A level that waits to be shown keeps three kinds of bodies only
kind: perf
scope: engine
status: host-proven
commits: [74eabfa2]
files: [src/core/package.cpp, src/core/package.h, src/core/streaming.cpp, src/core/streaming.h, src/vita/me_main.cpp]
games: [Mirror's Edge]
---
## Problem
The next levels are made ahead (`perf-elastic-preparation.md`). They are complete long before the game shows them: those
of Chase wait from tick 3,092 to tick 8,700. Each of them kept the bytes of all its bodies, 10 MB in the Office and in the Avenue.

## Cause
A body holds the tag list of an object and the fields of a class. The loader reads each once, to make the object. The
packages that load on another way free them right after (`Package::release_bodies`). The levels made ahead kept them until
they were in the game, because the arrival itself still reads some.

## Change
- When the objects of a level and its meshes are complete, `Package::keep_bodies` copies the bodies of `Engine.Level`,
  `Engine.Model` and `Engine.StaticMesh` into one block of the right size and frees the others.
- The file stays open. A body that nobody foresaw is read from it, and `Package::late_bodies` counts it.
- `level_bodies.flag` or `ME_LEVEL_BODIES=1` keeps all bodies as before.

## Why it is safe
The three kinds are what the arrival reads: the actor list of the level, the bounds of the brushes and the collision
of the meshes that move. A level that comes back after a death or a restart is a new package and reads its own bodies.

## Proof
- `ME_CHECK_LATE_BODIES=1`: no body was read again on Flight seeds 1 to 3 and on the Office with two deaths. With nothing
  kept, the check names 611 on one Flight: 507 `Model`, 68 `StaticMesh`, 36 `Level`.
- `me_flight_death_...` and `me_flight_restart_before/after_the_preparation_is_ready`: a level made ahead is dropped by a
  death or a restart, made again, shown, and reads no body late.
- `package_keep_bodies_frees_the_others_and_counts_a_late_read`, without game data.
- The same runs against the switch: same actors, poses, order of events and objects in every tick.

## Gain
### Host
Measured, Flight seed 1, largest heap of each part, this change alone: Office 266.4 to 257.7 MB, `After_Office` 266.2 to 255.4 MB,
Avenue 287.8 to 275.2 MB. At tick 15,000 the program holds 10.2 MB less. Bodies are file bytes, so the console saves
the same number (computed). The packages read the same bytes from the card, in as many reads.

### Vita
Not measured yet. Compare the least free memory in the Avenue with and without `level_bodies.flag`.

## Limits and reuse
Another game can have an arrival that reads a fourth kind. `ME_CHECK_LATE_BODIES=1` names each body that was read again.
