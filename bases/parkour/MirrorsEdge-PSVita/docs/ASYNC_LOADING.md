# Collision loader prototype (DS)

This is a partial implementation of architecture decision 10. `run.cfg async_load
0|1` defaults to **0**; host `--async-load` enables the same path. It requires
`level_collision 1` and an offline catalog; missing/stale/corrupt/budget-exceeding
inputs fail closed. There is no hashing/build fallback in the enabled path.
It does **not** qualify nonblocking level streaming or <=2 ms activation.

The supported third user core (core 2, USER_2) runs one lower-priority native
loader with a 256 KiB stack. Core 3 is unused. Game/render/skin can contend for
core 2; no utilization or device-affinity win is claimed. Host uses one thread.
The worker owns only strings, source sizes and private collision geometry;
World, VM, Linker, names, perf counters and property lookups remain on the game
owner. Native allocation profiling is owner-confined. The host allocator probe
serializes its metadata; the Vita high-water diagnostic samples on owner
allocations only and may miss a worker-only transient peak.

ALC1 already stores final positions/triangles/order/BVH plus export relocations
and reads 64 KiB windows with no LZ4/deplane scratch. DS splits it into private
read/XXH envelope/structural validation and owner-only group binding. Worker
results cross release/acquire publication and a completion semaphore. The
payload cap is 32 MiB, including conservative native group and key scratch
allowances; only one request/result can be staged. Catalog metadata and thread
stack are additional fixed overhead. Oversized levels are refused. Taking a
different result drains/discards the old one before reuse; cancellation never
retains object pointers. Shutdown joins before freeing its job/result storage.

`tools/async_level_catalog.py` performs full cache/source/config SHA verification
offline. `async.idx` names exact content-keyed files, their sizes and the pack-id;
its row checksum protects accidental corruption. The deployed manifest pins
its complete bytes separately, like the AMB1 identity envelope (no circular
pack-id). Runtime checks stamp, row checksum, source/config sizes, key SHA,
ALC1 envelope and array/tree invariants. It intentionally trusts the verified,
immutable deployment for same-size source content. It is not suitable for a
mutable development package directory without regenerating/re-verifying the
catalog. No 75 MB source/cache SHA pass is required on the device. Runtime
validation still scans all geometry in private memory; it is not skipped.

Kismet requests prefetch immediately; volume loads prefetch before owner
package opening. Busy prefetches are declined, bounding memory; demand retries.
This is request-time overlap, not predictive distance/throughput look-ahead.
Commits retain the existing pre-actor streaming order and exact deferred frame
schedule. If the worker is late, a **readiness barrier stalls that same update**;
simulation, RNG, latent completions and visibility do not advance. Actor/Kismet
adoption follows collision binding; hidden flags keep existing semantics. A
host delay injection (`AMR_ASYNC_DELAY_US`, 0..500000) must not change state hashes.
The barrier is included in tick time and logged explicitly, never subtracted.

Remaining work: portable pre-parsed instance/property bundles and relocation
schemas, incremental owner registration/BeginPlay/Kismet activation, bounded
commit slices, a presentation/loading-screen policy for missed deadlines, and
predictive volume prefetch. Package table parse, link, tagged instantiation and
actor activation still execute synchronously. DO's global/local collision tie
arbitration difference also remains. No <=2 ms or original-engine streaming
scheduler parity claim follows from deterministic host rows.

`tools/console/sessions/ds-loader-headless.json` stages six DO-style async arms
and two synchronous controls via ordinary `driver.py make-session`. It includes
the catalog in expected_files, pins every payload and logs barriers, worker
read/allocation, integrity, validation, owner parse/link/instantiate and bind/
commit separately. READY means measurement-only. Device startup/max/p99/heap
numbers remain unavailable until a separately authorized console run.

Package preparation experiment: `async_load 2` / host `--async-load2` is documented
in [LOADER_STAGE2.md](LOADER_STAGE2.md). It retains blocking replay semantics and
does not qualify bounded activation. Existing 0/1 behavior is retained.
