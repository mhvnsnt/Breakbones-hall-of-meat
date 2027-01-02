---
title: Cache function resolution per class, state and call site
kind: perf
scope: engine
status: host-proven
commits: [4dcb2b03, e619652b, c16585c0, 22260fed]
files: [src/core/vm.cpp, src/core/vm.h, src/core/core_operators.h]
games: [Alice, Mirror's Edge]
---
## Problem
Every virtual script call and every event searched its function by name through the state, its parents,
then the class and its parents. No isolated measure was kept; it is part of the 1.263 ms per tick of
[the property table entry](perf-property-lookup-table.md).

## Cause
`EX_VirtualFunction` and `EX_GlobalFunction` carry a name, not a function. The answer depends on the
class of the object and on its current state, so it cannot be resolved once at link time.

## Change
Three direct-mapped tables in `Vm` (`src/core/vm.h`), no allocation:
- `function_cache_`, 1,024 slots: (class, state, name) -> function. Used by `find_function`.
- `virtual_cache_`, 512 slots: address of the call in the bytecode -> last target. Used by
  `virtual_function`; it checks class, state and name again before use.
- `tick_cache_`, 128 slots: (class, state) -> `Tick` function, with a flag for an empty body. See
  [the actor loop entry](perf-actor-tick-loop.md).

Numbered natives (`EX_ExtendedNative` and above) index a flat array, `by_index_`.

## Why it is safe
The state is part of the key, so `GotoState` needs no invalidation. The world loop reads the current state
each time through `dispatch_state`. `Vm::unload_objects` clears all three tables, because the memory of a
freed class or script can be reused. A cache that forgets this returns a function of a dead level.

## Proof
c16585c0 checks cache hits against an uncached search in the unit tests. The golden replay hashes of
`me_sim_perf` did not change (`docs/ME_SIM_PERF.md`).

## Gain
| Scene | Host | Vita |
|---|---|---|
| Any | not measured in isolation | not measured in isolation |

## Limits and reuse
Works for any package version: it is above the bytecode format. If another game changes functions at run
time, those writes must clear the tables. The sizes were not tuned per game.
