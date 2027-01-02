---
title: Read route search fields by offset and share the mover list between its rays
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [a2cf42e9]
files: [src/core/me_path.cpp, src/core/me_path_fields.h, src/core/me_navigation.h, src/core/me_navigation.cpp, src/core/me_trace.h, src/core/collision.cpp, src/vita/me_main.cpp, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
`FindPathToward` took 399,000 instructions per call in the Office fight of Flight. It runs once
in about three ticks there, but more often in the heaviest ones.

## Cause
Each field went through its Property for the kind, the offset and the bit, for every node and
every link. The place of the node, the direction the pawn came from and the crowd on the node were
computed again for each link that leaves it. The rays that look for the first and last node each
made their own list of movers, and the search asked some of the same rays twice.

## Change
- A row holds the offset and the bit. The search reads and stores through them. A class whose
  field is missing or of another kind keeps the former access.
- `Leaving` holds what the links of one node share.
- `RouteRays` gives the rays of one search one batch, so they share the list of movers near them,
  and remembers up to four answers of `me_bot_clear_way`.
- `search_slow.flag` on the console, or `ME_SEARCH_SLOW=1`, selects the former search.

## Why it is safe
No script runs inside a search, so nothing moves between two of its rays. `Leaving` lives for the
links of one node. The search visits the same nodes in the same order, with the same arithmetic.

## Proof
- `tools/vm_compare.py` ran the search with and without the switch. Every script call was the same
  on Flight from Start to Plaza (seeds 1, 2 and 3), on the Office fight (seeds 1, 2 and 3), and on the
  starts of chapters 2 to 9.
- `ME_CHECK_PATH` with `ME_CHECK_MOVERS`: 500 searches and 123,998 casts, no difference.
  `ME_CHECK_ANYRAY`: 4,073 casts, no difference.
- The randomized route test now covers crowded nodes, an old route, a running pawn and a door that
  moves between two searches. It fails 68 checks when the crowd count of the previous node is kept.

## Gain
### Host measurements
Office fight, seeds 1 to 3, instructions of the host processor:

| | Before | After |
|---|---|---|
| One call | 399,000 | 307,000 |
| Per tick, mean | 118,700 | 91,200 |
| Per tick, heaviest 10 % | 215,000 | 148,000 |

### Vita
Not timed yet. Compare the same Office fight with and without `search_slow.flag`.

## Limits and reuse
The rays now hold about 40 % of a search. One clear ray costs 66,000 to 78,000 instructions,
of which about 22,000 go to the check that each of the 217 movers has not moved. That code belongs
to the collision query, not to the search.
