---
title: Spread import and music bank checks across streaming ticks and reuse spawn layouts
kind: perf
scope: engine
status: proposed
commits: [824c376a, 5453f14a, 6f14e60d]
files: [src/core/kismet.cpp, src/core/kismet.h, src/core/streaming.cpp, src/core/streaming.h, src/core/template_copy.cpp, tests/unit/test_actor_collision.cpp, tests/unit/test_kismet.cpp, tests/unit/test_streaming.cpp]
games: [Mirror's Edge, Alice]
---
## Problem
A streamed arrival and a wave of actors can coincide with a crossfade. A single tick then pays for several walks of linked objects.

## Cause
Admission checked every import in one call after a binding change. The mesh phase walked all exports again to select bodies.
The first music action after an arrival could revisit tens of thousands of object slots. The music timer covers the lookup of
the named bank. The sound reader already opens and reads the encoded stream on the threaded path.
Adding packages also discarded template copy plans and the builder allocated its own map of property layouts.

## Change
Check the admission deadline every 16 imports. Select the late body indices during the existing gather pass.
Give the music index 1024 units per sliced streaming update. Mark freed slots in a bitmap and visit them in slot order.
Share the layout walk with the copy plan builder and retain plans across additions.

## Why it is safe
A change of binding revision restarts the import check. Check script defaults after the final pause. Keep publication,
actor callbacks and the order of VM operations intact. A bank lookup completes pending work and reads live names.
A departure invalidates cached object pointers. The plan still checks template values before each use.

## Proof
The unit cases `me_stream_admission_rechecks_changed_providers_after_a_pause`,
`me_music_bank_incremental_reuse_before_crossfade` and `me_spawn_template_survives_an_unrelated_arrival`
exercise revision changes, reuse of holes and reuse of a spawn plan. Compare with the direct walks on the host
using `ME_CHECK_MUSIC` and `ME_CHECK_TEMPLATE_LIST`.

## Gain
Host measurements count work. The gather pass removes one scan of all exports. A prepared bank lookup has no remaining slots to inspect.
The second and subsequent copies can reuse property layouts. Vita frame times still need measurement.

## Limits and reuse
The deadline applies to batches of imports. A single import, the final default check and publication can still exceed it.
A crossfade without enough intervening streaming ticks pays the outstanding index work. No game-specific keys are needed.
