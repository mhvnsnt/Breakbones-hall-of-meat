---
title: Ask only the leaving level what its code still needs
kind: perf
scope: engine
status: host-proven
commits: [e103f4ff, 3bf056b6]
files: [src/core/linker.cpp, src/core/linker.h, src/core/departures.h, src/core/streaming.cpp, src/core/world.cpp, tests/unit/test_unload_keys.cpp]
games: [Mirror's Edge]
---
## Problem
A level with code stops the console for up to 658 ms when it leaves. The question which of its objects the classes of
the session require takes 130 to 198 ms, once before the level is hidden and once before it is cleared.

## Cause
The answer came from a walk over the code and the defaults of every package. The roots of the packages that stay were
read once ([shared walk](perf-detach-shared-walk.md)), but everything they reach was visited again each time.

## Change
- `Linker::walk_near` starts at the code of the leaving level and at the [holder list](perf-departure-holders.md), and
  never goes beyond that level. A path into it starts at its own code or comes through an object of another package,
  and every such object is a holder.
- A holder that is a field or belongs to a class default is required. What plays in a level is not. Any other holder
  makes the answer unsure: the walk then covers all levels that can leave, and in the last resort every package.
- Parts of what plays (components, streaming records) count as playing too. Before, only the actor, the level, the
  sequence and the world did, and the walk went through their parts back to them.
- The roots of a level with code are read once and kept until the level is linked again.
- A plan with several levels asks once for all of them from the second question on.
- Levels with code write the `unload detail` line too. Both kinds have the same fields: check, candidates, kismet,
  actor_collision, world, vm, linker, rest.

## Why it is safe
Hide and clear each run on their original tick and keep the same objects. Without the holder list (another game, an
unmarked object) the full walk answers as before.

## Proof
- `ME_GC=check` runs the full walk behind each answer and throws when a kept object, a refusal or a dependency differs,
  or when the kept roots differ from a new reading. All of Flight in the stream route: no difference.
- `unload_keys_near_walk_answers_like_the_full_walk`: a default that points into the level, an object of unknown role
  that points into it, and that object required by a default.
- The checkpoint table of the Flight route has the same values as before the change.

## Gain
Host (Mac, stream route, all of Flight, 41 departures): 78.8 ms become 8.9 ms, the longest 19.3 ms become 3.0 ms.
Vita: not measured.

## Limits and reuse
The answer depends on the holder list. Native code that writes a reference without a report breaks both, and check mode
finds it.
