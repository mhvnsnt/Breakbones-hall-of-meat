---
title: Bound the terrain scan and placement work when a level arrives
kind: perf
scope: engine
status: proposed
commits: [662ccb184, 9bb6fbd3b]
files: [src/core/level_collision.cpp, src/core/level_collision.h, src/core/collision.cpp, src/core/collision_cook.h, src/core/collision_instanced.h, src/core/me_sp01.cpp, src/core/streaming.cpp, tests/unit/test_level_collision.cpp, tests/unit/test_me_campaign.cpp]
games: [Mirror's Edge]
---
## Problem
During a timed arrival the game thread could finish the last batch of the collision graph, search every export for
terrain and start the source checks before yielding. The last batch of placements also paid for a digest of the
entire key in one visit. In the private linker, the first instantiations could inherit the unused portion of
the 32-record layout batch.

## Cause
The old terrain timing included the tail of the graph. The ALC3 terrain grid is already cooked. The search decides
which algorithm tag to write into the key. A second cost came from computing the hex file name even for images
that the story opens by level name.

## Change
Finish the graph with its own deadline check. Search up to 256 export records between checks, using the same
class references and flags as the cook. Walk up to 16 placements at a time in the linked export table already
found for this level. Reuse the role of the previous class. Check the last batch of actors before creating inherited
components. Story loads request just the key and its ordered sources. Other callers still get the digest by default.

The private linker checks the time before finishing a pass, then starts the next pass with its own limit.
A fresh visit may always advance. The console model keeps its record-based clock.

## Why it is safe
A pause leaves the key empty until the terrain search completes. The package and export table stay with the
current arrival. The source digests, live transforms, references, key padding and exact byte comparison are unchanged.
Both the prepared and fallback paths still reject mismatched images. The level stays private to the bind until
its collision and volumes are complete. No change to visit order, component creation order or publication.

## Proof
The test `me_stream_collision_late_terrain_resumes_before_binding` forces an expired deadline on every call.
It checks three pauses before a late terrain export, compares the full key and triangles, and traces a diagonal
and a hole after resuming. `me_stream_collision_named_image_keeps_every_placed_input` checks the placement
limit, mixed classes and the key returned without a file name. The retail case
`me_campaign_slice_private_until_display` continues a private load under a one-microsecond budget through
game readiness, checks the original live slots and actors, and cancels before display.

## Gain
Host replays use the named-image path. It avoids one full pass over the placement key per level. Deadline checks during placement
now cover a quarter as many exports as before. The terrain detection limit applies even to a package without terrain.
Vita timing is unmeasured. The same record limits apply whenever the game supplies a deadline.

## Limits and reuse
These are bounds on records between checks. One component collection, a script callback and attachment can each
take variable time. A zero deadline still drains the walk. The host console model charges the bind as a whole,
so replay parity alone cannot demonstrate real-time scheduling or a reduced console peak.
