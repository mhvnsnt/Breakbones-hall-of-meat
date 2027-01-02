# Flight streaming observations, 22 December 2026

Baseline ffd65c4f plus the owner timers. The scheduler is unchanged. The longest
streaming tick in the three standard adapter replays is 991.191 ms on departure
from R1. A separate delayed control reached 2892.045 ms at that departure. The first
Office measurement was 622.382 ms on a standalone adapter probe. The checked-in
lift replay repeated the same event at frame 581 in 767.446 ms. These are individual
wall-clock samples under concurrent build load. They do not predict device costs.

## Exclusive owner samples

Each row is one Session::tick in microseconds on the host. Frames restart in
each test. Read the rows in execution order within each test. A departure can
occupy its own frame. Units are integers so each row sums exactly.
[Phase definitions and scene clock](ACTIVATION_TIMERS.md).

| Work | Frame | Read | Decompress | Link | Instantiate | Collision | BeginPlay | Kismet | Unload | GC | Other | Total |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Intro drop | 579 | 0 | 0 | 0 | 0 | 0 | 0 | 2015 | 169646 | 280185 | 14986 | 466832 |
| Office | 581 | 17578 | 29623 | 191848 | 412440 | 61692 | 7357 | 15543 | 0 | 0 | 31365 | 767446 |
| Film drop | 4198 | 0 | 0 | 0 | 0 | 0 | 0 | 3820 | 3051 | 67821 | 1783 | 76475 |
| Office connector | 4200 | 596 | 5051 | 24380 | 31273 | 5529 | 2607 | 7606 | 0 | 0 | 11173 | 88215 |
| Office drop | 4418 | 11681 | 0 | 0 | 0 | 0 | 0 | 311 | 396669 | 406771 | 5101 | 820533 |
| R1 | 4420 | 9891 | 10024 | 71857 | 217136 | 35647 | 11902 | 14276 | 0 | 0 | 9591 | 380324 |
| Office bridge drop | 332 | 0 | 0 | 0 | 0 | 0 | 0 | 700 | 33482 | 103549 | 14218 | 151949 |
| R1?R2 | 364 | 1958 | 4351 | 25748 | 57019 | 10060 | 2176 | 1166 | 0 | 0 | 4491 | 106969 |
| Music | 366 | 101 | 42 | 264 | 3039 | 772 | 124 | 600 | 0 | 0 | 2354 | 7296 |
| Chase connector drop | 392 | 1212 | 0 | 0 | 0 | 0 | 0 | 624 | 189812 | 62198 | 8349 | 262195 |
| R1 drop | 754 | 5455 | 0 | 0 | 0 | 0 | 0 | 307 | 561900 | 419052 | 4477 | 991191 |
| Avenue | 756 | 7806 | 13944 | 82478 | 252665 | 29198 | 5629 | 10070 | 0 | 0 | 6755 | 408545 |
| Plaza bridge | 758 | 926 | 4542 | 46263 | 80084 | 21896 | 1356 | 2081 | 0 | 0 | 4404 | 161552 |
| Avenue drop | 932 | 3837 | 0 | 0 | 0 | 0 | 0 | 608 | 422824 | 461008 | 5231 | 893508 |
| Plaza | 934 | 4811 | 11070 | 61918 | 205824 | 30442 | 6351 | 15259 | 0 | 0 | 11035 | 346710 |

The first two rows use `me_flight_lift_arrival_accounting`, the next four use
`me_sp01_vita_flight_pope_exit_and_direct_restore` after Continue at Office,
and the remaining nine use `me_flight_story_streams_each_zone_from_the_one_before`
after Continue at After_Office. These runs use the host Vita adapter at 30 Hz,
FRA, fresh boot and collision cooks for E0 and E2 through E8, and the staged
scene, character and audio fixtures. Scene reload is outside this clock.
The independent campaign traversal builds scratch images without the staged
source index and hashes full packages. Its 30 Hz Office tick took 2065.971 ms,
including 1272.101 ms in collision. Keep those runs separate.

## Where the retail requests come from

I read the persistent package with `tools/me_sp01_graph.py` and checked all
15 multi-level actions, their input pins and delays. IDs below are one-based
exports of Escape_p unless qualified. The directory uses WorldInfo #3499,
with the R1_LW alias #1132 referring to #1133. The only streaming volume
#1142 is disabled. The numbered touch volumes below send Kismet events.
E1 is the alternate ChaseFlyby start. No sequential E0 to E1 transition occurs.

The deadline is the first visible batch in the existing replay, or the actual
drop when no new level is needed. The first available marker is for speculative
private data only. It grants no permission to change paths, flags or actors.
The right column measures from the actual load action to visibility. At 30 Hz
one frame is 33.3 ms of simulation time. There is no measured
minimum traversal time in these fixtures.

| Exchange | Retail trigger and actions in dependency order | Earliest observed marker to deadline | Demand to visibility |
|---|---|---|---|
| E0 to E2 | Intro-Off_Spt #2922, #2730 Finished, #2692, Intro_Elevator_Checkpoint #1504, #1433, #1474, drop #1442, load #1443 | after_intro_flight and button f513 to f581, 2.267 s. From #1433 f548, 1.100 s | f580 to 581 |
| E2 to E3 | Off_CS #441 starts the film. #371 Completed sends #363 Office_Checkpoint_Event, #1432, drop #1449, load #1448 | Office f0 to f4200, 140.000 s. Placement at the film trigger after f255 leaves 131.500 s | f4199 to 4200 |
| E3 to E4 | #2210, #1513, #1428, drop #1440, load #1441 | Office_AfterCS reload hooks f4356 to f4420, 2.133 s. Placement after f4415 leaves 0.167 s | f4419 to 4420 |
| E4 to E5 | #2284, #1521, drop #1450 after 12 s. #1464 is on a parallel pin | After_Office f0 to f392, 13.067 s. Chase f31 to drop, 12.033 s | Drop only |
| R1 to R1?R2 | #2214, #1515, #1434, drop #1451, load #1452 with 1 s input delay | Chase f31 to f364, 11.100 s. Soft landing f331 leaves 1.100 s | f363 to 364 |
| Music | #1452 Finished, #1444 loads Edge_SL01_Mus | Same transition, Chase f31 to f366, 11.167 s | f365 to 366 |
| E6 to E7 | Avenue_Stream_Event #1505, #1437, #1423 (variable #1587 gives 4 s), drop #1446, load #1445 | Soft landing f331 to f756, 14.167 s. Prior music ready f366 leaves 13.000 s. Elevator #1472 f631 leaves 4.167 s | f755 to 756 |
| Plaza bridge | #1445 Finished, #1427, load #1447 | Same transition, elevator f631 to f758, 4.233 s | f757 to 758 |
| E7 to E8 | #2216, #1525, #1430, drop #1439, load #1438 | Avenue #1468 f757 to f934, 5.900 s. Prior batch complete f758 leaves 5.867 s. Tunnels f931 leaves 0.100 s | f933 to 934 |

These are private prefetch opportunities for one transition at a time.
When a previous transition is still preparing, use the later completion
marker. In particular #1444 belongs with #1452, and #1447 with #1445.
The #1450 drop has no incoming payload. Where the route skips an earlier
checkpoint, the table gives the earliest marker actually reached in that
replay. A Continue or respawn invalidates the previous lead time.

The lift campaign traversal at 60 Hz recorded f1024 to f1155 (2.183 s).
The lift opens on the second impulse to bridge #2715, after both the ride
and Office_Streamed. The 30 Hz replay had the load at f581 and join at f727.
The Office replay moves the pawn and includes death and a retry. The later
test injects touches and a remote event separated by 300 idle ticks. Thus it
crosses #2214 **before** the delayed #1450 fires. The connector is still
resident for the R1?R2 arrival. An implementation which requires E5 before
it can request R1?R2 would lose this case. In the late replay, the
extra music package stays loaded into Plaza (17 live maps versus 16 on
restore). A checkpoint set alone cannot describe this route.

I also ran a temporary control with 390 idle ticks after #2284, checking that
the connector was gone before #2214. It passed. #1450 ran at f391 and the
connector left at f392 (449.503 ms). #2214 was injected after f420 and R1?R2
appeared at f454 (388.277 ms). This matches the sequence of the console run.
The checked-in replay still uses 300 ticks. Later on that same control run
the R1 departure at f844 took 2892.045 ms (112.558 read, 4.701 Kismet,
1543.376 unload, 1224.374 GC, 7.036 other). That is the longest tick observed
across the staged runs. Machine load varied, so these two runs do not
isolate the performance effect of the input timing.

## Console evidence before this change

Build 36b2457a, private log `pt4-astra/devices/wave7-props/owner-play-1222b/session.log`.
The frame column is the world frame inferred from the cumulative action report.
The displayed frame resets at a scene reload. Intervals use the first and specified
displayed frame timestamps in the same cadence block. They exclude the arrival
tick and exclude time before the first presented frame. They are wall time.

| Swap | Scene / world frame | Arrival ms | Stream actions ms | Outside actions ms | Time from first display to checkpoint |
|---|---|---:|---:|---:|---|
| E3 to E4 | 1499 / 1499 | 9352.012 | 9238.776 | 113.236 | Office_AfterCS to After_Office f1496, 53.287 s |
| E4 to E5 | 1750 / 3249 | 4908.384 | 4831.856 | 76.528 | After_Office to Chase f1390, 52.002 s |
| E5 to E6 | 1409 / 4658 | 2368.983 | 2318.445 | 50.538 | Chase to Chase_SoftLanding f1375, 46.263 s |

- f1497 spent 9736.575 ms in departure actions. Its two logged collections
  totalled 2110.114 ms, of which 1901.936 ms were linker time. f1499 recorded
  155.350 ms actor adoption and 192.691 ms BeginPlay across seven levels.
- f3249 was a hide and drop of a field-bearing connector. There is no ordinary
  collection row for that path. Its entire cost cannot be attributed to GC.
  The last display before it was 12.212 s after the Chase checkpoint display.
- f4625 spent 1573.449 ms in departure actions, including 1202.514 ms GC
  (1042.580 ms linker). f4658 recorded 42.287 ms actor adoption and 38.325 ms
  BeginPlay. The console log ends before the next elevator.
- The old registration counter is sampled before batch registration. Neither
  the remaining time nor the repeated startup rows can recover missing phases.

## Why the scheduler is unchanged

The existing worker is enabled in the scenario harness. The story adapter uses
a per-package file map and synchronous batch tickets. Its Kismet load actions
usually leave just one update before publication. A depth-one worker started
there cannot cover the full batch. In a direct host probe of AsyncPackageLoader
on expanded packages, Escape_Off succeeded. All seven following inputs returned
`stage2 requires instance-only level packages: Class` from Package::prepare_tags.

| Exchange | Packages with fields |
|---|---|
| Office | Escape_Off_Spt |
| Office connector | Escape_Off-R1_Spt |
| R1 | Escape_R1_Spt |
| R1?R2 | Escape_R1-R2_Slc |
| Avenue and bridge | Escape_St1_Spt, Escape_St1-Plaza_Spt |
| Plaza | Escape_Plaza_Spt |

The batch first registers every provider. For example, Office #1093 and #1106
precede #1092 in WorldInfo and need its fields in the collision identity.
Registration mutates live paths and recycles object IDs. Binding can replace
a synthesized import with a real export. Linker::build_function_tables writes
existing state and class maps while the VM reads them. Unload also invalidates
imports and recycles IDs. The private worker has no safe representation of
this graph. Removing its field guard or passing it the live Linker would
violate its ownership contract. A private relocation plan would need a stable
snapshot of providers, validation after departure and an owner publication step.

There is also a script ordering conflict. The PC audit in
`pt4-astra/campaign-w3-flight-blueprint.md` section 3 describes the shared
unload counter at 0x01FFD670 in Update 0x00E08A10, specifically 0x00E08AB5
through 0x00E08B48. It counts visits after initialization to five. Kismet
in this port finishes as soon as the requested state is reached. The 30 Hz
trace has #1442 at f578, unload at f579 and #1443 at f580. Five visits cannot
be translated into five frames without a PC trace of the updates. #1449
also fans out to #1448 and #1403 on the same output, and #1439 to #1438 and
#1418. The graph establishes dependency but cannot prove relative callback
execution. The [per-level startup evidence](engine/rule-begin-play-per-level.md)
is for Alice. In the story batch all actor routes run before any new sequence
registration. No available Flight PC trace orders these callbacks against
each other, the shared counter, visibility and interleaved actor ticks.
The Office captures are still images.

Before changing scheduling, record a PC run with world tick, action ID, pin,
update visit, Finished, actor startup, LevelLoaded and visibility for these
exchanges, including both sides of the #1450 overlap. A single speculative
transition must be cancellable. A restore must retire outgoing levels before
admitting replacements. No overlapping full restore sets were tested here.

## Reproduction

Use a fresh cook after the core revision changes. Configure ME_SP01_DATA,
ME_CAMPAIGN_PLAIN and ME_FLIGHT_STAGE as for the campaign tests. Set
AMR_TRACE_ARRIVALS=1 and run each of the three named adapter cases and
`me_campaign_traverse_30` and `me_campaign_traverse_60` separately. The trace
prints input markers, persistent action frames, level membership and owner
times. For hardware use the deployment flow, record Start to Plaza without
restarting and retain the complete log and frame probe. Compare the cadence
and run `python tools/arrival_timing.py session.log` on the instrumented log.
There is no scheduling flag or display change in this measurement build.
