# Flight game-thread work at the existing streaming boundaries

The first measurements cover synchronous work with the original schedule.
The B4 section describes the optional schedule and its separate tests.
Use the [staged replay inputs](ME_FLIGHT_STREAMING.md#reproduction).
Take the three adapter cases in separate processes with AMR_TRACE_ARRIVALS=1.

## Measurement method

The machine is shared with builds. Prefer Callgrind instruction counts to
elapsed time. The instrumented run of the last case brackets world frames
754 and 756 separately in Streaming::update_streaming. It starts immediately
before whole-plan preflight and dumps and stops after the last batch collection.
Use the inclusive call edge for the main thread under update_streaming, or
the specific named callee. Do not sum parent and child rows. In particular
the global summary on a second start includes an underflow from other threads
waiting outside the measured interval. The function edges and individual
dump totals do not use that summary. The replay has a mixer thread.

For the comparison, the same Release host objects and same immutable staged
fixtures were used with just the affected translation units rebuilt. This
isolates the changes from an unrelated movement update and avoids mixing
cooks. The baseline includes the accepted timers at 833a842d. Source changes
require fresh boot and collision cooks for normal builds. Timings use three
uninstrumented runs per variant. Each number is the median of the three
sums across 15 ticks. Different columns need not sum to the total.

## Checking state

With a GCC/Ninja host build and the same staged environment variables,
run `python3 tools/stream_identity.py BUILD --save BASELINE` in the baseline
checkout, then `python3 tools/stream_identity.py BUILD --compare BASELINE`
in the candidate. Keep the baseline outside the repository. When testing
an older revision, invoke the new tool by absolute path. It instruments
private copies of the VM dispatch and story tick translation units inside
BUILD without changing the engine or the test inputs. Each test must return
success and reach the exact expected sequence of membership frames.

The output includes slot, VM creation and actor counts and three 64-bit
digests per tick.

* VM call and call_function dispatches in order, keyed by function ID and
  receiver slot or runtime name and class. The sequence is cumulative.
* Linker slots and VM-created objects in order, reflected property values
  including nested arrays, script bytes, state frames, import and export
  bindings and recycled slot order. References use slot and creation order
  instead of addresses.
* Ordered world actors, membership notifications and recorded actions.

These checks do not cover every byte of native state, graphics or sound.
Runtime receivers with identical class and name share a callback label.
The host test assertions and the input sequences remain unchanged.
Two baseline captures matched. Corrupting any one of the three digests in
a replay capture independently made the comparison return failure.

## Results

Callgrind on the same staged R1 departure and Avenue arrival, in millions
of inclusive instructions, rounded to the nearest million.

| Variant | Departure | Arrival | Both | Specific change |
|---|---:|---:|---:|---|
| Baseline | 2182 | 1972 | 4154 | field_split 1422, linker GC 404, StreamInstancer::ensure 1054, lowered_path 147 |
| 26b2c836 | 1453 | 1969 | 3422 | field_split 692 |
| 3b838225 | 1431 | 1970 | 3401 | collect_unloaded_packages 403 to 382 |
| 87ebf9f3 | 1430 | 1763 | 3193 | StreamInstancer::ensure 1051 to 844 |
| 001b1cf2 | 1432 | 1720 | 3151 | lowered_path 147 to 104 |

The combined instruction count fell 24.1%, equivalent to a factor of 1.32
by that measure. The target was 5. The largest saving came from excluding
scalar data while validating detach. The three metadata traversals are still
necessary with this approach. Bytecode validation still accounts for about
241 million instructions. On arrival, component tag parsing and retries
under parse_list cost about 630 million and retaining animations about
293 million, including compression. They remain synchronous.

| Three runs, total ms over all 15 ticks | Unload | GC | Instantiate | Link | Whole ticks |
|---|---:|---:|---:|---:|---:|
| Baseline | 2296 | 2100 | 1529 | 643 | 7531 |
| Reference layouts | 1924 | 2197 | 1573 | 549 | 6885 |
| Class destructors | 2171 | 2575 | 1586 | 573 | 8171 |
| Default copies | 1037 | 1005 | 721 | 584 | 3920 |
| Bulk path folding | 880 | 798 | 746 | 288 | 3087 |

The machine was much quieter by the last two variants. These independent
medians exaggerate the improvement, especially between GC and default
copies. A second comparison alternated original and final binaries on
only the nine-tick zone replay. For the two ticks profiled above,
the three original sums were 821, 1443 and 1482 ms, and the final sums
were 943, 1039 and 1092 ms. The two distributions overlap. All versions
matched the baseline digests. Deliberately losing packed boolean defaults
failed the staged collision identity check during setup.

None of this bounds the game thread's longest slice. There is still a full
departure or arrival in one game update. No device gain has been measured.

## Why a 464-object drop still costs a full collection

The owner reported 802 ms leaving the film for E3, including 717 ms in GC,
then 1543 ms on arrival two ticks later. The arrival comprised 303 read,
33 decompress, 386 link, 576 instantiate, 93 collision, 55 BeginPlay,
62 Kismet and 35 other ms. The reported GC is 89% of that departure.
These are device observations before this lane's optimizations. No
hardware cache counters or before/after device measurements are available.
The earlier 403 M to 382 M instruction result is for the much larger
R1 drop at f754. It measures the linker portion across multiple collections.

I isolated Streaming::collect at f4198 of the staged Office replay for
the single Escape_Off_CS drop (#1449). Callgrind starts immediately before
the GC timer and dumps immediately after collect_unloaded_packages returns.
The pre-change translation units and the candidate used the same staged
inputs and header revision for this profiling experiment. Both runs passed.
The pre-collection counts were identical. The measured interval starts
with cold simulated caches in each run. I used separate 32 KiB four-way
instruction and data caches, a unified 1 MiB eight-way last level and
64-byte lines throughout. This is a sensitivity experiment on x86-64.
The counts cannot be converted into Vita stalls or bandwidth.

| One Office film collection | Before | After |
|---|---:|---:|
| Whole collection instructions | 77,644,885 | 77,937,660 |
| Linker instructions | 74,831,265 | 75,115,445 |
| ReferenceCleaner::clear inclusive instructions | 42,285,079 | 42,542,437 |
| PathIndex::remove inclusive instructions | 12,649,331 | 12,640,395 |
| Simulated D1 read / write misses | 2,156,306 / 52,995 | 2,161,798 / 52,599 |
| Simulated last-level data read / write misses | 1,746,687 / 36,840 | 1,749,180 / 38,995 |

The candidate did 0.38% more instructions and missed the simulated last
level on 0.26% more data accesses in this comparison. There is no evidence
of improvement here. Roughly 109 MiB of last-level data line fills in
either run illustrate the working-set problem. This excludes instruction
fetches, writebacks and external I/O. It is not a measurement of bus traffic.

Both runs removed 464 objects (0.30% of 156,407 live linker objects).
The VM's final set was the same size as the input. One collection incurred
all of the following work.

1. PathIndex::remove walked 121,133 entries and repaired the open-addressed
   slot table. It must preserve duplicate candidate order.
2. Three passes over 156,408 slots classified removals and cleared references,
   checked surviving code and defaults, then grouped recycled IDs in serial
   order. There were 100,495 buffers before the drop, 52,253 fields and
   14,488 class/state/function/struct candidates for bytecode inspection.
   Empty scripts still have to be classified.
3. Package bindings were checked across packages representing 8,119 imports
   and 156,047 export records. VM references can point to already released
   storage, so pointer identity must be safe to test without dereferencing it.
4. Two passes over 156,407 ownership entries destroyed property buffers
   and compacted the owning vector. The old struct_destroy cost under
   0.45 M instructions here. Caching destructors attacks only that small
   term, while the 42.5 M reference walk and 12.6 M path walk remain.

A substantial reduction needs less work proportional to the surviving world.
One possible direction is a per-provider index of incoming references,
including imports, archetypes, outers, script operands and class defaults,
plus dirty owner sets for runtime writes. Index array owners and rescan them
when mutated. Pointers into array payloads go stale on resize. All native
writes, VM stores, delegate changes, relinks and mutations in Destroyed
would need coverage or a conservative scan fallback. Store package-local
path handles and live slots so removal can repair only affected probe
clusters and preserve duplicate order. Reclaim objects through their owner
lists and recycle slots in the existing order. Validate against the full
collector on each drop before trusting such an index. Measure index bytes
and write costs as well as collections. This is a design constraint for
the GC lane. No extra collection changes are made here.

## Final host checks

The Mac full suite reported 1104 pass, 467 skip, 49 absent and 5 fail out
of 1625 names. All 1624 names shared with the supplied Mac baseline had
the same verdict. The additional scene-storage case passed. The failures
were me_controls_30fps_sp00_intro_and_gap, me_fall_death_sp00_first_gap,
me_sp01_vita_rooftop_escape_after_intro, me_walking_sp00_plank_edge_and_railings
and me_walking_sp00_sloped_roof. The 30 Hz, 60 Hz and cold E3 campaign
traversals passed. The full suite used the owner's shared stage, which
falls back to source for some old cook identities. All three adapter
replays also passed on a new private Mac boot and collision cook with
24/24 initial AMB1 hits. The longest of those 15 owner ticks was the
R1 drop, 125.475 ms. GC at the Office film drop was 8.064 ms out of
9.714 ms. The following Office connector arrival took 17.685 ms.

## B4 departure contract for collection

With a nonzero stream allowance, each loaded member incurs **one collection
on its clear tick**. This includes the collection inside field detach for a
field-bearing member. There is no batch sweep on hide, on arming, or on
Finished. This does not change the existing Continue path. In the first
flag-on Mac replay the clear ticks were as follows.

| Action | Collections | First to last clear, inclusive |
|---|---:|---|
| 1442 | 7 | f579 to f645, stride 11 |
| 1449 | 1 | f4198 |
| 1440 | 7 | f4422 to f4488, stride 11 |
| 1451 | 3 | f332 to f354, stride 11 |
| 1450 | 1 | f392 |
| 1446 | 13 | f754 to f886, stride 11 |
| 1439 | 8 | f932 to f1009, stride 11 |

The through-film replay still had Off_LW. The PC cold Office_AfterCS
tape dropped six members. Count the resident members, not the action's
array length. The 1442 counter was 5 at f646, reached 0 at f651 and
activated 1443 on that frame. The load half of the overlap still used
synchronous publication in this first measurement.

### Logical clears cannot be held across gameplay ticks

A diagnostic build at b8776e5d examined the linker after world removal
and descriptor clearing but before collection. At f579, 9,507 outgoing
exports were still reachable at their exact path and three reflected
references in surviving exports still pointed into the removal set. One
was on the Taser content class default. A grouped clear at f645 would
leave them available for 66 frames. A separate probe after instancing
found no forward references to later incoming siblings in the three
replays' imports, classes, outers, archetypes or reflected property
buffers. This is a measurement of these packages only.

Action 1446 is a regression case for any replacement collection API.
Both f820 (R1_Spt) and f853 (R1-R2_Slc) perform field detach and collect
inside the call. These are two of thirteen clears. Each must invalidate
paths, references and the descriptor on its own tick. Only physical
storage can wait for one subsequent group purge. Streaming::clear_member
is the integration point. Keep slicing disabled in play until the cost
of a complete logical clear has been measured on the device.


## B4 live loading and display ownership

The default allowance is zero. On the host, set AMR_STREAM_UNITS to a
positive integer before boot. On the device the equivalent file is
stream-units.txt in the root passed to Session::prepare (E0 for a Flight
story). Delete it or write 0 to return to the original schedule. The test
value 8192 is a number of records, not a time target. No device calibration
has taken place.

A staged session uses the normal package worker and the exact UPK selected
by the adapter. The ordinary worker path prepares tag headers and rejects
packages with fields. It also waits on take and leaves all semantic work to
the owner. The new job reads raw bodies, including fields, using its own
name table. The owner relocates names, registers shells, resolves imports
against the existing world, links and instantiates a private package. Each
name, table row or export visit costs one unit. A host simulation stops
simulated time at the first read barrier for repeatability. A device polls
the worker. Direct tests with only a loader function still load on the owner.

| Resource | Before admission | After both halves agree |
|---|---|---|
| Name table | Names can be interned. No new object is findable. | Export indices and predicted object slots are verified on transfer. |
| Linker and path lookup | The private linker owns new objects, bindings and paths. Live providers are borrowed. | Transfer the whole package, expose LoadedLevel and keep the descriptor hidden. |
| Actor arrays and iterators | No world adoption, no visits from actor iteration. | Capture input arrays in groups of up to 50 actors. Adopt in actor order and run the two startup passes without yielding between them. |
| Navigation and collision | Keep navigation private. No collision hook runs. | Prepare collision before actor startup. Install navigation on adoption. |
| Kismet and visibility | No sequence registration or membership notification. | Register events after startup, then set visibility and notify. A revoked request cannot flash visible. |

A demand uses the chapter gate's canonical package name. The display binds
the gate before the first live demand and keeps it alive until after the
story. Streaming::owns_display_ticket covers private reads and all resident
tickets. The display can service a request immediately, then mark it ready.
The game thread marks its half ready, waits for the display and publishes
the ticket once. A ticket can stay published while its descriptor is
hidden. Only the game thread cancels private demand or releases a published
ticket on clear or teardown. A failed read aborts the session and includes
the package in the exception. There is no automatic timeout for slow IO.
Forced drains and initial restore use the existing synchronous loader.

The stream slice lines give the frame, package, step, unit count and
elapsed microseconds. A private slice is labelled by its first phase.
Integration and publication lines include their child operations, so never
add both to a time total. Whole table transfers, detached field reattachment,
collision preparation, both startup passes, sequence registration and
individual clears can exceed the remaining allowance. A display_ms line
reports a completed wait at the gate. It cannot measure GPU time.

### Verification after the death reload merge

The baseline for the off path is 4c50ff62. The Office death reload adds one
frame-zero membership change to the original 15 observations. Retain all
16 when comparing the control and candidate with tools/stream_identity.py.
On Apple Silicon run python3 -B tools/stream_instructions.py BUILD in the
same staged environment. The private executable reads the process retired
instruction counter around Session::tick, Streaming::update_streaming and
Streaming::clear_member. These intervals nest. Worker activity counts if
it overlaps the interval. Frame-zero drains are excluded from live streaming
samples, but the enclosing story tick still includes a death reload.


The Mac control and candidate agreed on all 16 reflected graphs, all 16
actor and membership digests and 14 of 16 cumulative dispatch digests.
The lift's two dispatch digests also changed on repeating the same
4c50ff62 control executable with the same files. Individual dispatch
records show the first change at call 133,059 on the f579 departure.
The preceding receiver was Emitter_14. Three runs next called
Engine.Actor.Destroyed (function 1672) on CrowdAgent_93, CrowdAgent_92,
then CrowdAgent_93. Kismet::remove_level iterates a pointer hash set of
crowd actions. kill_agents drains each SpawnedList in reverse order.
Group order changed with allocation addresses. This is a real callback
order difference. Keep the strict dispatch probe.

The initial Apple Silicon count at 8192 units was 607,851,965 instructions
in the largest live streaming update, compared with 1,880,195,115 at zero
units. The sliced peak was the departure of Escape_St1_Spt at f1198.
Of these 478,765,615 were in the clear. The control peak was f581 on the
lift. These are preliminary measurements before changing the overlap
boundary and extending the idle input to cover the successor action.
The results give no evidence for a 5 ms device bound.

The merged host tests also cover private cancellation, display backpressure,
revocation during integration, hidden residency, an unreadable package,
teardown during IO, death and Continue. The three shuffled passes of
me_campaign_slice_random_order each ended with 134,231 objects, 112,030
paths, 37,831 names and 92,700,030 bytes in Linker::memory_report. These
are three ordinary sublevels in one session, not a whole chapter heap test.
