---
title: Stage skeletons and face archives before binding a streamed level
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [183e78420, 1f58c57ac]
files: [src/core/async_package_loader.cpp, src/core/anim.cpp, src/core/skelmesh.cpp, src/core/face_anim.cpp, src/core/animtree.cpp, src/core/me_sp01.cpp, src/core/step_watch.h, src/vita/scene_app.cpp, tests/unit/test_async_package_loader.cpp, tests/unit/test_me_campaign.cpp, tests/unit/test_me_skelmesh.cpp]
games: [Mirror's Edge]
---
## Problem
In chapter 2 on Vita the longest binding steps took 291.7 ms for figures at Waterfall
and 192.5 ms for faces at Sluice. Both times include waits.

## Cause
The gameplay mesh reader already asks for bones alone. In one mesh, properties take
15,097 bytes before the skeleton. The 16 KiB prefix ran out and the next attempt read
the whole export. Staging that prefix also depended on room to compress the mesh.
The roof package has just one face rig. A deadline between exports alone leaves its
first card read on the game thread. Packages without a collision file skipped all staging.

## Change
The reader reserves up to 32 KiB per mesh and the face archives within the remaining
package budget before compressing optional exports. Check the deadline after each
face, figure, clip and selected level asset. An arrival owns its roots, selection,
cursors and one reusable encoder. Selection has its own deadline check.

## Why it is safe
Only bytes cross the worker boundary. Object resolution and decoding stay with the
linker. A missing range follows the ordinary read path. Larger skeletons can still
fall back to the full export. The next arrival starts with fresh cursors.

## Proof
The chapter 2 regression loads both packages through the worker, checks every bone
against full decoding and verifies that the gameplay meshes have no vertices.
With the g25 staging and mesh readers it fails 16 read checks without collision
and three with the E5 and E8 collision files (one skeleton and both faces).
Run with ME_MATERIAL_CAMPAIGN_PLAIN and ME_SP02_STAGE to exercise both paths.
Synthetic cases exercise
missing collision, a tight budget, two face exports and two clips under forced deadlines.
With sound and ME_ROUTE_STATE_HASH=1000 the complete state files match bad13cbf16
byte for byte for Flight seeds 1–3 and chapter 2 seeds 1–2.

## Gain
Host binding issued zero package reads for 14 skeletons and two face archives.
Across three alternating chapter 2 seed 1 pairs with ME_ROUTE_LIMIT=measure, median
host peaks were 213.32 and 214.70 MiB. The largest peaks were 225,138,256 and
225,136,208 bytes. The median projected Vita peak grew from 194.35 to 196.39 MiB. This estimate excludes platform-specific costs.
Vita timings after the change still require a replay.

## Limits and reuse
A large individual decode can still exceed the deadline. Reader can separate CPU work
from waits with the appended cpu_us in stream step, skipped and skipped_bytes in stream
native, and stream_ms, io_ms, io_reads, io_max_us and io_file in tick_run. The file is the
basename of the longest timed owner read. Skips count full candidates even when the
worker has kept a useful prefix.
