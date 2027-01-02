# Package preparation experiment (`async_load 2`)

Stage 2 currently moves package summary/maps, AMB1 table/body reads and instance
**tag headers** to a depth-one package worker. It does not implement architecture
decision 10's complete pre-parsed value bundles or <=2 ms activation. Mode 0 is
unchanged and mode 1 keeps the collision-only worker. Mode 2 also retains mode
1's collision worker: both are lower-priority (176) on supported user core 2,
with 256 KiB stacks. They can contend with skinning/render; this is not a
validated device scheduling improvement. No worker uses system core 3.

The package worker receives only directory, pack identity, immutable reader
settings and a level name. Its NameTable is private, scoped with a thread-local
selector. Package I/O/AMB1 diagnostics are thread-local; package perf sites short
circuit before reading game-owned counters/flags. Results contain a Package's
private body arena, parsed maps and address-keyed tag-header records. Each
record carries local name ordinals, type, size, array index, bool and payload
span. Object indices in payloads remain unresolved package-local relocations.
The owner acquires completion, interns local spellings in their original
encounter order, fixes map/header names and then links against live objects.
No live World, VM, Linker, Object, Property or NameTable pointer crosses to the
worker. Worker errors fail the level; new field/code packages are rejected.

The arena guard is 32 MiB of package storage plus conservative tag-map node
allowances. Name text, allocator overhead and the thread stack are additional;
this is not a process-wide heap cap or a preallocation OOM guarantee. Package
and blob format validators retain their existing limits. Cancellation marks a
result discarded without blocking; demand drains it before reusing the one
slot. Shutdown joins before releasing result/name/body storage. Readers cannot
outlive release_bodies/release_bytes, which invalidate the header cache.

## Replay contract implemented

The game owner remains authoritative. The existing synchronous/deferred FIFO
schedule and fixed pre-actor streaming point remain unchanged. A readiness miss
blocks the same logical update; game time, RNG, actor ticks and latent work do
not advance while waiting. Worker completion order cannot reorder commits.
Thus injected delays change wall time but not state hashes or public-input
rows. This deliberately retains a blocking policy: no nonblocking-activation
or <=2 ms claim follows. All readiness waits and all requested levels in a
streaming update are included in per-tick activation samples. Startup priming
also runs before ordinary ticks; its sample frame is explicitly recorded.

Incomplete packages are not adopted into the actor or Kismet registries. The
synchronous owner link/instance operation completes before LoadedLevel/visible
flags are published. This experiment does **not** spread object construction
across game ticks: the partially linked graph is never allowed to survive a
game tick. Header cache misses (nested typed values or unsuccessful component
trials) use the original owner semantic parser. Native value conversion,
archetype/default copying and object-reference relocation remain owner work.

## Required design for bounded activation (not implemented here)

1. Freeze class/property/enum layout schemas on the owner after startup linking.
   Copy numeric offsets, kinds, struct flags, enum spellings and nested schema
   IDs only; include a schema generation/hash. Do not send live field pointers.
2. Decode every nested tagged/binary/array value into a portable worker arena.
   Store allocation offsets and typed name/object/import/export relocation
   rows, including delegates/interfaces. Do not serialize host pointers. Keep
   defaults as ordered overlay operations so live configured CDOs remain the
   source of truth. Reject schema drift or unsupported layouts explicitly.
3. Add resumable owner link phases: reserve IDs, shell creation, outer wiring,
   path registration, import resolution, class/archetype binding and value
   overlays. Keep paths/objects quarantined from gameplay find/iteration until
   commit. Each phase has stable package/export order and a bounded primitive
   work cursor, including large arrays and recursive archetype dependencies.
4. Use a shared per-tick deadline (2 ms) across **all** pending packages, not
   2 ms per package or per loop. Check both N objects and wall time. A single
   allocation/deep copy/script callback can exceed 2 ms: it must be made
   resumable, preallocated or separately rejected by qualification. Prepare
   Kismet roots/events/links and actor registry capacities while quarantined.
5. Publish collision/actors/Kismet/LoadedLevel together at the pre-actor tick
   boundary, in request-sequence order. No BeginPlay, collision query, Tick,
   Kismet event or renderer binding sees a half-activated level. Cancellation
   destroys quarantine by generation; published unload follows BP semantics.
6. Deterministic live policy must be chosen explicitly. Bounded primitives can
   use a fixed work schedule and a recorded `(request ID, commit tick)` log.
   Replay waits for data at recorded ticks and reproduces that log, rejecting
   impossible/missing requests. If an original-compatible tick is mandatory,
   a missed deadline needs a declared loading pause; it cannot be both a
   no-stall guarantee and a readiness-independent same-tick commit. The current
   cooked-only evidence does not prove the original live streaming schedule
   time-independent; BP explicitly leaves callback/GC tick semantics open.

Host proof must compare end states plus complete commit logs under cold/delayed
readiness, unload/re-entry, cancellation and simultaneous requests. An idle-
tick p99 alone can hide a large activation spike; report the distribution of
work-bearing ticks and maxima, including readiness misses, alongside all ticks.
The current experiment's measurements decide only this intermediate boundary.
