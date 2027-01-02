# Optional static-scene LOD sidecars

`lod 0|1` defaults to **0** in both scene and game mode. `lod_bias -8..8`
(default 0) is log2 of tolerated projected quadric/attribute error in pixels:
+1 tolerates twice the error. Bias 0 is the host quality candidate; console
image, popping, heap, CPU planner cost and p99 acceptance remain required.
It is not a triangle budget override and never silently deletes geometry.

## Offline cook

Run `amr_meshes` with its existing package, texture, bake and private output
arguments, adding `--source-map PRIVATE/source.csv`. This records exact
triangle-index intervals and cooked source sublevels alongside the unchanged
VSC. The normal converter path, including old VSC consumers, is unchanged.

```
amr_scene_lod_build scene.vsc source.csv scene.vsc.vsl [cell_size]
```

The default cell size is 2,048 UE units. Triangles are partitioned per source
draw, source sublevel and spatial cell. LOD0 retains every oriented source
triangle, including duplicates. MIT meshoptimizer 0.25 (vendored host-only
simplifier and allocator) uses position and diffuse/lightmap UV quadrics to
target 50% / 20% indices, without changing **any vertex bytes**. Topology,
UV seams and chart/material ownership constrain the achievable ratios;
small disconnected parts can remain above the requested target. Cross-draw
coincident points and artificial cell boundaries are explicitly locked.
Original open borders retain the simplifier's topology constraints rather
than freezing every foliage-card edge. Blended and bound draws remain exact.
No sloppy simplification, component pruning, impostors or atlas rebake occurs.

Far merge groups are prepared offline by diffuse texture, material flags,
final irradiance page and binding. Blends retain their original draw identity.
Clusters retain their own sublevel, AABB and LOD choice even when their draws
share a merge group. This static VSC renderer does not add streaming-level
visibility or GPU eviction; those pre-existing limitations remain.

## VSL1 version 1 (little endian)

Header (56 B): magic `VSL1`, u32 version=1, SHA-256 of the entire source VSC
(32 B), u32 counts for levels, groups, clusters and indices. Then length-prefixed
level strings; u32 representative source-draw indices for groups; 72-byte
clusters; u32 global vertex indices. A cluster contains u32 draw/group/level,
float lo[3]/hi[3], then three (u32 first/count, float absolute error) records.
There are no new vertices or shader variants. The loader validates source
identity, bounded tables, finite conservative bounds, draw/chart ownership,
merge state and exact LOD0 triangle multisets. Missing/malformed/stale sidecars
fail closed only when `lod 1` is requested. VSC v1/v2/v3 remain readable.

## Runtime

The upload keeps original vertices and remaps irradiance UV2 once. The LOD
path allocates an index buffer sized for the full LOD0 set: U32 by default,
or tightly packed U16 with `lod_index16 1`. The non-LOD path is already U16. A six-plane positive-vertex AABB test precedes screen-error
selection; the nearest AABB distance makes a camera inside a cluster use LOD0.
Projection factors are computed once per frame, using squared distances and
errors. A 20% deadband applies to both refinement and coarsening thresholds.
Invisible clusters remember no LOD history; bound draws bypass static culling
and retain the normal live-transform/visibility path. No world state changes.

The planner rewrites merged index spans only when the selected set changes,
after `wait_previous_frame` retires the previous GPU read. It groups in linear
time, without frame-time vertex copies or simplification. Per-source blended
centroids, depth states, opaque/masked/blended order and HSR programs survive.
U32 GXM submission is covered by the actual production command sink, including
indices >65,535, not merely a separate host reimplementation.

`amr_scene_lod_proof` executes the shared loader/planner then the existing host
rasterizer at 960x544. It emits off/on PNGs, runtime counts and cluster choices.
`AMR_LOD_HISTORY=PRIVATE/history.txt` carries hysteresis between sweep poses.
Base-level software texture filtering is not GXM trilinear/image parity proof.
Use `tools/console/sessions/dm-lod-scene.json` with host-only `make-session`;
the scene pack adds both digest-checked sidecars and exact `expected_files`.
