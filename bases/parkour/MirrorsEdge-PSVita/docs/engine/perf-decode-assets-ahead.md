---
title: Decode clips and guard meshes on a reader thread before their first use
kind: perf
scope: engine
status: host-proven
commits: [1dcbe4bd, 5426c227, c2094700, e2b82917, 2ddb6e10, d0ca7f21, eb0539e9]
files: [src/core/decode_ahead.cpp, src/core/decode_ahead.h, src/core/animtree.cpp, src/core/streaming.cpp, src/core/me_sp01.cpp, src/core/me_matinee.cpp, src/core/matinee.cpp, src/core/kismet.cpp, src/core/package.cpp, src/core/skelmesh.cpp, src/core/anim.cpp, src/core/me_sp01.h, src/core/thread_layout.cpp, src/vita/me_main.cpp, tests/unit/test_decode_ahead.cpp, tests/unit/test_me_campaign.cpp]
games: [Mirror's Edge]
---
## Problem
Three pictures of Flight stood still on the Vita (trial 12): 546 ms in the lift, 116 ms in the chase, 99 ms on the
avenue.

## Cause
A package that is closed keeps its clips and meshes as compressed native bytes, and the first use decodes them on the
game thread.

- Lift: the start of `Escape_Off_CS` prepares the cast of the scene, which needs two long clips, one for the arms of
  Faith and one for Kate. On the host they are 12.31 ms of the 12.65 ms of that step. BeginPlay itself is almost nothing.
- Chase: the machine gun of the first gunner (`SK_FNMinimi`). It is not the helicopter.
- Avenue: the body of a patrol guard (`SK_TKY_Cop_Patrol_PK`).

A guard needs his body in the tick in which his factory runs, and his weapon ten ticks later. Flight has nine of these
meshes.

## Change
`DecodeReader` is a thread that decodes kept clips and meshes. The game thread collects all that a decode reads: the
bytes, shared with the package, and the description of the clip or the place where the data of the mesh begins. So the
thread sees no object, no package and no name. The first use takes the result, gives a mesh its names, bones and
materials, and frees the kept bytes.

- What to ask for: nobody searches for it. The bind already reads every object of a level, in steps against the clock.
  On its way it now writes down the Matinee actions and the meshes of the guards that the Kismet can make.
- When to ask: in the ticks after the bind, in the same steps. A step is one scene, one track or one mesh, and then the
  game looks at the clock. When the time of the tick is over, the next tick goes on.
- Clips: the start of the level waits for them. It waits between two visits, and then at most two seconds.
- Meshes: nothing waits for them.

A mesh has triangles for its bones when a shot meets it triangle by triangle, as the riot shield. The reader does not
decode them. The first use takes them with the names of the bones.

A package that keeps a mesh also keeps the place where the native data of that mesh begins. So the question about a mesh
decompresses nothing on the game thread.

`Matinee::skeletal_targets` now finds the Matinee actions of a level by the class number in the export table. Before, it
read every object of the level.

## Why it is safe
- The thread runs the same code on the same bytes with the same rounding. The game checks again that the description of a
  clip is still the one that the thread was told.
- The order of all script effects is the same. Only the start of a level can come some ticks later on the console, and
  no part of the level has begun before it.
- The first use never waits. If the result is not there, the request goes away and the game thread decodes as before.
- The game thread waits for the thread in one place only: a level that is finished without a time limit, as when a
  checkpoint loads. The game stands still there already.
- A level that leaves takes its requests with it. A decode that still runs then keeps its own bytes until it ends.

## Proof
- `decode_ahead_every_asset_of_the_tutorial`, `_of_edge` and `_of_flight`: 4,574 clips and 149 meshes, each one decoded
  both ways and compared bit by bit. The first one also tests a late thread and a level that leaves.
- `decode_ahead_asks_about_a_level_in_steps`: with a clock that is always over, `Escape_St1_Spt` takes 115 steps, and
  the thread gets the same 13 requests as in one step.
- `me_campaign_start_*`: the questions go on tick after tick, the start waits between two visits, gives up after two
  seconds, and stays in its visit when nothing limits the time of a tick.
- Whole Flight and the route with two deaths, seeds 1 to 3, at the speed of the console, with the switch on and off: the
  same state, skin and aircraft every tick. On seed 1 also with `ME_DECODE_AHEAD_LATE`, and in Flight with
  `ME_DECODE_AHEAD_CHECK`.
- The order on the same runs, tick by tick: starts of levels, steps of the script, scenes and triggers are the same.
  `ME_KISMET_TRACE_LINES` (`eb0539e9`) lets the trace of the script hold a whole route; without it nothing changes.
- `ME_DECODE_AHEAD_TICKS=20` gives a thread that needs 20 ticks for each clip. Both routes end. The steps of the levels
  come in the same order, and the first level that needs clips starts 20 ticks later. From there on the run is another
  run, because the levels behind it move too.
- `decode_ahead_keeps_the_triangles_of_the_riot_shield`: the shield that the thread made has all its triangles.
- Eight wrong programs failed on the first version of this change: one wrong bit in a clip, one in a mesh, a mesh without names, a start that
  does not wait, a start that waits for ever, a start before its visit, a request for a mesh whose level left, and a wrong
  list of Matinee actions.

## Gain
| Part | Host | Vita |
| --- | --- | --- |
| Lift, start of the level | 12.65 ms before, 0.8 ms after | 546 ms before, not measured after |
| Chase, first machine gun | 2.78 ms before, 0.13 ms after | 116 ms before, not measured after |
| Avenue, first patrol guard | 2.46 ms before, 0.25 ms after | 99 ms before, not measured after |
| Peak of the heap in Flight, seed 1 | 300.99 MB before, 301.11 MB after | not measured |
| Peak of the heap in the route with deaths, seed 1 | 278.79 MB before, 278.80 MB after | not measured |

Asking for all meshes of a level when it is bound costs 1.68 MB at the same peak, so the game asks only for the guards
that the level can make.

## Limits and reuse
- `decode_ahead_slow.flag` on the Vita and `ME_DECODE_AHEAD_SLOW` on the host bring back the decode at the first use, and
  the start of a level without a question before it.
- On the console a level that needs clips can start some ticks later, and at most two seconds. `Escape_Off_CS` starts in
  the lift, thousands of ticks before its scene.
- The thread and `ArrivalHooks::ready` know no game. Another game gives its own list of clips and meshes.
- One step of the questions, a scene, a track or a mesh, cannot be cut.
- The first use of a mesh still reads its first 16 KB on the game thread, 0.1 to 0.3 ms on the host.
- `ME_STREAM_CONSOLE` takes no time for the wait.
- Meshes of characters that no factory of a level makes are not asked for.
