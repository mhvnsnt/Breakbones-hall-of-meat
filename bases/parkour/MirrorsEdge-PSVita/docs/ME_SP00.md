# SP00 physical qualification (in progress)

The recorded runs use the supplied GOG 41238 packages, not the Roof Run demo.
Build and cook with `contracts/2026-12-16-me-sp00.contract.md`. Keep the data,
VPK, images and logs under the external data root `$D`. The runtime reads
`ux0:data/MirrorsEdge/sp00/SP00.vsc`, its `.views` and `.vsl` sidecars, and the
referenced VTX1 files. The ALC3 cook is a separate host check, not evidence
of collision queries on Vita.

## Live Runner Vision in SP00 and SP01

Rebuild the VSC and its VSL sidecar together for all three scenes. In the
supplied stages, the 250, 347 and 287 texture files keep their original bytes.
VSC1 version 3 flag 64 requires distinct material slots (flag 32). In a
marked file, the NUL-terminated name of every material with material bit 64
is followed immediately by its owner's NUL-terminated object path. The row
stays at 24 bytes. An older scene still loads with the preview switch and
has no per-actor color animation. The switch is only used outside gameplay.

The controller runs UpdateFaithOVisionFlag. Each active level supplies its
own TdLOIAddOn objects. Script sets up the cone, offsets, timers and groups,
and handles the activation and deactivation commands. The native update
publishes the resulting scalar after simulation. The renderer copies that
value after the preceding frame finishes. This reproduces the directional
and timed diffuse tint. It does not evaluate arbitrary PC material graphs.

The host case `me_runner_vision_sp00_slide_at_30_and_60` runs the intro,
jumps across the gap, checks all six duct materials during the slide,
then verifies the fade and a separate group activation. Set ME_SP00_DATA
and ME_SP00_ALC to exercise the game data. Set ME_SCENE_DIR to the cooked
SP00 folder to also exercise the geometry and opacity tests.

## First pass, 2026-12-16 13:46 +01:00

* Host: 1130 cases passed. The seven level models yielded 113 BSP triangles.
  ALC3 load, triangle count, corner hash and bounds checks covered 2601
  instances, 73 blocking brushes and 62 separate movement/checkpoint brushes.
* Scene: 27 movable bindings including the initially hidden actor, 480 material
  lists, 608 slots, 552 non-null and 533 active section overrides. The actor
  LOI flag and material parameters identified 98 draws. Square only forces
  the tint for inspection; it is not the gameplay controller.
* Physical Vita, 960x544, 300 frames per view, 60 warmup frames each.
  302 scene files read back byte-identical. Eboot SHA-256
  `fc2682c6f91b87a94ec9be81999edbac496f89ec600ed1f413b167b4896184ab`.
  Package load 29.430 s, VSC read 3.903 s (not total time to first frame).
  299 textures, 39721312 B uploaded, 29673336 B vertices, 5218146 B indices.
  View 0: 100779128 B heap used, 79691776 B user and 18874368 B CDRAM free.

| View | Interval median / p99 ms | Draws | Triangles | Vertex / fragment median ms |
|---|---:|---:|---:|---:|
| 0 | 27.497 / 27.841 | 604 | 214841 | 13.924 / 27.441 |
| 1 | 37.178 / 37.606 | 906 | 278725 | 18.600 / 37.127 |
| 2 | 25.370 / 25.729 | 533 | 168915 | 11.720 / 25.323 |

GPU columns are cumulative CPU-observed notification latencies, not additive
GPU stage durations. Use the view counts from the log: the first overlay
reported the entire scene triangle count. 900 frames in 27.31 s, 32.9 FPS
overall, zero presentation errors and zero new dumps. Title closed and
LiveArea verified. **Not a pass:** view 1 is below 30 FPS, the sky is dark
and large areas clip white. No PC grade in this build.

Evidence under `$D/reports`: `me-j2-device.log`, `me-j2-deploy.log`,
`me-check8-tests.log`, `me-col1.log`, `me-scene-7.log` and
`shots/20261216-1347{30,40,50}-me-j2-view{0,1,2}.png` respectively.

## Outdoor pass, 2026-12-16 14:04 +01:00

Three independent issues in the first pass:

* The 20000-unit far plane clipped the 816k-868k unit skydome. The far plane
  is now 1M. The offline pass checks the supplied `M_OscarSkyVert` graph and
  bakes the cloud alpha blend and mesh color gradient into linear RGB9E5.
* The unlabeled sample fallback used `_N`, `_S` or `_M` maps as albedo on
  233534 triangles. The new census finds none. 20 draws have no resolved
  diffuse texture; they are not omitted. This is not a general graph evaluator.
* A post pass alone cannot undo UNORM clipping. Apply the lower outdoor
  exposure clamp squared (0.25) before the first target. The v536 WorldInfo
  supplies 16 RGB slope/intercept pairs. `FTdToneMappingPixelShader` in the
  supplied SM3 cache at 0x6a061c8 samples them at 15/16 of the gamma-corrected
  coordinate. The existing independent-channel GXP consumes the new table
  without a London or W1 grade. No frame-dependent exposure adaptation yet.

Physical Vita, 640x363 internal, 960x544 display, bias +1. Same views
and warmup. 289 textures, 41588592 B uploaded. Eboot SHA-256
`5961268e1f33098be75b37b151b48f9fcfe4a7bf3927808970899cbb15a5626d`.
Package load 29.607 s, scene read 3.932 s. At view 0: heap used 100779776 B,
user free 77594624 B, CDRAM free 15728640 B.

| View | Interval median / p99 ms | Draws | Triangles | Vertex / fragment median ms |
|---|---:|---:|---:|---:|
| 0 | 30.055 / 30.597 | 630 | 208531 | 15.259 / 30.022 |
| 1 | 37.291 / 37.854 | 956 | 267987 | 19.922 / 37.230 |
| 2 | 27.277 / 27.669 | 552 | 162527 | 12.926 / 27.237 |

The sky is visible. Pixels with all three channels above 249 fell to
12.18%, 18.69%, 0.50%; some highlights remain clipped. 900 frames in
28.74 s, 31.3 FPS overall. **View 1 still fails.** Zero presentation errors,
zero new dumps, title closed, LiveArea verified. Evidence: `$D/reports/`
`me-j2b-{device,deploy,run}.log`, `me-check9-tests.log` (1131 cases),
`me-scene-9.log`, `shots/20261216-1406{03,13,23}-me-j2b-view{0,1,2}.png`.

## Game clock pass, 2026-12-16 14:09 +01:00

Same outdoor assets, resolution, camera sequence and LOD. Only the eboot
changed (SHA-256 `26d490efeba3721f6917a78cccb0d16cf3c11fb6e7bf411300acec23eb344c6d`).
The separate ME entry point had not requested game clocks. ScePower read
ARM/bus/GPU/crossbar 333/222/41/111 MHz before, 444/222/222/111 while
rendering and 333/222/41/111 afterwards. The crossbar request was rejected
(-2144665600); timings are for **111**, not 222 MHz crossbar.

| View | Interval median / p99 ms | Presented FPS | Draws / triangles | Vertex / fragment median ms |
|---|---:|---:|---:|---:|
| 0 | 17.538 / 17.832 | 56.85 | 630 / 208531 | 9.953 / 17.507 |
| 1 | 21.911 / 22.589 | 45.48 | 956 / 267987 | 13.039 / 21.877 |
| 2 | 16.683 / 16.730 | 59.94 | 552 / 162527 | 8.500 / 16.658 |

Per-view FPS uses 239 display intervals after warmup, not the overlay. All
900 frame IDs present, zero presentation errors or dropped measurements.
The abrupt camera cuts at frames 301 and 601 each cost five vblanks (83 ms).
The whole run took 17.16 s (52.5 FPS). This passes the **static-view**
throughput target, not a guarantee of 30 FPS in motion. Package load 29.462 s,
scene read 3.510 s. First view observed about 69 s after launch. View 0
heap used 100779776 B, user free 77594624 B and CDRAM free 15728640 B.
After renderer shutdown: 72373360 B heap used, 117440512 B CDRAM free.

## First live camera run (f93a482, 2026-12-16)

Original build on the physical Vita, before the masked-material and audio merges.
Preflight saved the prior eboot and found no shader mismatch. Readback
verified 295 data files (284 textures, VSC, views, VSL and eight collision
files) and the live eboot. `reports/me-j3-live1-device.log` is the full log.
Boot reported 29.201 s for the package stage, not the entire time to control.

The first camera was (-4805.43,-7903.79,5914.20), near 10. First-frame heap
used 118724608 B, free user memory 75497472 B and free CDRAM 22020096 B.
The 284 textures had zero missing levels. `vitacompanion` 1.07 accepted
`right-stick` (211,70) followed by `left-stick` (128,0), each held 0.85 s
and released. The view turned, then moved to approximately (-4728,-7894,5915).
This tests the pad path on hardware, not a hands-on tutorial playthrough.
Captures in `reports/shots/`:

- `20261216-170141-me-j3-live1-spawn.png`
- `20261216-170327-me-j3-live1-turn.png`
- `20261216-170331-me-j3-live1-move.png`
- `20261216-170400-me-j3-live1-closed.png`

**Performance failed:** 274 frames in 126.40 s (2.2 FPS), no pad or present
errors. Median draw/wait interval 12.35 ms, p99 23.65 ms, excluding the
world and binding pass. The HUD's 10 FPS was invalid: the estimator reused
the 100 ms simulation cap. START stopped the renderer. Clocks restored,
title closed, LiveArea verified, no new dumps, slot released at 17:04:16.

## Live CPU trial (2d4b5bd, 2026-12-16)

Same on-device data as f93a482. `reports/me-j3-opt1-device.log` records
377 presents, no present errors. The first and last timestamps were
109351125 and 130972731 us: 376 intervals at 17.39 FPS. At frame 300
the last 60 frames averaged 42.146 ms for the simulation (26.444 ms
animation) and 2.949 ms for scene sync. Nested timings overlap.

The view turned. The following sprint exited the title on an unbound
`ParticleSystemComponent.SetFloatParameter` in `UpdateStreakEffect`.
Clocks restored, LiveArea Start verified, no new dump, slot released
at 17:26:00. This is a failed sprint and frame-budget trial.

Host follow-up: `tools/me_check_input.py` reproduced the exit at tick 125.
With particle parameters registered, both the 212-sample input trace
and the new 94-sample sprint replay (peak speed 720) passed twice. After
sharing per-bone inputs the original 212 pawn and camera samples still
matched the pre-change executable exactly. The suite reported 1145 cases,
0 failed and 463 optional fixture skips. Hardware retest still required.
One run does not establish leak freedom.

Square pressed and released in views 0 and 2. The same obstacle turns red
in both captures; below row 90 the count of pixels with R>145 and G,B<60
went from 0 to 343 and from 0 to 616. This checks the material switch, not
automatic tutorial hints. Visual parity, moving gameplay, scripts, audio,
animation and streaming performance remain unverified. Title closed,
LiveArea verified, zero new dumps, FTP free, slot released at 14:11:38.
Evidence: `$D/reports/me-j2c-{code,run,device}.log`, `shots/20261216-`
`141047-me-j2c-view0.png`, `141048-me-j2c-loi0.png`, `141053-me-j2c-view1.png`,
`141059-me-j2c-view2.png`, `141100-me-j2c-loi2.png`, `141122-me-j2c-closed.png`.

## Live pad, GXM and SceAudio, 2026-12-16

Original build, physical console, same SP00 scene (286 textures, 773 masked
draws) and 13 AMB1 files in both runs. The new cook, eight collision files,
character set, FRA bank and stamp were read back. The two host graph hashes
matched the raw path independently for FRA and INT. The Vita accepted all
114431 cached bodies with no miss. This is not a measure of time to first
control: opening the ALC3 inputs and uploading the scene still take time.

| Build | Frames | Seconds | FPS | Notes |
|---|---:|---:|---:|---|
| df89d77, cast1 | 3647 | 141.54 | 25.8 | Includes a short FRA pause/resume check. Standard L/R masks were wrong. |
| e0d0d4c, pipe1 | 6836 | 170.88 | 40.0 | No pause. Includes idle, look, sprint, jumps, crouch, slide and landings. |

Pipe1 runs the next world tick alongside rendering the last captured pose.
It alternates two skin slots (+380928 user bytes, no extra CDRAM). Skin
itself still costs about 9.4 ms; that work is overlapped, not eliminated.
The last 4096 frame intervals had median 24.25, p99 43.44, max 92.12 ms.
These are wall intervals, not cast1's CPU draw timings. There were no pad
or presentation errors, no new dumps, and all four clocks were restored.
SceAudio accepted 8006 nonzero grains with no dropped frames or output
errors. There were **three underruns** around the first jump. This fails
the no-shortage audio check, and is not acoustic proof of dialogue.

Use L to jump, R to crouch or slide, START for pause, START+SELECT to exit
the renderer. With this vitacompanion build use `press l1` and `press r1`;
`press l` and `press r` succeeded as commands but did not exercise these
buttons. Standard `sceCtrlPeekBufferPositive` reads LTRIGGER/RTRIGGER.
Pipe1 recorded move 11 (jump), 15 (crouch), 16 (slide), then walking.
No claim of sustained 30 FPS in every area, natural challenge progression,
visible Celeste routes or completion of the tutorial. The isolated host
challenge probe explicitly starts a track, unlike the device runs.

Evidence in `$D/reports`: `me-j3-{cast1,pipe1}-device.log`,
`me-j3-cast1-readback.tsv`, `me-pipe1-{play,tests,verdict}.log`, and
`shots/20261216-1906{12,19}-me-j3-pipe1-{slide,landing}.png` respectively.
Pipe1 eboot SHA-256:
`cad9f951602e66b9e16a6dd623b13152a58e18f1f6c04ecd6a66cd1c17eda6b5`.

## Integrated pass (course8, c9face0, 2026-12-17)

Physical Vita with 166 MHz GPU crossbar (`rc 0`, restored to 111 MHz),
balanced two-lane skinning + 20 Hz distant Celeste staging, write-keyed
collision candidate validation, cached AnimTree sequence properties, persistent
`MEP1` profile + Options menu (`Performance 60 FPS` / `Quality 30 FPS`), and
the SP01 Vita adapter linked in. Host: 1,170/1,170 unit tests passed, 19/19
parkour probes passed, and `me_sim_perf` matched the bit-exact golden hashes.

* Deployed eboot SHA-256 `bf165344901e76eaf6a8a345dd96498891e8f172556410687881374ccc5a67a7`
  plus 13 AMB1 + 8 ALC3 files (SHA-256 readback match). `amb1=13 bodies=114431 misses=`.
* Skinning: **4.99–5.07 ms** Faith 1P alone (down from 9.3 ms) and **10.4–11.2 ms**
  with Celeste visible (down from 17.3 ms).
* Simulation tick: **16.3–16.5 ms** idle/spawn (script 3.46 ms, collision 4.47 ms,
  anim 4.94 ms) and **17.7–19.0 ms** in motion.
* Overall: 2,372 frames in 61.58 s (**38.5 FPS**, median **25.58 ms**, 1,107
  1-vblank frames, **0 present errors**, **0 dropped present observations**,
  0 pad errors). Audio: 2,950,144 samples, 2,649 nonzero grains, **0 underruns**,
  **0 shortages**, **0 errors**.
* Pause → Options menu rendered cleanly on hardware (`reports/shots/20261217-232146-me-j3-course8-options.png`).
  0 new dumps, clocks restored 333/222/41/111 MHz, LiveArea verified, slot released.
  Evidence: `$D/reports/me-j3-course8-device.log`, `$D/reports/me-j3-course8.vpk`.
