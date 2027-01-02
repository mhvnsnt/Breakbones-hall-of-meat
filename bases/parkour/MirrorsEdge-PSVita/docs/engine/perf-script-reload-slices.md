---
title: Spread script level restarts and departure checks across display frames
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [c3cd49950]
files: [src/core/departures.h, src/automation/vita_route.h, src/core/linker.cpp, src/core/linker.h, src/core/streaming.cpp, src/core/streaming.h, src/core/me_sp01.cpp, src/core/me_sp01.h, tests/unit/test_streaming.cpp, tests/unit/test_me_respawn_reload.cpp, tests/unit/test_me_campaign.cpp]
games: [Mirror's Edge]
---
## Problem
A death can keep the Vita game thread busy for seconds. A single level leaving during play can also cost half a second.

## Cause
The live restart used the same frame-zero drain as a cold checkpoint. This bypassed the streaming budget for the
entire group of visible script levels. A detached package also restored all missing instances in one transfer.
On departure, the check for foreign packages required by retained metadata could walk the entire transitive graph
after the [local preflight](perf-departure-code-check.md). The g28 Chapter 3 trace attributes 488,940 and
474,091 microseconds to detach at frames 11794 and 17885. Both departures recorded zero card reads.

## Change
The live timed stream keeps the same selected levels and native data until the restart finishes. It requests their
departure, waits for collision and volumes to leave, forgets spent touches, and requests their return. The display
and audio keep ticking at the barrier. A cold checkpoint still drains immediately.

The linker keeps a cursor over the missing instances and returns the original tables to readers between batches.
Each member transfers separately. As in the synchronous loader, new providers receive slots before the missing
instances of retained packages. Callbacks use descriptor order. The complete group creates inherited meshes before any
BeginPlay callback can create another component. The level flags change together before the first notification.
Before VitaRoute consumes an input, the session checks the pending live script restart as well as an already
active job. On the first presentation frame the previous code consumed one input before tick created the job.

At streaming initialization the linker groups strongly connected permanent fields with an iterative Tarjan
walk. Every entry into such a group reaches all its fields and all their outgoing edges. The index also records
the possible foreign packages of each permanent provider, including references through synthetic objects.
An edge into a departing package or an unreadable field leaves that provider open.

At a departure the walk starts with the actual retained exports. It expands each reached group once and
keeps the packages it has actually reached. Once every permanent provider reached has all its possible
targets in this set, traversing its remaining instances cannot add a provider. The walker still checks
local pins and providers outside the index. If the set remains open the walker can resume after the
original work or time budget. No code advances the world across a partially checked clear.

## Why it is safe
Only stable fields participate in the components. A new cross-package store outside the known targets or
a bulk store of unknown references opens the bound. Removing an edge can only make an upper bound looser.
An upper bound alone never retains an object. Check mode compares the final providers with an independent
full traversal from the same pins before the world changes. The linker discards the index if a permanent
package leaves. The provider revision, source and table checks, retained fields, alias order and VM safe
point still apply. One logical clear returns the slots, followed by deferred memory reclamation.

## Proof
The Cranes case loads real SP03 packages and compares 50 departures and returns per level against the
untimed path. It checks slot order and retained providers every cycle and compares whole-world rows at
the first and fiftieth detach and return. One extra cycle forces a one-record step, requests the same
level during the unfinished walk and compares the world after its return. A new reference between
permanent packages tests invalidation and its removal against the full graph.

The Flight case compares three successive deaths at each checkpoint. Every held tick preserves the world
frame, advances the mixer by 1,600 stereo frames and is announced to the route before input. The first
hold failed this last check on all nine deaths at 53ef7492d. The tests compare the checkpoint, every
object and its properties with immediate reload and require one group publication and at most one
transfer per timed tick. Both cases reject script, event, streaming and missing-native errors.

## Gain
Host MEASURED on Linux Release, with 8,192 records and an 18 ms target on both sides. One run at
53ef7492d and one after the change. The first departure of each series includes hide and clear. The
Flight rows sum three consecutive deaths per checkpoint, with the highest single tick of the three.
Total is the sum of elapsed tick times for the operation, including held ticks and transfers. The harness
does not pace display frames. There is no sleep between ticks. Counts therefore vary with reader scheduling
and are not a prediction of fade duration. Avenue had more held ticks despite less elapsed work.

| Case | Held frames before | After | Peak before (µs) | After (µs) | Total before (µs) | After (µs) |
|---|---:|---:|---:|---:|---:|---:|
| Cranes_Off_Spt | 7 | 0 | 3,942 | 1,514 | 22,507 | 2,077 |
| Cranes_Roof_Spt | 7 | 0 | 4,586 | 1,494 | 25,587 | 1,953 |
| Office_AfterCS ×3 | 218 | 209 | 42,935 | 22,953 | 827,152 | 394,085 |
| Chase_SoftLanding ×3 | 76 | 73 | 29,561 | 21,609 | 500,749 | 341,694 |
| Avenue ×3 | 199 | 215 | 53,395 | 41,838 | 966,166 | 628,996 |

The two first walks fell from 65,364 and 65,312 visits to 1,101 and 1,052. No normal departure
held a frame in either 50-cycle Release series. The extra interrupted cycle deliberately yielded.
On the same new binary the immediate Flight control held no presentation frames. Its peaks were
132,402, 86,604 and 180,584 µs and its totals 346,730, 257,140 and 526,031 µs respectively.
The sliced paths transferred at most one level per tick, versus three, three and four immediately.

The same retail cases passed under Clang ASan with leak detection and ME_GC=check. With the unoptimized
instrumented build the additional full verification consumed the budget and both first departures held one
frame. Vita timings after this change require a console trace.

## Limits and reuse
The index is constructed at level tracking startup. It uses temporary graph storage there and retains
the membership labels, provider sets and exits. New reference stores must use the departure barriers.
Small or unindexed components use the regular walk. An individual property, alias resolution, the logical
clear and the two startup passes are indivisible. A deadline is a yield target. Total time behind the
fade and audio underruns require a console trace.
