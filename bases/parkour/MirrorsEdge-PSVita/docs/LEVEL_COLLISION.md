# Per-level collision qualification (DO)

The ALC1 path is **opt-in**, `--level-collision` on host or
`level_collision 1` in run.cfg. It is a host-qualified memory/streaming prototype,
not a replacement for the default global ACC1 path. Exact legacy contact-order
parity is an open acceptance gate. The seeded real-package probe deliberately
returns failure when contact identity, normal, location or time differs.

Each resident level owns a `CollisionGeometry` and a local BVH. Queries walk a
small activation-ordered array; each local tree's root AABB rejects unrelated
queries. Removal destroys that level's allocation. It does not compact/rebuild
surviving trees. Floor and movement sweeps use the same per-level query pass;
direct component traces retain their live-flag bypass. Debug triangle indices
are concatenated local indices and can change after removal.

## Identity and file layout

`tools/cook_level_collision.py` runs the real scenario/collision builder.
Files are `<level>-<SHA256(key)>.alc`; the key contains the explicit algorithm
version `level-collision-1`, level name, full configuration size/SHA256, sorted
collision source package names/sizes/SHA256, and a canonical placed-input
snapshot. References in the snapshot are object paths, never runtime IDs.
Sources include field/code packages and the collision-consumed mesh/body/brush
closure, not other independently resident levels. Level construction and the
snapshot use export order so recycled object slots cannot reorder cached arrays.
There is no compiled core revision or global pack-id in this key. A collision
parser/math/flag semantic change requires a deliberate algorithm/format bump.
Unrelated renderer/VM code changes reuse the cache. Full source hashes are
verified on load; immutable code packages are hashed once per scenario, while
reloadable packages are hashed on every preparation. This is intentionally
stronger and slower than ACC1's default stat/pack-id deployment trust policy.

ALC1 v1 is little endian, 160-byte header, 32-bit lengths, maximum 256 MiB.
Header: magic; version; file/key bytes; vertex/triangle/group/node counts;
world bounds; semantic counters; two-lane XXH32 envelope checksum at byte128.
After the header: key padded to eight bytes, raw final positions (12B), triangles
(16B), order (4B), nodes (32B), group relocations (20B). Group references are
source-name-table ordinals plus export indices; no pointer is serialized.
The loader allocates one block for the complete image plus aligned native group
rows and reads in 64 KiB windows. It fixes references only after envelope/key
checks, validates indices/tree shape/finite bounds, and never calls finalize.
A missing/invalid cache logs `COLLISION FALLBACK ... offline per-level cache REQUIRED`.
Offline roundtrips compare vertices/corners, order, BVH, bounds and group bindings.
Raw final layout avoids decompression/deplane scratch but increases card bytes
relative to ACC1's compressed global file. Native group rows add a small overhead.

## Remaining gates

Legacy rays/sweeps retain the first equal-time hit in global BVH DFS order;
overlaps return the first overlapping triangle in that order. `nth_element`
uses the whole resident triangle set, so independently split level trees have a
different tie order even when all geometry and hit times are identical.
The prototype retains first local traversal, then activation order. This policy
is explicit and tested; it is **not** an exact-parity fix. Passing the existing
pawn replay/state hashes does not establish arbitrary-query equivalence.
The default stays global until this contract is resolved and the fuzzer passes.

`LevelCollisionWorld::adopt` attaches a prepared handle without rebuilding any
resident bytes. Logs split identity, preparation and commit. Current package
linking/instantiation, hashing, cache reading, validation and group binding all
remain synchronous on the game thread. A short handle commit does not establish
a <=2 ms streaming tick. Loader-side parsing, bounded binding and deterministic
ordered readiness/commit are still required by ARCH-DECISION section10.
No host malloc measurement establishes Vita heap fragmentation or largest free
blocks. Console memory/latency acceptance remains unmeasured in this host-only task.

## Reproduction

Use a private output directory under `amr-data/do-proof-<timestamp>`:

```
python3 tools/cook_level_collision.py --world build/do/amr_world \
  --packages "$PACKAGES" --coalesced "$CONFIG" --out "$OUT/levels" \
  --level Chapter1_W1_P --ticks 240 --stream-request 0:Chapter1_W1_VoT_06b
build/do/amr_world "$PACKAGES" --coalesced "$CONFIG" --level Chapter1_W1_P \
  --start playerstart --ticks 240 --level-collision-cache "$OUT/levels"
build/do/amr_level_collision_probe "$PACKAGES" --coalesced "$CONFIG" \
  --level Chapter1_W1_P --cache "$OUT/levels" --queries 20000
```

Cook L1 separately with its package root, `--start checkpoint`, and no `--level`.
For an explicit fight-area startup, repeat `--level` for W1_P, VoT_06b,
VoT_06b_S and VoT_06_NPC. `do-levelbvh-headless.json` makes six offline staged
measurement arms through ordinary `driver.py make-session`, with content-hashed
level caches and expected_files. It carries the parity limitation explicitly;
it does not authorize hardware access. Never prepare against a live receipt here.

## ALC3 instanced levels

Select `level_collision 2` in run.cfg or `--level-collision 2` in
`amr_world`. The unnumbered host flag and `level_collision 1` select ALC1.
Zero selects the global ACC1 path. Cook a separate cache directory with
`tools/cook_level_collision.py --collision-format 3` (with the other
arguments above) or pass `--cook-level-collision DIR --level-collision 2`
to `amr_world`. The cooker uses the ALC1 build as its reference for
triangle IDs, tie ranks, ownership and world corner bits. ALC3 requires a
matching cooked level image. A missing or invalid ALC3 image stops startup
or streaming before the level activates. Set `collision_verify 1` in run.cfg
or `--collision-cache-verify` in `amr_world` to log the stored and recomputed
corner hashes for each level and require a match before adoption. This also
checks that instance boxes contain their transformed corners. The standard
load uses the envelope checksum, and mesh SHA-256 remains part of cooking.
For async loads, build `async.idx` from the
ALC3 directory with `tools/async_level_catalog.py` against the same
source packages, config and pack stamp.

Each ALC3 image holds its own mesh descriptors, float32 position pools,
packed mesh BVHs, instances, packed instance BVH, leaf order, triangles,
24-bit ranks and group relocations, in that order. The format is little
endian. It uses the ALC1 header size and a separate `level-collision-3`
identity. Header bytes 120–127 hold the two-lane XXH32 digest of the world
corners in ALC1 triangle ID order. Bytes 136–159 hold the mesh, stored
triangle, mesh node, instance, instance node and baked-placement counts
as six uint32 values. Header byte 20 starts the placed triangle count.
The envelope checksum retains the ALC1 checksum slot at bytes 128–135.

| Record | Bytes | Contents |
|---|---:|---|
| Mesh | 40 | SHA-256 prefix of 16 bytes, then start/count for positions, triangles and nodes |
| Position | 12 | Three float32 values, deduplicated by bit pattern |
| BVH node | 28 | Float32 bounds and one uint32 link. The upper three bits give the leaf size. The lower 29 bits give the start of the leaf range or the right child. |
| Instance | 128 | Exact world bounds, original matrix coefficients and separate scale, mesh/identity flag, original ID and rank offsets, and source-indexed group references |
| Instance order | 4 | Index into the instance table |
| Triangle | 10 | Three uint16 position indices, a uint16 original mesh ordinal and an 8-bit source with one reserved byte |
| Rank | 3 | Little-endian ALC1 traversal position for each placed triangle in packed leaf order |
| Group relocation | 20 | ALC1 package/export references and per-extent flags |

Each local mesh has one tree that covers its kDOP triangles and simple
collision surfaces. BSP, brushes and placements with rejected or singular
transforms use world vertices in private meshes. The cook refits leaf bounds
from the actual float32 positions and checks every instance's projected
nodes against the exact world-space subtrees. The cook round trip checks
each instance box against all its transformed triangle corners. Query traversal projects node
boxes to world axes using the endpoint form of the absolute linear transform,
then calls the existing world-space triangle kernels on transformed corners.
Equal-time winners use the ALC1 rank within a level and the existing activation
order across levels. Different traversal bounds can change ray results at
triangle edges or coincident faces, so ALC3 remains opt-in.

### ALC3 terrain sections

Terrain-bearing packages use ALC3 version 4 and the
`level-collision-3-terrain-1` key. Terrain-free packages keep version 3.
Rebuild the affected caches and the async catalog together. The ALC3 owner
rejects an old image when the linked level contains Terrain.

The Xenon Terrain export stores a uint16 height grid and one info byte per
sample immediately after its tagged properties. A component's native tail
starts with world-space collision vertices in section row order. The cook
uses the component's `SectionBase` and `TrueSectionSize` as the collision
grid. In this cooked layout, `TrueSectionSize` already equals the section
size times the maximum tessellation. The actor's `CollisionTesselationLevel`
setting does not decimate the native cooked grid a second time. Visibility
comes from the coarse patch origin at `MaxTesselationLevel` spacing, and
the diagonal bit comes from the individual cell.

The version 4 extension follows mesh ranks, aligned to four bytes, and
precedes group relocations. It begins with a uint32 tile count, then 96-byte
tile descriptors and their aligned payloads. Each tile has at most 8×8
cells. The descriptor contains a world AABB, a scaled affine transform,
a payload offset, a group index, the first implicit triangle ID, the grid
origin and dimensions, and the sample encoding. Tiles store uint16 heights
when reconstruction reproduces every cooked world corner bit for bit.
Other tiles store their exact float32 world grid positions. Cell flags
consume two bits per cell. Fully invisible tiles take no space.

The loader binds each tile to its Terrain actor and component through the
ordinary group relocations. Rays, sweeps and overlaps use world-space
bounds and the existing narrow phase. Visible cells append two triangle IDs
in actor, component, tile and cell order. Existing mesh ranks win equal-time
contacts within that level. Corner verification covers the implicit terrain
triangles, and level unload releases the terrain with the same image.
ACC1 and ALC1 have no terrain section.
