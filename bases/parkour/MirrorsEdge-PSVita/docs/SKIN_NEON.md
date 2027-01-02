# Opt-in CPU skinning experiment

`run.cfg skin_impl scalar|neon` defaults to scalar. Unknown values retain the
current setting. Set before render workers start; this selector is render-only.
The existing normal cadence is unchanged: pipeline 0 alternates normal turns,
pipeline 1 refreshes every slot every frame. No pose or gameplay rule changes.

Meshes build an immutable 48-byte packed vertex at load: position, precomputed
position factors, indices, original weights/sum and half UVs. No asset format or
shared converted data changes. Synthetic meshes without a packed stream retain
the scalar path. The body keeps the separate skin and actor transforms.

`skin_neon.h` blends four-component matrix columns with Cortex-A9 intrinsics.
Positions and byte-space normals retain influence order, invalid-bone filtering,
zero-weight semantics and the cancellation fallback. No approximate reciprocal,
sqrt or deliberate fused multiply-add is introduced. ARM64 scalar compilers can
contract expressions differently; compare with tolerance, never assume bit parity.
Non-ARM builds use the portable intrinsics subset; `AMR_NEON_PORTABLE` forces it.

Each lane uses a cached 64-vertex block then streams only owned destination
fields. It never reads GPU-visible memory or overwrites skipped normal words,
reserved bytes or secondary UVs. The two-slot retirement protocol is unchanged.
Extra packed storage is 48 bytes per mesh vertex, shared across instances; each
active lane uses 1536 bytes of stack scratch.

`skin_stress 0..32` adds that many copies of the first loaded NPC mesh to the
pipeline-1 skin dispatch. Copies have disjoint cached output, sample the first
NPC clip at frame/30, are never drawn and never enter the world. This measures
compute/lane scheduling, not extra uncached GPU traffic or real combat animation.
Nonzero stress is an experiment; pipeline 0 ignores it. Row vertex totals include
stress jobs; visible-row and NPC normal-frame counts exclude them.

Host tools:

* `amr_skin_bench mesh.vsk clip.van`: 900-sample error sweep and cached microprofile.
* `amr_pipeline_proof DATA 1 900 paced scalar|neon [extra-copies]`: actual game loop.
* `AMR_SKIN_CAPTURE=/absolute/new/file.bin` captures every submitted skin stream
  and its indices/projection; use a new file (the sink appends).
* `amr_skin_capture_compare scalar.bin neon.bin`: route error and a 960x544,
  untextured, two-sided normal-colour/depth diagnostic. It excludes near-plane
  crossing triangles and has no static scene, masks, textures or GXM shading.
  PPMs at frame 218 are written to the current directory. Pixel differences
  must be reported, not interpreted as a production image-parity pass.

The host microprofile separates pose, palette, normal palette, positions-only,
positions+normals, and cached copy. It cannot measure uncached writes, ARM PMU
cycles, GPU depth decisions or a Vita performance gain. Keep scalar as default
until the coordinator's console A/B accepts image/depth parity, p99/max wall
cycle and <=5 ms first-fight skin wall time. No hardware action is part of this kit.
