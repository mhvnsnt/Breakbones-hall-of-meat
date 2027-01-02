---
title: Bind an arriving level in steps that the clock can really end
kind: perf
scope: engine
status: host-proven
commits: [80339c77, d0e416b8, 24c54495]
files: [src/core/step_watch.h, src/core/streaming.cpp, src/core/me_sp01.cpp, src/core/level_collision.cpp, src/core/package.cpp, src/core/package.h, src/core/particle_life.cpp, src/core/particle_life.h, src/core/particle_program.cpp, src/core/particle_program.h, src/vita/me_main.cpp, tests/unit/test_level_collision.cpp, tests/unit/test_particle_life.cpp, tests/unit/test_me_campaign.cpp]
games: [Mirror's Edge]
---
## Problem
The bind of a level stops when the time of its tick is over. In trial 12 it still made one tick of 28 to 31 ms in every
arrival of the Flight, also for `Escape_Plaza_Aud` with 153 objects, and one of 49 to 64 ms in the four Plaza levels
that have particles.

## Cause
Between two looks at the clock stood two works that no time limit could end.
- The key of a level's collision leaves out the packages of the other levels. To know them, each arrival searched the
  exports of all packages, about 84,000, for an object of the class `World`.
- The templates of the particles were read with a look at the clock after 16 objects. The particle components of a
  level lie side by side in its file, so up to 16 templates went through at once. One template alone is about a third
  of such a stretch.

## Change
- A package keeps the answer whether it holds a level. A package that does not import the class `World` answers
  without a look at its exports. The search looks at the clock after each package that it had to read.
- A template is read one emitter at a time (`particles::Decoder`), first for the game, then for the picture, with a
  look at the clock after each emitter. Nobody sees the template before its last emitter is read.
- `StepWatch` remembers the longest stretch between two looks and its name. The log line `stream step f<frame> <level>
  bind longest=<work> us=<time>` gives it for each tick of a bind, so the next long one has a name at once.

## Why it is safe
The tables of a package do not change after it was read. The level of a template that is being read is not in the game yet.
If a level leaves in the middle, the half template is thrown away. If somebody asks for the template before it is
complete, it is read whole, as before.

## Proof
- `level_collision_identity_reads_a_package_once_to_know_a_level` counts the rows that were read. With
  `ME_SOURCES_SLOW=1` the second question reads 243 rows again and the case fails. The key is the same in both ways, and
  the same when the search stops after each package.
- `particle_life_looks_at_the_clock_after_each_emitter` fails with `ME_TEMPLATES_TOGETHER=1`: three templates at once.
- The whole Flight on the console's streaming speed, seed 2: the same state on 17,632 ticks with both switches on and off.

## Gain
Longest stretch in the bind of a level, whole Flight. The Vita has 20 to 200 times the time of the host here, more where
the work waits for memory.

| Work | Host, before | Host, after | Vita, before | Vita, after |
| --- | --- | --- | --- | --- |
| Look for the levels among all packages, each arrival | 0.14 to 0.19 ms | under 0.06 ms | 28 to 31 ms | not measured |
| Particle templates, levels that have them | 0.9 to 1.3 ms | 0.06 to 0.17 ms | 49 to 64 ms | not measured |

## Limits and reuse
`sources_slow.flag` and `templates_together.flag` on the Vita, `ME_SOURCES_SLOW` and `ME_TEMPLATES_TOGETHER` on the host,
bring back the old ways, one by one. What is left between two looks, host, whole Flight: the native assets of the guards of
a level (0.8 to 1.2 ms), the hash of the collision key (up to 1.2 ms), the list of templates (0.1 to 0.2 ms).
