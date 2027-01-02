# W1 load memory ledger (DI, host-only)

The device was not contacted. Sources are existing att19 `pipe1gl3.log` and
DE `session/start-clean.log`, the allocation sites below, and VitaSDK newlib.
Numbers in MB are decimal; pool reservations use MiB.

## Pools and reservation

`ATTRIBUTE2=12` selects +109 MiB over the 256 MiB game-main allocation (365 MiB
nominal). The SDK's [extended memory modes](https://docs.vitasdk.org/group__SceLsdbUser.html)
document these additions and their ATTRIBUTE2 bit positions for FW 3.60.
The existing installed build already sets this flag; this patch does not change
SFO attributes. No firmware-version query or allocation-limit probe was performed.
The observed available allocation envelope is 356 MiB: 256 MiB newlib plus
100 MiB kernel-reported free user memory before GXM/audio startup. The remaining
9 MiB of the nominal pool includes executable/stack/system costs; these logs do
not subdivide it, and it is not additional usable heap.

[SDK sbrk.c](https://github.com/vitasdk/newlib/blob/vita/newlib/libc/sys/vita/sbrk.c)
allocates one fixed USER_RW memblock, default 128 MiB or `_newlib_heap_size_user`.
`mallinfo.arena` is the break reached inside it, NOT the reservation. `_sbrk_r`
rejects a break at or above its end; external free user bytes cannot rescue it.
The installed SDK libc exports `_init_vita_heap` and `_get_vita_heap_size`;
the SDK's `samples/newlib_heapsize_ctrl` demonstrates the override.

| pool/item | before | candidate | evidence/qualification |
|---|---:|---:|---|
| newlib reservation | 256 MiB | 272 MiB | main.cpp, logged at startup |
| user free before renderer/audio | 100 MiB | 84 MiB expected | subtraction, not a new device measurement |
| remaining after 72 MiB GXM main cap | 28 MiB | 12 MiB | additional stacks/audio/driver margin |
| CDRAM free at process startup | 112 MiB | unchanged expected | 117440512 B in both logs |
| phycont free at process startup | 26 MiB | unchanged expected | 27262976 B; no app phycont allocator |
| main/audio/render worker stacks | 1 MiB / 16 KiB / 256 KiB | unchanged | main.cpp/audio_out.cpp/game_app.cpp |
| audio ring / double drain grain | 65536 B / 8192 B | unchanged | static ring / audio-thread stack, not duplicate pools |

With a 72 MiB external GXM cap and a conservative 12 MiB additional reserve,
272 MiB is the heap ceiling from the *observed* envelope. A larger headless-only
heap could consume more of the 100 MiB, but would not be suitable for the shared
game executable. This reservation intentionally revises the starting architecture
heap capacity; it does not establish the <=200 MB resident target or W1 GPU fit.

The old VITA_RENDER table predates triple buffering, larger rings and the current
atlas. Att19 logs GXM initialization at main 10338304 B and CDRAM 7864320 B
(three 2 MiB display blocks plus the 1.5 MiB scaled colour target). Main allocations
are USER_RW_UNCACHE: depth/stencil (native and scaled), context rings, patcher,
USSE, UI, scene vertex/index and character streams. CDRAM holds display/scaled
colour and texture arenas. 4 KiB and 256 KiB rounding respectively is performed
in Renderer::alloc_block. att19 scene vertex/index payloads are 2551632/653322 B;
Alice 106776/45042 B, outfit 39280/11392 B, NPC 444912/106032 B.
Att19 texture chain payloads: scene 22369280 B, Alice 741888 B, outfit 440576 B,
NPC 915456 B, each arena rounded independently to 256 KiB. These are L1 inputs;
W1 renderer/audio residency is not inferred from the headless kit. Internal GXM
parameter-buffer/driver allocations are outside the explicit block counter.

## Peak attribution and lifetime

Run `AMR_HEAP_PROBE=1 amr_world ... --release-packages --memory` on macOS.
The opt-in observer samples all-zone malloc bytes after every ordinary C++ new,
and retains live >=64 KiB blocks with call stacks at the highest large-allocation
sample (or next 1 MiB growth). It has fixed static metadata, reports overflow,
and is single-threaded. It does not intercept malloc/realloc/internal allocator
transients, so the number is an allocation-boundary high-water measurement,
not a universal process/RSS maximum. The snapshots log their own byte total;
no unsampled site is assigned a fabricated attribution. Timing with this observer
is not a performance result. `--memory`'s existing phase peak is only a lower bound.

The biggest blocks at the original W1 peak belong to collision: resident/growing
triangles and vertices, new BVH plus obsolete BVH, ordering and centroid scratch.
Package tables, UObject/property buffers, script bytecode and streaming indexes
are required live state. Package images/bodies and animation preload data already
follow release_packages; collision later rereads native tails through scratch.
StreamInstancer releases its prefix bodies after collision and load completion
closes package bytes. Raw tags are not a second retained property graph.

This change releases the copied streamed collision and its dedup hash before the
combined BVH, releases the initial dedup hash before BVH construction, frees the
obsolete BVH before replacement, compacts geometry before allocating BVH storage,
and reserves exact known append geometry counts.
Geometry, vertex/group ordering, tree splits, VM/gameplay and final capacities
are unchanged. Unload/re-entry still builds a fresh dedup table as before.

Vita `heap_high_water 1` samples mallinfo after each C++ allocation during the
headless scenario, including a failed new before unwinding. The final
`heap high_water_cpp_alloc_bytes` survives scenario failure. Clean/exclusive arms
do not enable it. It has no render-worker race and does not add file I/O per new.
