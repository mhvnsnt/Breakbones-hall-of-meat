---
title: Give back the spare room of a decoded particle template
kind: perf
scope: engine
status: host-proven
commits: [125bd278]
files: [src/core/particle_program.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
Decoded particle templates held 6.6 MB on the host before the Avenue of Flight, the part with the least free memory.

## Cause
The modules of an emitter go into a list that grows by itself, so it ends with room for more than it holds. The size
modules are then taken out again, which leaves more empty places. A module takes 704 bytes on the host, and a template stays as
long as its level.

## Change
After an emitter level is read, its lists of modules and bursts give back the room they do not use.

## Why it is safe
The content and the order of the lists are the same. Nothing is added to them later.

## Proof
- `me_flight_particle_templates_hold_no_spare_room`: 0 empty places in all templates of the start of Flight. Without
  the change there are 6,083 and the case fails.
- The automatic player on the whole Flight, seed 1, with and without the change: same places, moves, actors and script counts
  in every row, and the same skin hash. Only the memory column differs.

## Gain
Most bytes in use, whole process:

| Part | Host | Vita |
| --- | --- | --- |
| Office_AfterCS | 216.1 MB before, 213.0 after | not measured |
| Avenue | 237.6 MB before, 234.2 after | not measured, about 2.9 MB computed |

The two parts after the Avenue do not gain in this run (01bPlaza_Tunnels +0.6 MB, Plaza +0.1). Their peaks move by several MB from
run to run. The Vita figure takes the shorter pointers into account.

## Limits and reuse
Only the reader that works from the objects is changed. The cooked image of the other game keeps its own way.
