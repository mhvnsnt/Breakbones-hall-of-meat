# Exclusive world tick profiling and ordered actor queries

The DE host proof lives outside git under `amr-data/de-proof-20261115T200835`.
The base is `d6886a6`. The proof keeps the original Release executable, an
instrumented pre-optimization executable, final executable, raw sampling
profiles, clean frame CSVs, per-component profiles and state witnesses.
The report in the task root supplies the measured tables and artifact paths.

## Measurement contract

`amr_world --tick-csv FILE` retains the existing wall-clock frame timings and
writes them after the loop. It adds no in-loop logging. Use clean runs for
absolute tick cost; do not use the legacy `--profile` cost as a clean tick.
`--exclusive-profile` is independent of that legacy profiler. Every timed
child pauses its parent, including recursively evaluated native arguments and
VM expressions. The totals are disjoint wall time, with instrument overhead
and scheduling included. The game thread owns the collector; it is not a
multi-thread profiler. On the host the clock is monotonic nanoseconds; on the
Vita it is the existing microsecond process wall clock. Re-entrant RAII scopes
restore the parent on unwinding. Counters reset immediately before ticks;
startup and per-frame diagnostic callbacks are outside them. The first 30
activation ticks and later ticks have separate reports. Clock reads are counted.

VM dispatch includes operand evaluation and function/frame setup reached from
the interpreter; engine events and non-VM driver work retain their own zones.
Native families are bound once per immutable function: animation, audio,
sequence, camera, Core, Engine, other/game (in that precedence). Legacy
`--profile` still supplies individual native paths when needed. Actor state
zones include latent polls, Kismet includes its active/delayed actions, and
Matinee is a separate child. A missing category means zero calls, not an
estimated share. Audio includes mix and completion dispatch, inside the same
frame boundary as the ordinary `tick ms` statistic.

The fixed `30` split is not a universal streaming-completion barrier: check the
stream events in each log. The present synchronous W1 requests activate on
frame 2. Neither host timings nor a fixed host/device multiplier qualify a
console budget. Sampling profiles corroborate CPU hot paths without the
per-expression instrumentation overhead. Other host jobs can inflate wall
means and tails; preserve raw CSVs and compare alternating pairs.

`tools/de_tick_bench.py --before ... --after ... --packages ... --w1-packages ...
--coalesced ... --out ...` alternates clean 900-tick runs and retains all frame
CSVs and distributions. Profiling and state witnesses are separate runs.

## Algorithm changes and invariants

| Code | Removed work | Preserved behavior |
|---|---|---|
| `World::next_actor_of_class`, actor iterator/controller natives | An O(all actors) class scan per native invocation; now build ordered matching slots once per class/membership epoch, then lower-bound the original cursor | Yield order, live/bStatic/Player/Pawn checks and erase/append cursor semantics; direct property writes are never cached |
| `animtree_world_tick` | Full actor ancestry scan every frame; now visits the Pawn class index | Possession/Mesh/template checks, component deduplication, tick/pose/notifies; class binding belongs to this World rather than a stale process-static pointer |
| `Streaming::write_flags` | Seven string/name/property lookups per descriptor per tick, plus two name-to-state hash lookups | The same values are rewritten each tick at already-bound Engine.LevelStreaming offsets |
| `CollisionGeometry::append_level` | Temporary per-level BVH built and discarded; resident BVH rebuilt even when an appended level contains no geometry | Nonempty merged vertices/groups/triangles and final BVH construction/query order are unchanged; empty append leaves the resident structure untouched |

Every adopt/spawn/destroy/unload invalidates the class index. The index contains
positions rather than a snapshot, so a foreach body that mutates membership
continues at the same full-list cursor as before. Tests compare it with a
manual scan across membership/property changes. Collision tests retain hit
fraction, triangle and resident byte count across an empty append.

Remaining scaling is real work: `tick_actor_collision`/actor traces scan actor
candidates for each pawn/query (O(pawns × actors), no actor spatial index);
`CollisionGeometry::trace_node` traverses the triangle BVH, so W1's 2.39 million
triangles are an additional dimension beyond actor/script counts;
`Kismet::process_impulses` scans authored sequence/link objects;
`apply_volume_coverage` tests every streaming volume/plane; `build_pose` evaluates
the possessed pawn's full tree. Nonempty streaming appends still rebuild the
combined BVH. Splitting it into per-level trees would change first-hit tie
ordering (`tt >= best` in `trace_node`) and needs a separate collision oracle.
No AOT, worker thread, tick LOD, gameplay arithmetic or scheduling changes ship.

## Parity witness and limits

`--state-hash FILE` hashes every instantiated UObject's linked property values,
including nested structs/arrays, delegates/interfaces and object references as
stable object IDs, plus ordered actor membership, world time and state-frame
state/node/code offset/epoch/stack/latent-presence. It excludes capacities,
padding and addresses. It is deliberately outside the timed frame. This is a
host-to-host witness, not a cross-pointer-width save format. Native-private
queues, audio cursors and captured latent closure contents are not serialized;
matching future property/state outcomes and the unchanged algorithm operations
are complementary evidence, not a general save/load proof.

The existing paced 900-frame raw-bit reference remains the movement oracle.
Units, all seven required-data CTest targets, script determinism, the size_t
format guard and the Release Vita link are required before staging a session.
See `tools/console/README.md` for the headless template and offline make-session
path; clean/exclusive twins are essential to price instrumentation on hardware.
