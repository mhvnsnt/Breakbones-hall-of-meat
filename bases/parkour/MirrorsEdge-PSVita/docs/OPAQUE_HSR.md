# Opaque HSR experiment (host only)

`run.cfg hsr_opaque 0|1` is strict and defaults to **0** in scene and game.
It requires a new executable and all nine `*_opaque.gxp` images. Console image
parity and paired tail timing must be accepted before changing that default.
No console or PC-game operation is part of this implementation/proof.

## Programs and state

With the switch off, the old program/uniform/submission path is retained.
With it on, plain/lit/character programs use the corresponding no-discard
variant for opaque and blended draws; masked materials and the font retain
alpha test. Grade selections fragment/fragment_lean/post/off use their own
matching lit/character binaries. The post quad already has no discard.

No-discard programs have **independent uniform handles**: removing alpha test
changes compiler constant allocation. Cutoff writes are omitted; sampler indices
are validated against the original family at load. Startup rejects any opaque
GXP whose firmware `sceGxmProgramIsDiscardUsed` is true. The offline compiler
logs this flag as well. Every patched program is released before unregistering.

Opt-in global passes cover the scene, Alice, outfit and NPCs: opaque first,
masked second, blended last. Within each class original submission order is
stable. Today's scene distance sort and scene/body/outfit/NPC translucent
sequence are retained (there is no new cross-object translucent sort).

Solid geometry has depth LESS_EQUAL, writes enabled, no blend; blended geometry
keeps depth testing and disables writes. Culling is unchanged. With GXM two-sided
state DISABLED, front depth/stencil state applies to both orientations, including
cull-none materials; a material's two-sided flag controls culling, not separate
back-face ISP state. There are no shader depth writes, stencil tests, or visibility
buffer overrides. The clear quad uses ALWAYS at z=1, writes depth, and now also
uses no-discard under the switch. The overlay uses ALWAYS/no write and still
requires alpha test. No depth/cull/ISP change beyond choosing no-discard is needed
for the opaque path to be eligible. HSR efficiency remains a device hypothesis,
not a guarantee inferred from shader metadata.

## Measured host census

`amr_hsr_census scene.vsc textures out x y z yaw pitch hfov cull preserve`
reads a VSC and the same production batcher, bounds test and software rasterizer.
Use preserve=1/cull=1 for DD W1; preserve=0/cull=0 for L1's global batching.
It writes four PNGs, owner/index maps, material draw CSV and counters. Screen
coverage is sampled at 816x462 (.85); negative screen-area rejection is the host
winding control. Base-mip bilinear alpha is an approximation to GPU trilinear.
Bound scene draws are frozen as in the qualification kit; characters are excluded
from this static census but included in the command trace and game kit.

| View | opaque / masked / blended draws | triangles O / M / B | masked projected union | final masked owner |
|---|---:|---:|---:|---:|
| l1 | 48 / 11 / 19 | 71646 / 36182 / 1059 | 44.03% | 15.82% |
| w1-0 | 677 / 103 / 8 | 618758 / 176721 / 6804 | 76.27% | 15.20% |
| w1-1 | 45 / 15 / 3 | 87106 / 48011 / 5060 | 93.56% | 0.00% |

Projected union includes hidden geometry and alpha holes; final owner is the
visible post-alpha/depth share (blended owners take precedence). Neither is a
hardware fragment-count measurement. Per-draw flags/names are retained in CSV.
Only `kMaterialMasked` / `kAliceMasked` need alpha test. Opaque diffuse alpha can
encode material data (notably IntSmallProps), and blend factors consume alpha
without requiring discard. Masked foliage remains masked; no graph is guessed
from a texture's apparent opacity. VSC flags are authoritative for this subset.

All three natural renders and all three alpha=1 constructions are byte-identical
on/off, across the entire image, thus also opaque-only regions. Host comparison
proves order/alpha semantics, not firmware fp16 fusion or hardware pixel parity.

## Shader cost

Firmware SDK3/shacc r13225 compiles these deterministically in an isolated
emulator. Exact instruction words and allocation headers: external proof
`shader-stats.json`. Primary instruction counts are static, not cycle counts;
all programs have zero secondary instructions.

| Source family | original B / instructions | no-discard B / instructions |
|---|---:|---:|
| tex_f | 456 / 14 | 328 / 6 |
| tex_lit_f_lean | 1112 / 64 | 1008 / 56 |
| tex_lit_f_nograde | 960 / 53 | 856 / 45 |
| tex_lit_f | 1064 / 54 | 952 / 47 |
| tex_lit_f_post | 872 / 42 | 744 / 33 |
| tex_char_f_lean | 996 / 57 | 888 / 49 |
| tex_char_f_nograde | 828 / 44 | 720 / 36 |
| tex_char_f | 940 / 46 | 832 / 40 |
| tex_char_f_post | 756 / 35 | 640 / 28 |

## Other overdraw and cost model

At .85, P=816*462=376,992 scene samples; display D=960*544=522,240.
Before hidden-surface removal, scene shader work scales as sum(A_i*C_i), where
A_i is covered pixel samples per primitive and C_i its shader/fetch cost. HSR
can replace hidden opaque shading with visible opaque samples, but masked alpha
and translucent work persist. Partial renders/tile boundaries can limit savings.
- l1: host pre-depth raster samples O/M/B=[1288407, 208833, 1769]; O+M=3.97x screen coverage.
- w1-0: host pre-depth raster samples O/M/B=[2993285, 880383, 1200]; O+M=10.28x screen coverage.
- w1-1: host pre-depth raster samples O/M/B=[1824898, 1194805, 0]; O+M=8.01x screen coverage.

These are raster coverage proxies, not SGX issued fragments or speedup estimates.
The high masked projected union of W1 v1 is completely hidden in this host pose:
opaque HSR is valuable without pretending the foliage shader can discard nothing.

The existing clear is geometry: up to P shader invocations, one white fetch,
then scene depth writes; under HSR it may be eliminated where covered by opaque.
The post/upscale is one display-size quad, 43 primary instructions and one read:
D*43=22,456,320 static instruction instances/frame, excluding execution pairing.
No additional fullscreen pass is introduced. Scene target write+post read is at
least 8*P=3,015,936 bytes/frame plus 4*D=2,088,960 display bytes, before cache,
compression, tiling and depth effects; bilinear taps can exceed unique traffic.
The overlay draws one font batch, up to 512 glyph quads of 16x16 display pixels:
131,072 raw sample bound before clipping, overlaps and alpha rejection. It follows
post; no scene-scale benefit applies to it. It must keep discard for glyph holes.
Blended rain/light sheets retain source-alpha/additive/modulate state, never
migrate into opaque; they still cost shading after depth test. The VSC may omit
unrecovered material graph behavior: flag correctness is not complete PC fidelity.
Foliage's two-sided masked layers incur texture/alpha costs plus repeated shading;
merging reduces draw setup, not these covered samples. No depth prepass is added.

## Coordinator kit

Tracked templates: `tools/console/sessions/dl-hsr-{scene,game}.json`.
Use `driver.py make-session --candidate <commit> --worktree <private> ...`.
The scene template has W1 off/on (two DD views each) and L1 off/on (one pose),
360 frames/view, warmup60; .85/post, present_sync gpu, present_log deferred,
scene_gpu_log deferred. Last frame is drained and included in observations.
Frame-tagged notifications and per-view min/median/p99/max remain CPU-observed
upper bounds, not GPU timestamps. No loop notification file/stdout flush remains.
The game template has the paced checkpoint L1 route pair, 900 ticks, dt1/30,
pipeline1, .85/post, present_sync gpu and deferred presentation logging. Host
bit reference and hsr0/hsr1 equality are mandatory. Both kits pin every staged
shader, executable, asset and expected_files. Their evaluators reject wrong HSR
identity; scene evaluation additionally requires every notification and summary.

The generated kits and READY records live in the external task proof directory.
Make-session/bind are host-only. Do not call prepare (including --dry-run), acquire
a device slot, install or run anything as part of this host task. Coordinator
acceptance needs matched screenshots and p99/max/missed-vblank measurements;
median improvement alone does not authorize changing the default.

## Console A/B and default (2026-11-16 00:22-00:40, Vita)

Scene kit, GPU fragment-completion medians, hsr_opaque 0 → 1:
- W1 v0: 67.08 → 38.49 ms;
- W1 v1: 29.89 → 17.09 ms;
- L1 control: 29.69 → 16.66 ms, the one-vblank floor.
Vertex medians are unchanged (24.1/24.8, 6.6/6.9, 4.3/4.5 ms).

Game kit, paced L1, pipeline 1, present_sync gpu:
- GPU notification `submit_to_fragment_done` median 30.69 → 20.71 ms;
- gpu_wait p99 28.16 → 11.91 ms;
- frame p99 33.67 → 19.77 ms;
- wall cycle median 18.16 → 18.13 ms (now CPU-bound);
- 900/900 bit rows in both arms.
The coordinator changed the default to 1 on these tails plus the
byte-identical host renders. **Open:** a device stills comparison on/off on
the next game session.
