# W1 scene qualification (host kit, device qualification pending)

`tools/console/sessions/dd-w1.json` declares six bounded arms: W1 baseline,
no spatial culling, scale .75, cheap ungraded upscale, nearest 50% of visible
draws, and L1 control. Every W1 arm holds five BG cameras for 300 frames each,
discards 60, and exits after the list. The loop fails after 210 seconds from
load start; the coordinator driver also bounds each arm to 240 seconds.
There is no world, animation, script tick or audio output in qualification mode.

New keys (all inactive without an explicit scene qualification key):

* `scene_view x y z yaw pitch hfov`: repeat up to 32 times; UE units, angles in degrees.
* `scene_view_frames N`, `scene_warmup N`: require hold > warmup >= 0.
* `scene_path PATH`: selects a staged scene; default L1 filename is unchanged.
* `scene_draw_percent 1..100`: retain nearest ceil(N * percent / 100) visible draws,
  ranked by squared AABB-centre distance, with stable draw-index tie breaking.
* `scene_global_batch 0|1`: default off; control uses the existing global material
  batching, culling off, so its submitted work matches att17/18 (78 batches).

In qualification mode `scene_cull` gates conservative six-plane draw-AABB
culling, while face winding stays enabled. In game mode it retains its existing
face-winding meaning. Existing `render_scale`, `grade_mode`, `display_gamma`,
`vsync` and `display_buffers` are forwarded before renderer initialization.
Ordinary scene mode retains its previous defaults when these new keys are absent.
Bound actors freeze at their cooked baked transforms in this static experiment.

The baker's `--irradiance-divisor 2` samples at half the selected source-grid
frequency, with private gutters and an adjusted UV affine; default 1 is unchanged.
Atlas width expands to fit the largest chart, up to GXM's 4096 limit. W1's
2x grid exceeds that limit and 1x costs 192 MiB. The staged 1x/divisor-2 variant
costs 48 MiB, with 70.45 MiB total texture upload. This trades filtering detail
for memory; console banding/quality acceptance remains required.

The draw AABBs are coarser than BG's per-section CSV bounds. Baking also splits
charts into more draws. Use `amr_scene_qualify scene.vsc x y z yaw pitch hfov
[textures] [global]` for the exact runtime submission expectation. Do not label
these counts as BG's 375-batch census. The sweep changes material distribution
and does not model an actual LOD; two points provide only a local cost slope.

Logs identify view ranges, frame-work min/median/p99/max, unclamped CPU frame
intervals, scene draws/batches/triangles, every GPU notification observation and
presentation frame/vblank deltas. GPU completion is CPU-observed latency,
including observer scheduling, not hardware GPU timestamps. Match notification
and presentation frame IDs to the view ranges and remove warmup by frame ID.
The final presentation callbacks are drained during shutdown. Missing GPU
observations, incomplete views and missing present evidence fail scene recording.

Host-only staging, after committing and building the candidate:

```
python3 tools/console/driver.py make-session --base BASE --out PROOF/session \
  --session-name dd-w1 --template tools/console/sessions/dd-w1.json \
  --candidate HEAD --repo PRIVATE --worktree PRIVATE --no-build --no-cook \
  --vita-build PRIVATE/build/vita-dd --host-build PRIVATE/build/dd \
  --assets-root PROOF --scene PROOF/scene-fit/Chapter1_W1_worst.vsc --stage-pack
```

PROOF contains `control/Chapter1_L1.vsc`, adjacent converted texture directories,
and passed `unit.log`, `ctest.log`, `render-trace.log`, `console-scene-tests.log`.
The scene branch of make-session stages only the two scenes, their named
textures, GXPs and content-id marker. It verifies every copied hash, writes arm
configs/bindings and READY.json. It requires an explicit clean private worktree
and prebuilt candidate; it does not build game caches or use shared data outputs.
The generic game-session path and its cache gates remain separate and unchanged.

Coordinator only: use the generated session with `bind`, `plan`, `prepare`,
`install ARM`, `run ARM`, `restore`, `summary`. Review the slot deadline for all
six arms. No device performance acceptance follows from READY.json.

## Game mode at W1 PlayerStart

For a game-mode run starting at `Chapter1_W1_P` PlayerStart, cook
`Chapter1_W1_spawn.vsc` with the initial VoT geometry and the VoT_06b
fight-area geometry. The static `Chapter1_W1_worst.vsc` benchmark focuses on
MHGATE and VoT_06b. Its aggregate bounds enclose PlayerStart even though it
omits the opening corridor meshes.

Build the host targets `amr_meshes` and `amr_scene_lod_build`. With
decompressed UPKs in `PACKAGES` and the matching converted diffuse and
lightmap textures in `SOURCE_TEXTURES`, run:

```sh
python3 tools/cook_w1_spawn_scene.py --build build/host --packages PACKAGES \
  --textures SOURCE_TEXTURES --out PRIVATE/w1-spawn
```

Review the cook's missing-texture diagnostics before staging. The output has
the scene, its matching `.vsc.vsl` sidecar, and the `vita-textures/` directory.
For an authorized game-mode test, stage those under `ux0:data/amr/` and set
`scene_path ux0:data/amr/Chapter1_W1_spawn.vsc` with `lod 1`. The source map
in the output records which sublevels contributed triangles. As with other
static VSCs, runtime streaming does not toggle the baked sublevels.
