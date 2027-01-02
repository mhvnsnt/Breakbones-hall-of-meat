---
title: No environment read, no idle timer and no list search in the tick
kind: perf
scope: engine
status: host-proven
commits: [c59f241a, b681b997]
files: [tools/me_route_cost.cpp, src/core/world.h, src/core/world.cpp, src/core/kismet.cpp, src/core/perf.h, src/vita/me_main.cpp, src/vita/scene_app.cpp]
games: [Mirror's Edge, Alice]
---
## Problem

Three small costs that give nothing to the game: every native event read an environment variable, the phase timers ran even when nobody recorded them, and each arriving actor was searched for in the list of all actors.

## Cause

`World::dispatch_event` called `getenv("DW_HOST_TRACE")`. `RootZone` reads the clock twice and a `thread_local` once, which the Vita compiler emulates with a function call. `adopt_streamed_level` ran `std::find` per actor, so its cost grew with the level times the world.

## Change

- `host_trace` is read once, when the program starts.
- `perf::phase_timers` is on when the frames are recorded. With `frames.off` the zones return at once, except the streaming one: the time budget of the streaming reads it. The boot log says `phase timers: on` or `off`.
  On the host only, `root_clock` lets `tools/me_route_cost.cpp` count instructions in place of time (b681b997).
- The actors already in the world are put in a set. Every change of the list counts one revision. When an event of an arriving actor spawns or destroys another one, the set is built again.

## Why it is safe

The order of the arrivals and of their events is the same, and the set gives the answer of the list. The timers are never read by the game, apart from the streaming one, which stays.

## Proof

The actor hashes of Flight, Start to Plaza, seeds 1 to 3, equal those of 974c8d35. The `unload_keys`, `matinee_` and `player_` tests pass.

## Gain

| Scene | Host | Vita |
| --- | --- | --- |
| Office fight | not measured | not measured |

Frames must be recorded to be compared, and then the timers run. Their own cost needs two runs with `frames.off`, read from the end line of the scene in the log.

## Limits and reuse

`DW_HOST_TRACE` must be set before the program starts.
