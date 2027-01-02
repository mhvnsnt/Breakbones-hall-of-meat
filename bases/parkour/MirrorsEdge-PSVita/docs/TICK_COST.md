# Tick-cost investigation

`amr_tick_cost_probe` is a host-only executable (macOS/Linux) over the same
`Scenario` as `amr_world`. It counts C++ `new` calls and requested bytes only
between each frame's begin/end hooks. This includes `World::tick`, audio tick
(silent by default), and Scenario's timing-vector bookkeeping. It does not
interpose `malloc`, `calloc`, aligned `new`, or the platform allocator itself.
It leaves input/route work before the begin hook and startup outside the count.

```
cmake -S . -B build/tick-cost -DCMAKE_BUILD_TYPE=Release
cmake --build build/tick-cost --target amr_tick_cost_probe
build/tick-cost/amr_tick_cost_probe /absolute/packages --ticks 900 \
  --route chapter1_progress
build/tick-cost/amr_tick_cost_probe /absolute/packages --ticks 900 \
  --route chapter1_progress --stacks
build/tick-cost/amr_tick_cost_probe /absolute/packages --ticks 900 \
  --route chapter1_progress --profile
```

`--level` (repeatable), `--start`, and `--coalesced` match the Scenario options.
The default audio options register the runtime without loading audio assets;
use `amr_world` for measurements with audio. The probe suppresses Scenario text
and reports tick percentiles, script steps and allocation counts. Each run must
be a separate process because several native subsystems have process lifetime.

`--stacks` records bounded allocation stacks in a fixed table and prints its 25
largest entries. A nonzero `dropped` means the table saturated. Stack unwinding
is deliberately expensive: never use that run's timings as performance proof.
Symbols depend on the host executable's symbol visibility. The `bytes` number
is allocation traffic, not live heap or an arena-size requirement.

`--profile` activates the existing category/native clocks only during ticks.
Its timing overhead is substantial; use it for call/work counts and broad
attribution, never as a substitute for an uninstrumented timing pair. Counts
of cache misses that reach `find_prop` can vary with ASLR and address-based
cache collisions. Script steps and helper entry counts are better controls.

On Vita, `profile 1` additionally reports:

- `actor trace`: inclusive time in the actor pass, separate from `trace body`
  (geometry), with native argument evaluation outside both scopes.
- `trace candidate`: exact actors visited by the single-hit actor Trace loop.
- `actor shape`: all calls to the shared actor-shape reader.
- `perf world allocations`: C++ allocations inside `World::tick`, excluding
  startup and `audio_tick`. Existing `perf allocations` remains lifetime total.

These software counters are not retired instructions, cache misses or PMU cycles.
For hardware counters, opt in separately with Vita run.cfg `pmu 1` (normally
`profile 0`, `bitdump 0`). The ScePerf user wrappers reset/select/start six
counters for the main thread at the first world tick, then read deltas around
each world tick. Events are cycles (0x11), I-cache miss (0x01), D-cache miss
(0x03), D-cache stall (0x61), branch mispredict (0x10), instructions renamed
(0x68). The last is speculative rename work, **not retired instructions**.

Any reset/select/start/read failure is logged and disables the probe, leaving
the world running. Incomplete frames contribute no counters. Reporting stops
the counters and prints valid-frame count plus 64-bit totals. All six counters
must be accepted; support and per-thread/event semantics remain unqualified on
hardware. No direct CP15 access or kernel changes are used. Reads themselves
cost time, snapshots are staggered, and 32-bit modulo subtraction tolerates at
most one wrap per tick (cycles wrap after ~9.67 s at 444 MHz). Use a separate
uninstrumented pass to price overhead and log start/end clocks. Skin/audio
worker threads and rendering outside World::tick are outside the bracket.
Host fake-backend tests cover deltas, wrap, API errors and stopping; they do not
establish that ScePerf works on a retail Vita.

The collision optimization binds immutable class property pointers and ancestry
tests. A small direct-mapped front cache avoids most pointer-map divisions on
ARM. It always checks the complete class pointer and uses an owning map on a
miss. Reset clears all three cache layers. Missing fields are cached too.
Values are never cached: flags, component pointers, locations and primitive
sizes remain live between queries. Actor order, query eligibility, volume-shape
caching, trace ties and collision arithmetic retain their previous semantics.

The same report carries deterministic attribution counters for the two other
per-tick name users. `name make` counts every `names().make`, which is the
interned-name step inside each property lookup. `kismet scan` counts the
sequence objects the per-tick impulse pass visits; `kismet find_prop` and
`kismet name` are the work done inside `Kismet::tick`, which includes the
Matinee update; `matinee find_prop`, `matinee name` and `matinee track` count
that inner share and the evaluated tracks. Kismet's numbers are therefore a
superset of Matinee's. They are counts only (no clock is read) and stay
identical between two runs of the same build because no address-based cache
sits in the path; `find_prop` in total is not as stable, because `World`'s
address-hashed `prop_of` memo changes how many misses reach it under ASLR.

Kismet and Matinee use the same binding. `Kismet` binds the property pointers
its per-tick impulse scan and action dispatcher need once per class (a
front-cached class table, cleared with the bindings when a new Kismet is
built), and `Matinee` binds a play's action state fields per class and each
track's curve/key metadata (curve point fields, strides, `LookupTrack`,
property-track destinations) once per Play in `init_play`. On the 900-tick L1
route this takes `find_prop` from 3,402,517 to 502,377 and `names().make` from
3,899,384 to 999,244; Kismet's own share falls from 2,906,177 to 7,458 and
Matinee's from 2,093,772 to 2. Script steps are unchanged (3,655,343). No
value is bound: link arrays, variable contents, flags, counts, curve keys,
tensions and positions are read from the instance on every use, and a unit
test changes a countdown, a curve key and a track flag between two ticks.
The dispatcher also keys on an immutable per-class kind instead of building
`path()` strings per action per tick.

For A9 analysis, cross-build with the real VitaSDK and inspect `.obj` files
using `arm-vita-eabi-objdump -drC` / `arm-vita-eabi-nm -S -C`. Static code size
and load/call sites are direct evidence about generated code; they do not
measure executed instructions, cache misses or the console's timing. In
particular Cortex-A9 is an out-of-order core, despite the older performance
document's in-order description. The newlib/libstdc++ ABI also differs from
the host's libc++; a host allocation count cannot be assumed equal on Vita.

Actor Tick dispatch uses a dedicated class/state pointer cache. Every access
checks the live state pointer, so GotoState, PushState, PopState and class
changes select another entry without retaining an actor-specific target.
The VM currently parses probe/ignore masks but does not apply them to events;
this optimization preserves that policy and the existing Tick/state/timer order.

The cooked Engine.Actor.Tick is **script**, flags 0x20800, inative 0,
float DeltaTime only, bytes `04 0b 53` (Return Nothing; EndOfScript).
The profiler's per-function table also includes script calls; its label does
not establish that Tick is native. Only that exact empty body with a single
plain float parameter and no return is omitted from World::tick. Other targets
use the same parameter packing, destruction and error handling as World::event.
ParmBuf already stores small parameter blocks inline; no heap pool is needed.

With --profile, the probe now reports `vm calls`, `native calls` and
`vm frames built` categories. These count all named VM calls, actual native
invocations (including indexed bytecode natives), and newly constructed
execution frames respectively. Native calls reading the caller's bytecode
reuse that frame. State-code frames count too. Divide totals by ticks; startup
is excluded by the probe's existing frame hooks. Omitting empty script events
reduces VM calls, frames and EX_Nothing steps; actual native calls stay fixed.

## Actor Trace: where the two callers' time goes

On the 900-tick route `Engine.Actor.Trace` runs twice per tick from
`AliceGame.AlicePawn.UpdateBlobShadow` and
`AliceGame.AlicePlayerController.IsOnSlidePlatform`. `AMR_TRACE_RECORD=FILE`
makes the host write one line per call with the caller, the parameters as raw
float bits and every output byte; the hook, its stdio and its string code are
compiled out on the Vita. Both callers pass `bTraceActors` true and hit a
trigger volume in the streamed level. The record of e81d824 and of 14d1707 is
byte-identical, so the class binding changed no trace; the record of 5214c41
differs from both only where the W1 natives move the pawn along another path,
and within 5214c41 the early out below changes nothing.

`shape_sweep` returns the entry fraction of the swept box, which always lies in
[0, 1], and the single-hit loop keeps the first actor that reaches the smallest
fraction (a tie never replaces an earlier actor). An actor entered at 0 is
therefore unbeatable and untieable, and the pass stops there. With the class
binding in place the candidate count on this route falls from 989,962 to
309,159 visits for the 1800 calls (550 to 172 per call) and the actor pass
from about 3.7 to 1.3 us per call on the host; the remaining per-call cost is
the world geometry trace (about 2.7 us). A further cut needs a spatial index
over actors whose entries are invalidated by every property write that moves,
resizes or re-flags an actor; nothing cheaper is sound, because every value the
filter reads can be written by script between two traces of the same tick.

## Actor iterators: a class array in front of the actor list

The player tick is 2,980 of the 3,618 script steps of the 900-tick route
(82%), and the largest block inside it that is not script itself is the actor
iterators: `DynamicActors` three times and `AllActors` once per tick, each
scanning all 550 live actors. On the console profile of ee0dbed they cost
0.198 ms and 0.243 ms per call (0.84 ms of the 3.91 ms player tick) while
yielding nothing and two actors respectively.

`World::actor_classes()` is a compact array of each actor's class, parallel to
`actors()` and maintained at every push, adopt and destroy; it is rebuilt from
`actors()` if the two ever disagree. The iterators test the class array first
and touch an actor's property block only for the actors that can be yielded.
The class test itself is bound per `(class, base)` pair in a 512-entry
direct-mapped table (`class_is_a` in `src/core/world.cpp`): a class and its
ancestry are immutable after linking, so the answer is a property of the two
pointers, and the table is dropped when `linker_generation()` changes, like the
collision bindings.

The class filter is pure, so testing it before the liveness and `bStatic`
reads cannot change the result or the order: the loop still yields in
`actors()` order. On the route the actor property blocks read by the four scans
fall from 1,980,588 to 1,920 (2,200 per tick to 2.1), and the ancestry walks
from 1,980,588 to 48,900 table fills (54 per tick, warm). Script steps, VM
calls, native calls and frames are unchanged (3,618, 333, 525 and 214 per
tick), and the 900 raw bit rows and both run CSVs are identical. Host
`DynamicActors` exclusive time falls from 2.2 to 1.4 us per call; the console
gain is a projection from the removed per-visit property and class-chain
reads, not a measurement.
