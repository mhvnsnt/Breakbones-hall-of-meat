# Activation byte bundles (DY)

`load_bundle 0|1` in run.cfg / host `--load-bundle` defaults off and requires
cooked per-level collision and an immutable staged pack. `async_load 0` reads
package and collision bundles on the owner; `1`/`2` retain private workers.
Mode 1 also starts the existing private package worker when bundles are enabled.
It prepares the same package maps/body arena/tag headers as mode 2; owner name
relocation, linking, typed property parsing, adoption and callbacks are unchanged.
Startup packages use the same bundle reader on the existing startup owner path.
This is a byte-I/O change, not ARCH2's property-image or load-clock implementation.

The cooker calls `Package::cook_activation`, which calls `cooked_body` for every
export: whole field bodies, instance tagged prefixes, template-layout alternatives,
and the existing whole-body fallback. Summary sizing and table boundaries use
`parse_summary`/`table_region` themselves. No trace chooses exports or lengths.
Including every export deliberately covers paths not exercised by the W1 trace.
The summary window overlaps the table window slightly; export indices and those
few duplicated bytes are explicit framing overhead. Valid AMB1 contains the same
loader-derived table/body bytes; the new cooker bypasses AMB1 and derives them
from the source instead, so AMB1 presence/absence does not change bundle bytes.
Native mesh/texture/audio tails stay in .upk and arbitrary `read_range` reads stay
lazy. Release/reload behavior is retained.

## ABN1 v1

Little endian, maximum 32 MiB decoded allocation plus read/decode windows per
payload. Header: magic ABN1; u32 version=1, codec (1=LZ4HC-12 block, 2=zstd frame),
raw bytes, reserve bytes, block count, key bytes, file bytes, header CRC32,
reserved=0. Then the content key and block descriptors (u32 raw bytes, stored
bytes, stored CRC32, decoded CRC32). Header CRC covers the complete key/index
with its own field zero. Blocks are 64 KiB raw, except the last. Stored==raw
means memcpy. Each smaller zstd block is an independent level-3 frame. File
size, block arithmetic, both CRCs, exact output sizes and decoder bounds are
checked before bytes reach a parser. CRCs detect damage, not hostile forgery.

The content key is `activation-bundle-1\nKIND\nLEVEL\nSOURCE_SIZE\nSOURCE_SHA256`.
Filenames are `LEVEL-KIND-SHA256(key).abn`. `bundles.idx` carries magic
AMR-ACTIVATION-1, the pack id, SHA256 of canonical rows, then rows
`KIND LEVEL FILENAME SOURCE_SIZE SOURCE_SHA256`. Offline cooking hashes full
sources; runtime checks the immutable deployment's pack stamp, catalog checksum,
content key, source sizes and payload integrity, like async.idx. Same-size source
mutation requires recooking/offline verification; no source SHA pass runs on card.
A policy change to field/prefix selection must bump activation-bundle-1.

Package raw layout: u32 summary size, table base, table size, export count;
u32 body size per export; summary, tables, bodies in export-read order. Decoding
lands in a dedicated package arena block; all body refs point into it. Private
worker name tables and release/acquire publication are unchanged. A rejected
package bundle logs `BUNDLE FALLBACK ... RAW PACKAGE PATH` before existing load;
collision bundle failure is fatal (no geometry build/hash fallback).

Collision raw layout is exactly ALC1 including its identity/checksum; reserve
covers aligned native group relocations. Decompression writes directly into the
allocation transferred to CollisionGeometry, then the original ALC1 envelope,
source/config sizes, indices, finite bounds, BVH and owner relocation checks run.
No second complete decoded collision copy is allocated. Zstd-3 is chosen because
DX's projected 33 MB/s A9 decode comfortably exceeds 3.5 MB/s card throughput and
reduces card bytes more than LZ4. This remains a projection, not a device result.

The host uses reference LZ4HC-12 to emit standard LZ4 blocks; the runtime uses
the existing bounded block decoder.

Payload reads are forward-only 256 KiB `fread` windows, with one final short
EOF window. The bounded catalog is one small metadata read per payload (reported,
not hidden). `load bundle` logs raw bytes, all payload+catalog bytes/calls, and
codec-only host microseconds. Existing package I/O accounting includes these
reads. CRC, catalog parsing and ALC validation are outside codec-only time.
Each collision/package worker still owns one payload, priority 176/user core 2;
this adds no thread or logical scheduling policy. The 32 MiB guard is per payload,
not a combined process heap guarantee; Zstd context, maps/names/tags, thread stacks
and allocator overhead are additional. No device latency/heap gate is claimed.

`cook_activation_bundles.py` and ordinary make-session stage W1 and L1 headless
kits, pin every bundle/catalog in expected_files, rebind catalog pack identity,
and reject any bundle-enabled fixture fallback. `dy-bundle-headless.json` pairs
raw/bundles and modes 1/2 for DU start/warm/overlap with existing phase timers.
`dy-bundle-l1-headless.json` supplies the analogous L1 startup controls.
Never prepare or dry-run as part of this host-only qualification.

## EC: TLS and evidence

The Vita executable must retain libpthread even though loaders use native
sceKernel threads. GCC emulated TLS tests weak pthread symbols; without them
it silently shares thread_local storage, including PrivateNames and loader
configuration. The startup native-thread TLS probe fails closed before workers
start. Tables remain private and names relocate on the owner after publication;
there is no global package/name lock.

Bundle/fallback diagnostics are queued under a short mutex and drained by the
scenario owner into ScenarioHost::log (Vita amr.log). Worker stdout was invisible
to the console driver. The driver continues requiring package AND collision
payload evidence and rejecting fallbacks. I/O counters alone are insufficient.

Host qualification accepts AMR_ASYNC_DELAY_US=0..500000 and
AMR_ASYNC_PREFETCH=0 to disable speculative prefetch, retaining demand reads.
Neither changes logical load/visibility/unload ticks; readiness waits hold the
same owner update. This preserves the current schedule, not the full pending
ARCH2 unification/property-image work.
