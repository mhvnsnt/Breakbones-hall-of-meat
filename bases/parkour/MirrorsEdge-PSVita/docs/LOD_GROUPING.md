# Separate LOD selection from draw grouping

The existing VSL1 files, vertex bytes, six-plane cluster culling, projected-error
selection and bias/hysteresis stay unchanged. The opt-in `lod 1` path accepts:

| Key | Default | Meaning |
| --- | --- | --- |
| `lod_merge 0|1` | 1 | 0 emits each visible static cluster separately; 1 uses the baked material/atlas group. |
| `lod_index16 0|1` | 0 | 1 splits selected triangle spans until max global vertex minus min is at most 65535, subtracts min and rebases the GXM vertex stream. |
| `lod_merge_extent 0..1000000` | 0 | Maximum union-AABB extent on each world axis, in UE units, for combining static clusters; 0 is unlimited. |

Parsing is strict, finite and leaves the previous value on invalid input. Keys
are scene/game settings loaded before upload. A caller changing grouping options
on a live planner must request a forced rebuild. `lod 0` ignores these settings;
`lod 1` with defaults reproduces DM. Startup logs identify all three settings,
and the console evaluator rejects a missing or mismatched grouping identity.

Groups and clusters retain their original stable traversal order. A merge flushes
before a cluster would exceed the cap. An individual cluster may itself exceed
the requested extent: the cap prevents a larger union, without clipping or
subdividing its geometry. Bound and blended source groups remain whole (except
necessary U16 range splits), retaining source centroids and the original depth,
class and transparent ordering. Existing source-local U16 ownership means each
triangle always fits a U16 range; no vertices are duplicated or truncated.

With merged U16 and unlimited extent, the planner covers each static group's
triangle vertex intervals with the minimum number of 65536-address windows.
Start at the lowest uncovered vertex, take all triangles ending within +65535,
then repeat. Any solution covering that vertex starts no later; extending that
window rightward cannot hurt subsequent coverage. No vertex copies occur.
Cluster/cell traversal and triangle order remain stable within each window,
preserving local runs from the spatial cook. Vertex-range constraints can still
combine distant cells; this is not a strict world-space extent bound. Capped,
unmerged, bound and blended paths retain DQ's ordered splitting instead.

U16 uploads now use tightly packed two-byte indices, with element-based offsets
and stream rebasing, in a real 2*N-byte GPU allocation (U32 remains 4*N).
The existing non-LOD VSC path already uses U16. Planner/sidecar CPU storage
remains uint32_t; no claim of halving total scene or CPU memory is made.
All rewrites follow `wait_previous_frame`, before the next GPU submission.

SGX hypotheses (device measurements required):
- Disabling far merges keeps a draw's coverage local to a cluster. This can reduce
  broad tile lists and avoid cross-cluster ISP/HSR interactions, at the cost of more
  state submissions and parameter records. It cannot remove fragment coverage.
- Relative U16 indices reduce index-fetch bytes and change the index decoder/vertex
  base. This may improve bandwidth/cache pressure, but does not itself change tile
  coverage, material classes, depth state or the opaque shader's HSR eligibility.
- Capping merged world bounds trades some batching savings for smaller spatial
  unions/tile lists. World size is only a locality proxy, not a screen-tile bound:
  nearby or elongated clusters may still cover much of the screen.
- Equal selected triangles and states constrain coverage differences; they do not
  prove equal SGX scheduling, partial renders, internal HSR order or completion time.

`dq-lod2-scene.json` is one eight-arm host-stageable kit: five W1 variants over
v0/v1/v4, plus L1 baseline/DM/unmerged-U16 controls. Each view holds 360 frames,
discards 60, uses scale .85/post, HSR1, GPU present sync and deferred logs. L1
split/cap host proofs are also produced; those two variants have no device arm
in order to respect the eight-arm ceiling. The coordinator owns any device run.

Host proof extends the actual production GXM sink for U16 contents and rebased
streams, tests range splitting/capping and canonical reconstructed triangles,
and renders all four regroupings at all four poses. The proof tool optionally
accepts merge/index16/extent after its legacy arguments and emits a canonical
sorted global-triangle + texture/flags/irradiance/binding ledger for exact comparison.
Software PNG identity is not GXM image or performance acceptance.

## DR device kit and evidence limits

`dr-lod16-scene.json` has six arms: W1 v0/v1/v4 with LOD0, DM U32,
merged U16, merged U16 bias+2; L1 LOD0 and merged U16 controls. Host proof
also covers L1 DM/U16 at both biases. HSR1, GPU present sync, .85/post,
360 frames/view and discard60 apply throughout. Host-stage with make-session;
no device action belongs to this implementation task.

DQ's equal-batch 3 ms vertex / 12.5 ms fragment completion differences establish
an index-format association, not its microarchitectural cause. U16 halves
submitted index bytes; index bandwidth/cache pressure is a plausible hypothesis.
Completion timestamps include scheduling and waits, not exclusive shader time.
No public SDK statement found says U32 disables a vertex cache or doubles PB
records. Unchanged geometry/state does not guarantee identical TA scheduling.

Primary references (consulted 2026-11-16):
- [VitaSDK GXM](https://docs.vitasdk.org/group__SceGxmUser.html) exposes both
  formats but gives no U32 cache/performance guarantee; local header
  `arm-vita-eabi/include/psp2/gxm.h` lines931-934 documents index-source modes.
- [PowerVR vertex/index guidance](https://docs.imgtec.com/performance-guides/graphics-recommendations/html/topics/optimising-vertex-and-index-buffers.html)
  recommends cache-efficient geometry order; it does not establish an SGX U32 penalty.
- [PowerVR parameter buffer](https://docs.imgtec.com/performance-guides/graphics-recommendations/html/topics/the-parameter-buffer.html)
  describes TA-generated tile/vertex lists in system memory, without a format-size rule.
These generic PowerVR documents are not SGX543-specific counter evidence.
Distinguish hypotheses with device counters: index bus traffic/cache misses,
vertex invocations/reuse, PB peak/partial renders, and exclusive phase timings.
Until then, neither cache-disable nor PB inflation is an established explanation.
