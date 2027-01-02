# Script order on repeated runs

## Control and scope

The same 4c50ff62 Apple Silicon executable ran the staged lift three times.
Through VM dispatch 133,058, Engine.Actor.Destroyed on Emitter_14, the
records agreed. Dispatch 133,059 at f579 was Engine.Actor.Destroyed (function
1672) on Escape_Intro_LW's CrowdAgent_93, then _92, then _93. The groups of
calls moved. The total calls, all 16 reflected graphs and all 16 actor
digests stayed equal. The lift accounted for both differing cumulative call
digests. The extra checkpoint at frame zero is the Office death reload.

The independent variable was the order of the pointer buckets in
Kismet::crowds_. The PC observations in the Flight streaming tapes do not
give the order of callbacks between spawners. The native action at
0x00fbd320 drains a spawner's list from the end. Keep that inner order.
For the outer order this runtime uses first activation since the previous
reset or removal. This is a choice, not a PC measurement.

## What the PC evidence establishes

| Situation | Evidence and choice |
|---|---|
| UnTouch and simultaneous volume exits | The PC entry for SeqEvent_Touch.CheckUnTouchActivate at 0x00e069d0 processes one event. The Flight blueprint appendix and the Pope exit audit at f300 show individual touch outputs. Neither shows which of several departing pairs the PC takes first, or whether the pawn's Touching array drives that walk. We choose live rank for stale pairs, simultaneous volume departures, removed pairs and checkpoint snapshots. Ordinary overlap candidates still follow actor order. The separate SetCollision(false) path already walks Touching in array order with a membership recheck. That path does not prove a PC order for the other three paths. |
| Matinee abort, skip and level removal | The recordings do not establish an order among simultaneous plays. We choose live rank for play keys and first authored track reference for cast and rig ties, followed by attached children in world actor order. Preserve parent-before-child placement. |
| Kismet abort | The latent AbortFor reference in KISMET.md identifies the operation on one action. It gives no PC order between sequences. We choose the runtime's sequence order, then the existing active list order. |
| Crowd and dummy cleanup | PC 0x00fbd320 gives reverse SpawnedList order within a group. First activation between groups and for dummy actions is our choice. |
| AnimTree and audio | Traversal order for sequence updates, first contribution for trace weights and live rank for ambiguous runtime and component matches are our choices. No recording distinguishes those ties. |

The Flight evidence names refer to the private campaign-w3-flight-blueprint
and pope-exit-and-1to1-visual-audit reports. Trigger order matters for
one-shot actions. A Matinee abort may also send an output. Repeatability
does not establish PC parity for any tie labelled as our choice.

## Observable walks

The audit covers runtime code under src/core and the Vita adapters. It
includes address sorts and the places where pointer pairs hide inside a
key alias. For a live snapshot, Vm::object_order gives a linked object
its current slot. A runtime object follows linked objects in the VM's
creation order. Compaction retains relative order. Never use this rank as
a persistent key. Recompute it only for ties or infrequent snapshots.

| Site | Effect and order |
|---|---|
| Kismet checkpoint_restore and remove_level | release_dummy can stop firing and destroy inventory. kill_agents destroys live pawns. Both lists now preserve first activation, with a snapshot for callbacks. |
| Kismet abort_for | Deactivated can fire an output. Use the same sequence list as tick_sequences and checkpoint capture. The list of active operations within a sequence already has order. |
| Collision g_touching and g_volumes | PawnContacts is serialized and restored into Touching. Sort both lists by live rank. For pairs leaving the broad phase, choose the next live departure again after each UnTouch. Sort simultaneous volume departures before ActorLeavingVolume and PhysicsVolumeChange. On removal, snapshot affected pairs ordered by pawn then partner. Preserve the two passes, including changes to volumes by UnTouch. |
| Matinee plays_ | An abort can send InterpolationFinished and a seek can activate tracks. Snapshot play keys by live rank. Stop sounds on removal in the same order. |
| Matinee cast channels and actors_ | Registration, shared rigs and child placement use first target encounter in export, group and track order. This includes movement-only targets outside the world actor list. Attached children follow in world actor order. Preserve the existing parent-before-child chain. Keep a separate list of stable map values. Erase it before freeing those values. |
| AnimTree | Two explicit address sorts survived an earlier conversion from maps. Advance sequences in node traversal order. Combine trace weights in first contribution order to fix floating point rounding. If a node is shared and has no explicit component, resolve the lowest-ranked matching runtime. |
| Audio components_ | If several pooled components match the same cue and owner, choose by live rank. An owner may have been cleared. |

## Other walks and indexes checked

The following groups cover the remaining pointer and unordered containers
in the runtime at ae11bf2d. The distinction that matters is whether one
iteration can affect a later result. In particular, membership tests are
safe even when the code walking the input invokes script.

| Area | Why the remaining containers can keep their storage |
|---|---|
| World, VM and movement | World::remove_level sends events from the actors_ snapshot. Removal sets erase movement, melee, turret, feedback, owner, volume and visibility records. Component detach filters its owner's array without dispatch. Removing several preserves survivor order. Skeletal attachment cleanup writes only the selected component. Spawned controllers extend a set. Class slot caches append a slot independently per class. State invalidation and native unregistration clear each object independently. Runtime destruction walks created_ and listeners have registration order. Layout, property, literal and native caches are keyed lookups. |
| Collision and navigation | Existing touch candidates join a sorted, unique list of actor slots. Normal contacts and equal-priority volume selection use actor order. Reset and forget only erase reciprocal entries. Class and shape caches are lookups. Map, level and mesh caches, visited-package sets and collection components are lookup or deduplication aids. Geometry is emitted by source traversal. The navigation footer tests for existence of its final export. Starts are chosen in actor order. Path verification copies and restores disjoint node buffers. |
| Kismet, UI and camera | Sequence and active maps also count or prune. Actual ticks use schedule_. Touch, UI, checkpoint, class and movie tables are per-key indexes. Movie teardown tests the single bink_owner_. The subtitle and delayed queues are vectors. Spent touches are membership checks. Camera presets and UI movie IDs are cleared per key. UI advancement walks tick_ids_. |
| Matinee, animation and sound | Base children, tracks and group names select ordered vectors or queues. Removing actor links just clears matching pointers. Channel erasure leaves surviving values unchanged. Rig drop uses independent pointer equality checks. AnimTree runtime, mesh, socket, sequence and binding eviction is independent. Dependency selection unions assets and sorts exports. Legacy clip preload fills separate cache entries. Audio cue and component cleanup is independent. Live sound bindings use numeric instance IDs. Wave, cue and node sets in audio_data are indexes. |
| Linker and ingestion | Package roots have unique folded keys. Path registration then visits exports in link order. Function maps, metadata pins and dependencies compute reachability, not callback order. The first diagnostic for malformed input can differ. The detach and collection sets identify objects. Slot recycling uses the object table. Property cleaning operates on a supplied buffer. Prepared tag relocation rewrites each name independently. Native export sizes are integer sums. Layout, default, export-kind, instancing, class and field memo tables only answer queries. Config inheritance captures independent properties and assigns each property's own bits. |
| Game and AI | Story restore consumes a wanted set in descriptor order. Mesh, template and animation membership sets suppress repeat work. Parkour roots, swing and tilt state are indexed by owner. Runner vision filters members inside each group in vector order. Checkpoint paths are sorted before storage. Kynapse entity cleanup erases only. Sphinx images cache by package, entities update in a vector and the destroyed set is a membership test. The compiler compares complete equal-range contents before reusing a range. |
| Particles and materials | Record, template, clip, trail, stream and owner lookup maps serve serially indexed records. Removal purges those keys. Random draws occur in emitter and module order. Visual components are keyed by serial. Material traversal uses a visited set. |
| Adapter and host | The staged adapter uses a seen set. Combat visual lookup checks kind and the complete outer chain within a hash range. Texture sizes and particle textures are caches. Host cook material and texture sets feed paths or independent files. Native retention combines reason bits by union. Tool summaries, profiler edges, scenario diagnostics and error ordering can differ in presentation. They do not execute script or feed subsequent simulation. |

## Reproduce

Use the host-only stream_identity.py and stream_identity.h from the
streaming branch at 87f736e8 with a Ninja Release test tree. Use the same
staged environment for each process. Build the instrumented executable
once, then call capture on it five times. Compare every line, including
the dispatch count and cumulative dispatch digest. The probe hashes slots,
names and class IDs. Addresses are deliberately excluded.

The test actor_contacts_snapshot_and_departure_follow_object_order restores
contacts in reverse order, including two spawned objects and two volumes.
It checks both the saved arrays and the native callback sequence on removal.

## Results on Apple Silicon

The 0a8e543b Release executable ran five times using a fresh boot and
collision cook. A diagnostic printed the world and first actor pointers at
f579. Both addresses differed on every run. Each process reproduced every
line of the first capture. The lift dispatch hashes at f579 and f581 were
70671f5215aabdff and 75371f48986dc3e7.

Relative to one stored 4c50ff62 capture, all 16 graph and actor digests
and dispatch counts agree. Ten cumulative dispatch digests differ. The
first changed observation in each path is the lift departure, Office
respawn and R1 departure respectively. This comparison includes the
stationary pawn rule from ae11bf2d. It does not isolate a single change.

The contact test and the existing volume test passed. A private VM build
that returned UINT32_MAX minus the linked slot reversed the ranks. The
contact test then failed all three ordering checks for touches, volumes
and the callback log.

### Complete build

The merge of cfed3c5d is 779f7490. The first suite detected that restricting
Matinee bindings to World::actors omitted a target before registration.
The existing missing-clip test failed four assertions. ae475a0d visits
every authored target and then attached children. Both the missing-clip
test and contact test now pass.

The complete build expands the third identity replay to two paths. For
the probe from 87f736e8 keep the first two frame lists. Replace only the
third expected frame list with the following, in order.

    96 98 393 395 423 425 1023 1055 1057 1083 1445 1447 1449 1623 1625
    96 98 393 395 423 425 723 755 757 1145 1147 1149 1323 1325

The first line includes the Chase trigger. The second skips it. With a
fresh Flight stage on ae475a0d, five runs at five different pairs of
world and actor addresses reproduced all 36 observations, including
the dispatch, graph and membership hashes. The lift dispatch hashes
also matched the two values above.
