# Collision geometry of the first level

Status: host and Vita implementation (`src/core/collision.{h,cpp}`, `amr_collision`,
`src/core/movement.{h,cpp}`). The movement code owns the wiring: the pawn
walks on this geometry and the Actor trace natives query it.
Data: `Chapter1_L1_P` (persistent level) and `Chapter1_L1_Doctor_Ins` (the
orphanage hallway), package version 690 / engine 6759, big-endian Xenon.

## Current common policy (4bdea5e)

Manual input and replay now use one loaded collision world. Global queries
require live owner bCollideActors and component CollideActors, alongside the
existing extent flags. A disabled Doctor_Office chair was incorrectly admitted
by extent flags alone; the former startup-only movement world was a workaround
for that error. It and the bounds/preset switches were removed. Explicit
TraceComponent keeps its direct-component semantics; None returns no hit.
Property metadata is cached, while enable values remain live. Extent flags and
placed transforms are still captured at geometry build time.

The exact 900-frame public-input replay matches the route trajectory and event
identities on host, including actual BlockingVolume_25 contact. Hardware reaches
16/16 stops with one natural context event; 900 raw pawn/controller/route bit
rows match host. Original-game shape fidelity, rigid-body/channel fallbacks,
stream attachment/unload eligibility and moving placed-mesh collision remain
unqualified. See ../REPORT-AS.md and ../REVIEW-AS.md. Older two-world counts and
startup-furniture exclusions below are historical and superseded by this policy.

## Inventory

| Export class | `Chapter1_L1_P` | `Chapter1_L1_Doctor_Ins` | Used as collision |
|---|---:|---:|---|
| `Model` | 25 | 44 | level BSP (1 per level) + brush models |
| `Polys` | 25 | 44 | FPoly list of each brush model |
| `BrushComponent` | 24 | 43 | 42 `BlockingVolume` actors; the rest is `LightmassImportanceVolume` |
| `BlockingVolume` | 0 | 42 | yes |
| `LevelStreamingVolume` | 24 | 0 | **no** (streaming volumes, not blockers) |
| `StaticMeshComponent` | 0 | 249 | 248 in collections + 1 on an `InterpActor` |
| `StaticMeshCollectionActor` | 0 | 3 | per-instance 4x4 matrices in the native tail |
| `StaticMesh` | 0 | 82 | kDOP collision + BodySetup primitives |
| `RB_BodySetup` | 0 | 47 | 73 convex hulls, no boxes/spheres/sphyls |
| `ModelComponent` | 0 | 5 | render only; the BSP is parsed from `Model` |
| `Terrain`/`TerrainComponent` | 0 | 0 | ALC3 supports terrain in streamed sublevels |
| `PlayerStart` / `PathNode` / `NavigationPoint` | 1 / 5 / 5 | 0 | validation points only |
| `CylinderComponent` | 9 | 1 | actor collision cylinders, not world geometry |

The two packages also contain the usual Kismet, light, decal, particle and
material exports. The `StaticMesh` assets are embedded in the cooked level
package but keep their original outer package names (`AsylumFurniture`,
`IntWallSet`, `PoorPaintings`, …), so they are reachable without loading
`AsylumFurniture.upk`. Other streamed sublevels (`Chapter1_L1_Doctor_Office`,
`Chapter1_L1_Minge_01`, `Chapter1_L1_Roof_01`, …) are separate packages; they
are **not** part of the two-package level and are not built by `amr_collision`
unless named on its command line. No package outside `../amr-data/packages`
is required.

## Serialised layouts (v690, Xenon)

### `UModel` (BSP)

Body: `[state frame][NetIndex][tag list]` then native data.

| Bytes | Field |
|---:|---|
| 28 | `FBoxSphereBounds` (origin, extent, radius) |
| bulk | `Vectors`: element 12 |
| bulk | `Points`: element 12, world/source points |
| bulk | `Nodes`: element 64 = `FPlane` (16), `iVertPool`, `iSurf`, `iVertexIndex`, `ComponentIndex` (u16), `ComponentNodeIndex` (u16), `ComponentElementIndex`, `iChild[3]`, `iCollisionBound`, `iZone[2]`, `NumVertices` (u8), `NodeFlags` (u8), `iLeaf[2]` |
| 4 | one object ref (the model's `Polys`; self for the persistent model) |
| 4 + 60n | `Surfs`: 60 B each (`Material`, `PolyFlags`, `pBase`, `vNormal`, `vTextureU`, `vTextureV`, `iBrushPoly`, `Actor`, `Plane`, `ShadowMapScale`, `LightingChannels`, `iLightmassIndex`) |
| bulk | `Verts`: element 16 = `pVertex` (i32), `iSide` (i32), `ShadowTexCoord` (2 floats). `Points[Verts[i].pVertex]` gives the position |

Triangles come from each node with `NumVertices >= 3`: fan triangulate
`Verts[iVertPool .. iVertPool + NumVertices)`, orient the normal to the node
plane. The persistent level's model is empty (0 nodes); the hallway model
(`Model_17`) has 142 nodes, 68 surfaces, 2,119 vertices and yields 416 node
triangles (393 stored after degenerate filtering).

### `UPolys` / `FPoly` (brushes)

Body: `[NetIndex][tag list]` then `Num` (i32), `Max` (i32), `ElementOwner`
(object ref), then `Num` polygons. One `FPoly` in this build is
`132 + 12 * NumVertices` bytes:

`Base`, `Normal`, `TextureU`, `TextureV` (4 x 12), `Vertices` (count + 12n),
`PolyFlags` (4), `Actor` (4), `ItemName` (8), `Material` (4), `iLink` (4),
`iBrushPoly` (4), `ShadowMapScale` (4), `LightingChannels` (4),
`LightmassSettings` (36), `RulesetVariation` (8).

The polygons are in brush-actor space. `Location`, `Rotation`, `DrawScale` and
`DrawScale3D` of the owning `BlockingVolume` place them in the world. 42
volumes give 756 triangles.

### `UStaticMesh` kDOP and LOD0

After the tagged body:

`FBoxSphereBounds` (28), `BodySetup` (object ref), kDOP nodes bulk,
kDOP triangles bulk (`4 x int16`: i0, i1, i2, material), `InternalVersion`
(18), `LODs`. LOD0 starts with the `FByteBulkData` header (16), the section
array, then `VertexStream` (`VertexSize`, `NumVerts`) followed by a bulk array
of 12-byte positions. The kDOP indices address those positions. 82 meshes,
249 placed components, 108,601 triangles after filtering invalid indices.

### `KAggregateGeom` (simple collision)

`StaticMesh.BodySetup` is an `RB_BodySetup`; its `AggGeom` struct is decoded by
the instance layer. `ConvexElems` (73 hulls in 47 body setups) provide
`VertexData` (12-byte vectors) and `FaceTriData` (int32 triples); they add
4,014 triangles. There are no sphere, box or sphyl primitives in this level.

### `StaticMeshCollectionActor`

After the tagged body (`StaticMeshComponents` array, `CreationTime`, `Tag`) the
native tail is one 64-byte `FMatrix` per component in array order, row-major
with the translation in `M[12..14]`. The component's `Scale3D` is applied to
the mesh before the matrix.

## Runtime structure

`CollisionGeometry` flattens everything into one world-space vertex pool plus
triangles that index it. A position is three floats (12 B) and an exactly equal
position (all three floats bit-identical) is stored once: the 14-level trace
world holds 534,378 positions for 2,698,128 triangle corners. A triangle is
three `uint32` indices plus a `uint32` group (16 B). The group carries the
owner actor, the component, the `CollisionSource` and the block flags; it is
created once per BSP model, brush volume or placed mesh instance instead of
being copied into every triangle. The unit normal and the triangle AABB are
recomputed from the pool with the same expressions the old per-triangle copy
used (the normal at query time, the box while the BVH is built), so no result
changes bits. Only positions that are exactly equal are merged; `-0.0f` stays
apart from `+0.0f`.

The BVH keeps the same median split with leaves of at most six triangles over
the same insertion order, so traversal order and every hit are unchanged. A
node is 32 B: two float boxes plus `start`/`count`, with the left child at the
next node index (depth-first) and the right child in `start`; `count == 0`
marks an internal node. The leaf order stays a 32-bit permutation of
`triangles_`, so the OBJ writer and the `triangle` field of a hit keep their
old meaning. Source tags separate BSP, brush, kDOP, convex and synthetic
triangles. `BlockZeroExtent` and `BlockNonZeroExtent` live in the group: a
zero-extent trace ignores the latter, a box sweep ignores the former. BSP and
brush geometry blocks both.

Units are Unreal units, Z up. Rotators are 65,536 per turn; the actor basis
comes from `UE3 rot_axes` (`src/core/ue_math.h`). No scaling is applied to BSP
coordinates (they are world-space); brush and mesh vertices are transformed by
their actor/collection transform.

## Query semantics

```cpp
CollisionHit line_trace(start, end, extent);      // extent 0 = ray
bool point_check(location, extent, &hit);
```

* `time` is the fraction of `start -> end` at which the swept box **centre**
  reaches the hit. `location` is the centre at that time; the contact point of
  the box is `location - extent * normal`.
* `normal` is the triangle's outward unit normal (wound so it points away from
  the solid; BSP nodes are oriented by their plane, brush polygons by their
  stored normal).
* A zero extent uses Möller–Trumbore per triangle. A non-zero extent clips the
  segment against the exact Minkowski sum of the triangle and the axis-aligned
  box (two triangle-plane half-spaces, three side half-spaces and the six
  box-axis bounds); this is an exact box sweep, not a ray with a radius.
* `point_check` is an AABB/triangle SAT overlap; with a zero extent it is a
  point-in-triangle test.
* `actor` is the level actor / collection actor; `component` is the
  `StaticMeshComponent` or `BrushComponent` when one exists. For the BSP the
  actor is the `ULevel`. Both are `nullptr` for synthetic geometry and can be
  compared directly with runtime objects.

## Validation (`amr_collision ../amr-data/packages Chapter1_L1_P Chapter1_L1_Doctor_Ins`)

```
collision: 113764 triangles (393 bsp, 756 brush, 108601 mesh, 4014 convex, 0 box,
           0 sphere); 2 bsp models, 42 brush models, 249 mesh instances, 73 hulls;
           63687 BVH nodes
build 21.5 ms; structure 4.86 MB; peak RSS 109 MB; 0 bad exports, 0 missing meshes
  vertices 64282 (0.74 MB), triangles 113764 (1.74 MB), order 0.43 MB,
  BVH 63687 nodes/31844 leaves (1.94 MB), groups 488 (0.01 MB)
downward ray from PlayerStart_0 (36633, 2159, 116785.54):
  hit at z=116704.00, gap 81.54, normal (0,0,1), source bsp
navigation points: 2/6 find a floor (PathNode_9 gap 49.99; PlayerStart_0 gap 81.54)
```

The 81.54-unit gap is the expected PlayerStart height above the floor (the
pawn's collision height); it is well under the 200-unit criterion. PathNode_1,
PathNode_10 and PathNode_11 are at x = 39.5k–44.1k, outside the hallway BSP
(x = 33.2k–36.8k) and have no floor in any of the streamed sublevels tried;
PathNode_12 is at (-121155, 133344, -109179) and finds a floor only when
`Chapter1_L1_Roof_01` is loaded (97.94). Those four points belong to streamed
areas, not to the two-package level; the share for the loaded level is 2/2
(100%) and for all six persistent-level points 2/6 (33%). Adding
`Chapter1_L1_Roof_01` raises it to 3/6 (50%).

Horizontal rays from PlayerStart_0 (2,000 units): E 529.00, SE 529.01, S
374.07, SW 489.35 (BlockingVolume_21), W 603.22; N, NE, NW miss (open sides).

## Movement and trace wiring

`src/core/movement.{h,cpp}` owns the runtime side. `GeometryCollisionWorld` wraps
one `CollisionGeometry` and implements the two queries the engine needs:

* `sweep_cylinder(start, end, radius, half_height, hit)` — the pawn move. The
  `CylinderComponent` is `Engine.Default__Pawn.CollisionCylinder` in the cooked
  CDOs (`CollisionRadius` 34, `CollisionHeight` 78, the half height). It is
  approximated by the **axis-aligned box inscribed in the cylinder**, extent
  `(radius/√2, radius/√2, CollisionHeight)` = (24.04, 24.04, 78), so a box
  corner never reaches outside the real cylinder. The cooked
  `Engine.Pawn.MaxStepHeight` (35) and `WalkableFloorZ` (0.7) are read from the
  pawn; `Engine.WorldInfo.DefaultGravityZ` (-750), the default volume's
  `GroundFriction` (8), `TerminalVelocity` (3500) and `AirControl` (0.05) are
  the cooked defaults.
* `line_trace(..., only_component, min_normal_z, cull_backfaces)` — the trace
  natives. `only_component` is `TraceComponent`'s filter; `min_normal_z`
  restricts a floor query to walkable surfaces; `cull_backfaces` drops
  triangles the sweep moves away from, so a t=0 touch of a surface behind the
  move cannot pin the box.

`tick_pawn` follows `APawn::physWalking` / `APawn::physFalling`
(`Engine/Src/UnPhysic.cpp`, docs/UE3_COMPATIBILITY_MATRIX.md): integrate
`Acceleration` (clamped to `AccelRate`), clamp to `GroundSpeed`, apply
`GroundFriction` when idle, sweep the move, slide along a wall by removing the
normal component of the remaining delta and velocity, step up
`MaxStepHeight` when the raised move is clear and a flat top is within the
step, snap to a walkable floor up to `MaxStepHeight` below, and fall with
gravity (terminal velocity clamped) until a walkable floor lands the pawn.
`Landed(HitNormal, FloorActor)` fires once on the falling-to-walking change;
`HitWall(HitNormal, Wall, WallComp)` fires on a blocked steep surface;
`Bump(Other, OtherComp, HitNormal)` only for blocking pawn-like actors (none in
this level). A walking pawn's `Velocity` is rescaled to the distance actually
moved, so a blocked pawn reports speed 0.

`install_level_collision(linker, levels, &summary, &err)` builds the geometry
and installs two worlds: the **trace world** (every level the caller names or
the streaming hook later adds) and the **movement world** (the first call's
startup level set). The pawn uses the startup world inside its bounds and the
full world once it leaves them, which is how a fall off the hallway's edge
lands on the streamed `Chapter1_L1_Minge_01` floor. `add_level_collision` and
the streaming hook's rebuild refresh the trace world; the movement world stays
the startup set so the furniture that overlaps the start room does not trap the
pawn. `place_pawn_on_floor` does the initial placement.

`src/core/natives_engine.cpp` implements `Engine.Actor.Trace` (SUB_826A70C8),
`FastTrace` (SUB_826A7C40) and `TraceComponent` (SUB_826A7620) on the trace
world. `HitLocation` is the contact point of the swept box
(`hit.location - extent * normal`); the return is the owning actor (the ULevel,
BlockingVolume or collection actor) and `HitInfo.Actor`/`Component` are filled
when the struct has them. `FastTrace` returns true when the segment is clear.

## Build and use

```
cmake -S . -B build/host-o && cmake --build build/host-o
./build/host-o/amr_collision ../amr-data/packages Chapter1_L1_P Chapter1_L1_Doctor_Ins --obj ../amr-data/collision
./build/host-o/amr_world ../amr-data/packages --ticks 300 --input forward:30-150 --every 30
./build/host-o/amr_unit_tests
```

`amr_collision --obj DIR` writes `collision.obj` (not in git). In the scenario
`install_level_collision` runs once after `adopt_levels` and before
`start_game`, so the actors' BeginPlay traces see it. The level packages stay
readable for it (`scenario.cpp` releases every package except the level set);
a streamed package stays resident until the streaming hook rebuilds the trace
world.

## Measurements

Host figures (`build/host-u`; the scenario's `collision worlds:` line prints
both worlds). Two-package level (`Chapter1_L1_P` + `Chapter1_L1_Doctor_Ins`):
113,764 triangles (393 BSP, 756 brush, 108,601 mesh, 4,014 convex) in 4.86 MB.

| structure | size | count | bytes |
|---|---:|---:|---:|
| vertex pool | 12 B | 64,282 | 771,384 |
| triangle (3 indices + group) | 16 B | 113,764 | 1,820,224 |
| leaf order | 4 B | 113,764 | 455,056 |
| BVH node | 32 B | 63,687 (31,844 leaves) | 2,037,984 |
| group (host 24 B, Vita 12 B) | 24 B | 488 | 11,712 |

The 14 distinct level packages the start room's streaming set loads: 899,376
triangles (820 BSP, 3,412 brush, 866,634 mesh, 28,510 convex), 488,031 BVH
nodes (244,016 leaves), 38.22 MB.

| component | before | after |
|---|---:|---:|
| vertex pool | (inside triangles) | 6.12 MB (534,378) |
| triangles | 96.00 MB (1,048,576 × 96 B) | 13.72 MB (899,376 × 16 B) |
| leaf order | 3.43 MB | 3.43 MB |
| BVH nodes | 34.30 MB (899,392 × 40 B) | 14.89 MB (488,031 × 32 B) |
| groups | (inside triangles) | 0.06 MB (2,623) |
| **total** | **133.74 MB** | **38.22 MB** |

The split is printed by `amr_collision` after the structure line. The 2,623
groups cover 14 BSP models, 170 brush volumes, 1,423 mesh instances and 1,016
convex-primitive runs. The triangle count, the BVH node count and every query
result are the same as before the change; the old `Triangle` was 96 B on the
host / 84 B on the Vita (three positions, normal, two bounds, two pointers,
flags) plus 4 B per order entry and 40 B per node. The movement world was
16.77 MB on the host and 15.27 MB on the Vita, so the two worlds drop from
150.51 MB to 43.08 MB on the host and from 143,669,872 B to 45,139,028 B on the
Vita.

Vita3K (`20261114T073748`, 900 ticks): collision 45,139,028 B, trace world
40,048,524 B (38.19 MiB) and movement world 5,090,504 B (4.85 MiB); the 2,623
host groups are 12 B each there, so the totals are 31,476 B below the host.
The collision phase takes 3.75 s in the emulator (6.09 s with the old
per-triangle storage; the split key is now computed once per triangle and the
node boxes are unions of their children); the build is 21 ms for the
two-package level and 175 ms for all 14 levels on the host. `amr_collision`
peak RSS for the two-package level is 109 MB (was 121 MB).

The scenario's counts are the same on the Vita after `collision.cpp` is
compiled with `-ffp-contract=off`; the recomputed normals and boxes see the
same float bits on both builds.

`amr_world --ticks 300 --input forward:30-150` starts on the floor at
`(36633.00, 2159.00, 116782.99)` (78 above the BSP contact at 116704.99),
walks at 585 uu/s, and stops against a wall at `(36470.95, 1512.07,
116782.99)` after 166 wall hits; Z never leaves the floor. The turning run
`--input forward:30-150,turn:30-60` walks off the hallway edge at frame 70,
falls (physics 2), lands once on the streamed floor at `(37120.46, 1985.48,
116750.50)` (physics 1, `lands 1`) and stops with 0 script errors.

## Divergences

* The pawn is an inscribed axis-aligned box, not a cylinder, and not the
  engine's swept capsule: box corners and thin furniture can stop a move the
  real cylinder would slide past.
* `AActor::MoveSmooth`'s per-axis retries and its full sweep are not
  reproduced; the movement uses one box sweep with up to three slide
  iterations and one step-up retry.
* Traces hit the level's world geometry only. Other actors' collision
  cylinders, decals, terrain, per-bone physics and complex-collision flags are
  not traced (`docs/ENGINE_NATIVES.md` and `docs/KNOWN_DIVERGENCES.md`).
* Streamed levels contribute to the trace world, but the pawn's walking world
  is the startup level set inside its bounds: the start room's streamed
  furniture overlaps the spawn and would trap the box (measured: the straight
  run stops at `(36632.91, 2086.98)` with the full set).
* `LevelStreamingVolume` brushes are deliberately excluded; they are streaming
  trigger volumes, not world collision.
* The `LightmassImportanceVolume` brush and the actors' `CylinderComponent`s
  are not world collision either.
* `sweep_cylinder` is an axis-aligned box extent, the primitive the query
  implements; the box is inscribed in the cylinder as stated above.


## Offline final-world cache (ACC1 v3)

`amr_world --cook-collision FILE --ticks 0` uses the real config,
instantiation, checkpoint/eager streaming and both original finalizations. It
writes a draft, reloads it and compares every final array byte, bound, group
reference/Property binding/flag, semantic counter and note before success.
Cooking and instantiation semantics are unchanged. Game payloads stay outside git.

```
build/host/amr_world /absolute/amr-data/packages --ticks 0 --start checkpoint \
  --cook-collision /absolute/amr-data/collision/draft.acc
python3 tools/amr_stage_pack.py stage --assets-root /absolute/amr-data \
  --collision /absolute/amr-data/collision/draft.acc --out /absolute/amr-data/pack
```

Stage validates every draft source SHA256 against the copied package/config
files and binds its identity to the completed content pack. The runtime probes
`<data>/collision/world.acc`, logging `path cooked ...` or `path build fallback
(...)`. Host `--collision-cache FILE` selects another file and
`--no-collision-cache` forces the builder. Drafts have an all-zero unbound id;
they are host proof artifacts, not deployment caches. V1 caches safely miss.

V3 keeps the 144-byte little-endian, pointer-free header and 32-bit
offsets/counts, limited to INT32_MAX bytes, and stores the final arrays as six
compressed blocks. Header bytes 136..139 give the source identity prefix
length; 140..143 hold the block count (6). The
key prefix is length-prefixed core revision and pack_id strings (64 lowercase
hex characters each), ordered level names, ordered package name/uint64 size/
32-byte SHA256 records, and config uint64 size/32-byte SHA256. The revision is
SHA256 over every core source/header content digest and is identical across
host/Vita builds. After the prefix come placed transforms, mesh/brush/component
references and extent flags, padded to four bytes. Six 12-byte block
descriptors follow the key: raw bytes, stored bytes and method (0 raw, 1 LZ4,
2 LZ4 after a byte-plane split), then the stored blocks in the order positions
(12-byte), triangles (16), order entries (4), BVH nodes (32), groups (20) and
notes. The encoder keeps the raw bytes whenever they are not larger, and the
byte-plane split is only used when it compresses better. Group owner/component
references use the local source package ordinal and export index; no process
pointer is serialized. L1 packs from 36,599,676 to 13,588,143 bytes (37.1%).
The two-lane XXH32 envelope checksum covers the header except its own eight
bytes and the whole payload (key, descriptors and packed blocks), so corruption
is rejected before any decode. The loader validates every descriptor against
the header counts and the file length, decodes one block at a time into the
final vectors through a single scratch buffer, and keeps the previous structural
validation (triangle indices, order range, BVH shape). No finalize is needed.
V2 caches safely miss and fall back to the builder; a deployment must ship
world.acc and eboot.bin from the same build.

### Default validation and trust model

Default startup reads only the small identity prefix, hashes the small config,
reads exactly 65 bytes of `<data>/pack-id`, checks the compiled core revision,
and stats each ordered source package for existence, regular-file type and exact
size. It does **not open/read/hash any package body for cache validation**.
It also compares the actual placed-input snapshot before using the final arrays.
The `collision identity` log reports package stat count, bytes read, package bytes
read and elapsed time, separately from the complete collision phase.

Packages under data/amr change only through the staging/deploy flow. That flow
verifies uploaded file SHA256s and publishes matching world.acc and pack-id,
with pack-id last after all files verify; do not launch a partially updated pack.
The content id is SHA256 over sorted path/NUL/file-SHA256/newline records,
excluding identity carrier roles `config.pack_id` and `collision.cooked` to
avoid self-reference (currently pack-id and world.acc; future sublevel caches
use the same excluded cache role). Both carriers retain required/optional manifest roles and
individual SHA256 verification. An out-of-flow same-size package mutation is
intentionally not detected by the default check. This is the deployment trust
boundary, not a content-authenticity guarantee.

For diagnostics, host `--collision-cache-verify` and run.cfg
`collision_verify 1` additionally SHA256-hash every complete source package.
Both default to off; `collision_verify 0` states that explicitly. Config hashing,
pack-id/revision checking and cache envelope/structure checks stay on in both
modes. A source mismatch uses the unchanged builder, with the reason logged.

The loaded world subsumes all collision MeshData parsing: kDOP/LOD positions,
BodySetup primitives, transformed triangles and both BVH finalizations. Render
VSC conversion and Alice/animation preloading remain separate. An instance
cache would need portable reference relocation, deep arrays/strings, and the
CDO -> config -> archetype -> level ordering; raw property dumps are insufficient.

### Future per-sublevel files

W1 eager's ~379 MB world is still unsuitable for a resident Vita allocation;
this change does not implement partitioning or new streaming semantics. Each
ACC1 file has local tables, local array indices, a named level set and relocatable
package ordinals, with no references into another cache file. Thus the layout
permits one file per streaming sublevel. A future cooker must partition by owning
level, emit each local BVH/order/group set, and retain a stable global triangle
identity/tie order. Runtime would resolve each file's local package ordinals by
name against the shared linker (instead of requiring the whole loaded-package
order), attach/detach its geometry with streaming, and query the active BVHs in
the old global order. Cross-file nearest-hit/tie behaviour and all 900 bit rows
would need fresh proof. This is not achieved by loading the existing W1 file.

## Initial overlap normals (BL)

For a nonzero-extent sweep beginning inside an expanded triangle, there is no
entering plane. The former fallback used the original triangle normal, which
could oppose an escape through an edge of the Minkowski volume. The sweep now
tracks the closest clipping boundary, reports that boundary's normal for an
inward move and permits a move out of it. Positive-time hits keep
their existing entering normal. The synthetic edge-overlap test covers the
face/edge disagreement. At the attended stop, BlockingVolume_11 blocks west and
south; overlapping edge contacts on StaticMeshActor_210_SMC formerly also
blocked east. The live corner fixture checks east is clear and actual script
input escapes after the stationary fast-turn gate is resolved. No collision
owner is disabled, no shape is shrunk, and no pawn location rescue is used.

## Door-corner grazes and wall slides (CO)

A slide that ends against a jamb leaves the box *flush*: its face lies exactly
on the triangle's edge plane, and the next move runs along that edge. The sweep
reported that state as a t=0 hit with the triangle's face normal, so `slide_move`
removed the entire remaining delta and the pawn stood still for as long as the
stick kept it there. At the attended pad's first stop the box's -x face is on
BlockingVolume_11's jamb edge (`tri863`/`tri865`, x 34845.336, y 2352.749) and
the pawn held y 2345.64 for 20 frames while the stick asked for the diagonal
through the doorway.

The sweep now treats a t=0 contact at the nearest Minkowski boundary as a graze,
not a hit, when the move does not head into that boundary beyond the rounding of
the slide's own projection (1e-3 of the segment) and the box is within 0.05 uu
of the boundary. A face flatter than `WalkableFloorZ` (0.7) keeps the old
face-normal path, so a floor snap is bit-identical. `slide_move` projects a
wall's remaining delta onto the wall's *vertical* direction: a 3D projection
followed by dropping the rise leaves a residual component into the wall, which
the next sweep reads as still entering and which the corner-touch rule then
turned into a stop; the 2D projection is exactly tangential.

Measured on the owner's 25,343-row attended pad (host replay, same dt sequence,
device poses identical through the last common print): the replay is
bit-identical to the previous commit through f23506 and first differs at f23507,
the jamb. The recorded jamb pose with the recorded facing moves 0.00 uu before
and 19.49 uu after (until StaticMeshActor_210_SMC's hull behind the doorway
stops it with the jamb still on the west). `tests/unit/test_collision.cpp` adds
the flush-jamb sweep (fails on the previous commit) and
`tests/unit/test_live_pad_data.cpp` the recorded jamb replay; its
stationary-corner fixture's south probe now reports a graze, because the box
touches the jamb edge in x and -y stays outside the volume. The 900-tick paced
checkpoint route keeps all 900 pawn/controller/route bit rows and 16/16 stops.

## Stalls on the attended pads: collision stop or fast-turn gate (CU)

`tools/pad_stuck_class.py` splits every stuck interval of a `--pad-trace`
replay into frames where the stick asks for movement and the pawn does not
move, by cause: **blocked** (non-zero `Acceleration`, frame moved < 0.5 uu) or
**gate** (`Acceleration` zero and `|AngleBetweenInputAndPlayer| > 0.1` at zero
speed, so `AlicePlayerController.PlayerWalking.UpdateAccel` sets
`bShouldDoInstantTurning`/`bCannotMove` and the script zeroes the translation
itself). `tools/plot_stuck_spot.py` draws the path and the blocking triangles of
one window from an `AMR_MOVE_TRACE=1` replay.

Replaying the two attended pads on `d5f025c` (att17 with the device's own pad,
331/331 printed device poses identical): the eight att17 intervals hold the pawn
for 11.8 s, of which 19 frames are collision-blocked and 404 are the gate; the
four att15 intervals hold 13.2 s, 37 blocked and 376 gated. Every collision stop
is legitimate — the pawn pushes into a corner it cannot pass (att17 f835: the L
corner of `BlockingVolume_21`, `tri1057` n(-1,0,0) and `tri1075` n(0,-1,0);
f4006: the nook of `BlockingVolume_10` `tri855` n(-0.722,0.689,-0.058)
and the `StaticMeshActor_113127` moulding (nearest boundary 3.91 uu inside its
padding, normal (-1,0,0)); f4689: `BlockingVolume_42` `tri1691`
n(0.297,-0.955,0)) — and the pawn's own remaining move after the contact is
either zero or points back into a wall already contacted. The multi-second part
is the gate: the pawn turns at the cooked `RotationRate` while the camera-relative
input keeps rotating with it, so `|angle|` stays above 0.1 rad for 0.5-7 s.

Two collision-side mechanisms were measured and left unchanged, because each
one, alone, moved the session into a worse spot: (1) a tangential remainder that
re-hits the plane it rides at t=0 (same triangle and normal; 1.68 uu of slide at
att17 f3550, 0.15 uu at f4693) is dropped by the corner rule, and stepping the
box 0.05 uu off that plane is what `kContactNudge` was named for; with that
nudge the att17 replay first differs at f3549 and the pawn then sits in the
`BlockingVolume_10` nook for 3.1-6.5 s in place of the old 1.4 s. (2) The
velocity rescale in `phys_walking` squares the tangential speed of a shallow
slide (the pawn creeps at 24 uu/s along `BlockingVolume_12` at att17 f3635 while
the velocity it reports is still 50); reporting the moved vector instead keeps
the speed up, removes the last stops that let the gate turn the pawn, and the
replay then sits in that same nook for 10 s. Both want the gate's turn to be
finite first.

## Opt-in per-level qualification

ALC1 resident level blocks, offline cooking, no-rebuild eviction, and the open
legacy traversal-order parity gate are documented in [LEVEL_COLLISION.md](LEVEL_COLLISION.md).
The production default remains ACC1/global until that query-parity gate passes.
