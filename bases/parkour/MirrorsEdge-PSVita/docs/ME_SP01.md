# SP01 host audit - GOG 41238, v536/43

For the subsequent **19-map cook, gameplay replay and Vita handoff**, see
[Edge_Start host receipt](ME_SP01_ZONE0.md). The estimates below are the
earlier cold-load audit, not the final scene measurements.

**Keep the shared maps, release Pt1, then load Pt2.** The authored transition
already has this order. Simultaneous Pt1 + Pt2 would need **132.25 MiB of
static GPU allocations alone**. The initial scene needs 93 MiB at the current
texture cap. Start with 128 px diffuse mips (80 MiB modeled), not a full
second scene in memory.

Host evidence, 2026-12-16, base `e02ef83`. No target run, gameplay trace or
frame-rate claim. The numbers describe independent, cold-loaded package sets,
not measured concurrent allocations or proof of asynchronous activation.

## Reproduce

From the repository root under Ubuntu 24.04 / WSL, Python 3.10+ with liblzo2:

```bash
export PYTHONUTF8=1 PYTHONIOENCODING=utf-8
D=/mnt/e/PSVita/Mirrors-Edge/MirrorsEdge-Data
B=$D/wt-sp01-build
O=$D/wt-sp01-out
cmake -S . -B "$B" -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_PREFIX_PATH="$D/deps/usr" -DCMAKE_CXX_FLAGS="-I$D/deps/usr/include"
cmake --build "$B" -j 8 --target me_sp01_audit me_cook_scene me_cook_collision amr_unit_tests
(cd "$B" && ./amr_unit_tests)
python3 -B tools/me_sp01_graph.py "$D" "$O"
python3 -B tools/me_sp01_graph.py "$D" "$O" --audit "$B/me_sp01_audit" --jobs 3 --edge-only
python3 -B tools/me_sp01_graph.py "$D" "$O" --report --edge-only
```

One closure: `"$B/me_sp01_audit" "$D" "$O" zone0`. To include the **next**
map, also run the driver with `--audit "$B/me_sp01_audit" --jobs 3 --zones
escape{0..8}` and then `--report` without `--edge-only`. The optional pass
reports failures for five incomplete SP01b sets (probe exit 3, driver nonzero);
do not treat these as passes. A fatal error (probe exit 1) is not a budget.
Use fresh external output for a different game revision. The driver rewrites
its expanded files and reports. No local game files belong in Git.

`graph.txt` records export IDs, full manifests, positions, volume membership,
streaming deltas and source/output -> target/input edges. `report.txt` joins
the graph, budgets and binding gaps. `budget.tsv` has byte counts. Inside each
zone: `levels.tsv` per package, `classes.tsv` adopted actors vs all exports,
`objects.tsv` object paths/IDs, `textures.tsv` VTX1 manifest, `roots.txt`,
`natives.tsv`, `sites.tsv`, `missing.tsv`. The tests passed **1,134 cases,
0 failed checks**. The retail-only acceptance checks are in the two tools;
unit tests do not depend on the owner's data.

## What SP01 contains

The folder is not a residency unit. `DefaultGame.ini:642-663,1012` separates
`SP01a` (`Edge_p`, `LoadLevel_Edge`, `Edge_Start`) and `SP01b` (`Escape_p`,
`LoadLevel_Escape`, `Start`). Both select `TdGame.TdSpStoryGame`. Of 332
files / 1,240,087,533 B, 90 are `.me1` (601,941,998 B), 90 are `.umap`
(601,900,447 B), and 152 are `_LOC_*.upk` (36,245,088 B). Do not assume
the two map variants are byte-identical. We used `.me1` and INT config,
not localized voice overlays. `Edge_p.upk` is the **expanded** 6,953,070 B
copy of `Edge_p.me1`. Its 24-map union on disk is only 189,796,244 B.

### Edge map membership

The persistent `WorldInfo` export #3219 has 23 `LevelStreamingKismet`
references. Below, numbers are **one-based export IDs in Edge_p**, not
instance suffixes. Add `Edge_p` itself to every row. Activation is by group,
not guessed from suffixes (in particular, `Edge_Pt2_Spt` is present at spawn).

| Group | Sublevels | Role / evidence |
|---|---|---|
| Shared (9) | #1008 `Edge_Bac`, #1012 `Edge_Bac2`, #1011 `Edge_Ext_Lgts`, #1023 `Edge_Pt1-Pt2_Slc`, #1009 `Edge_Pt1-Pt2_Aud`, #1010 `Edge_Pt1-Pt2_Slc_Lgts`, #1014 `Edge_LookAt`, #1018 `Edge_SB01_Mus_`, #1007 `Edge_Pt2_Spt` | Background, light, connector geometry, audio, music, look-at, AI and finale script |
| A (7) | #1005 `Edge_Pt1`, #1006 `Edge_Pt1_Art`, #1015 `Edge_Pt1_Lw`, #1017 `Edge_Pt1_Bac`, #1013 `Edge_Pt1_Bac2`, #1022 `Edge_Pt1_Spt`, #1021 `Edge_Pt1_Aud` | First roofs, dressing, background, crowds, kinematics, sound |
| Intro (2) | #1019 `Edge_Pt1_Bac3`, #1020 `Edge_Pt1_CS` | Intro background and cinematic |
| B (5) | #1024 `Edge_Pt2`, #1025 `Edge_Pt2_Art`, #1016 `Edge_Pt2_Lw`, #1027 `Edge_Pt2_Bac`, #1026 `Edge_Pt2_Aud` | Second roofs, dressing, background, sound |

Excluded: `Edge_Pt1_Peds`, `Edge_Pt2_Peds`, `Escape_Intro-Off_Slc`,
`Escape_Off-R1_Slc2`, `Escape_R1-St1_Slc` and the three `TT_*_p` maps are
in neither story `WorldInfo`. The music with a trailing underscore is real:
`Edge_SB01_Mus` (no underscore), `Edge_SB02_Mus` and `Edge_SL01_Mus` belong
to Escape. Ten extra Kismet descriptors in `Edge_Bac`/`Edge_Pt1`/`Edge_Pt1_Bac`
do not add ten persistent levels.

Three `Engine.LevelStreamingVolume` exports, **not** `TdStreamingVolume`,
all serialize `bDisabled=1`, `SVB_LoadingAndVisibility`. Their reverse
`EditorStreamingVolumes` lists agree: #1028 = #1007/1026/1024/1025/1027,
#1029 = #1022/1021/1005/1006/1017/1013, #1030 = #1008/1012/1023/1009/1011/1010.
None of the 23 descriptors overrides initial load/visibility flags. Do not
activate these sets by testing the player's position alone.

### Checkpoint and transition graph

`TdCheckpoint.StreamingLevels` has three distinct sets. Each matches a
`SeqAct_StreamingZone` by both names and object references. Those zone
actions have **no incoming output pin** in the persistent sequence; a
checkpoint's load set is not evidence that its zone action fires on touch.
The tools check the independent `MultiLevelStreaming` deltas against the
checkpoint sets. `DefaultGame.ini:648-651` exposes only the four starred
checkpoints in the menu. The persistent checkpoint is authoritative: the
additional `Edge_Pt1_CS` #227 `After_Intro` has 16 **null** level references.

| Checkpoint (weight, persistent ID) | Restore set | Incoming event -> `SeqAct_TdCheckpoint` | Explicit skipSaveToDisk |
|---|---|---|---|
| `Edge_Start` * (0, #1802, default) | Z0 #1283: shared + A + intro | loaded #1356 -> #1298 | no |
| `After_Intro` * (5, #1797) | Z1 #1281: shared + A | `IntroCS_Finished` #1327 -> switch #1289 -> #1299 | no |
| `Before_Balance_Walk` (10, #1799) | Z1 | touch #1998 -> #1293 | yes |
| `After_Balance_Walk` (15, #1803) | Z1 | volume #1931 -> #1295 | yes |
| `News_Chopper` (20, #1804) | Z2 #1282: shared + B | touch #2000 -> switch #1288 -> #1294 | no |
| `Cops` (25, #1800) | Z2 | touch #1996 -> #1292 | yes |
| `Rooftop_Action` * (30, #1798) | Z2 | volume #1930 -> #1296 | yes |
| `SWAT_Response` * (40, #1805) | Z2 | touch #1995 or #1354 -> #1300 -> #1297 | no |
| `SWAT_Response2` (40, #1801) | Z2 | `Activate_SWAT2_Checkpoint` #1334 -> #1291 | yes |

1. Default spawn #1802 is `(32206.53, -4798.87, 15277.21)`. `IntroCS_Finished`
   #1331 -> #1279 **Unload** removes the intro pair. The independent save path
   above is not the unload command.
2. Trigger #2000 `(-7512, -2216, 5804)` -> `SeqEvent_Touch` #1346 ->
   `DisableLoadFromLastCheckpoint` #1274 -> #1280 **Unload A**. Its `Finished`
   output -> #1278 **Load B**, also requesting the already-shared `Edge_Bac`
   and `Edge_Bac2`. The intermediate set is exactly the shared nine plus
   `Edge_p`. Another output from a different event on that same trigger
   updates `News_Chopper`. Do not wait for the later `Cops` checkpoint to load.
3. Trigger #1999 `(-8671, -5660, 7371)` -> #1343 ->
   `SeqAct_TdBlockWhileLoading` #1290. `Finish_Level` #1329 -> fade #1306
   and `Final_VO_Finished` #1333 feed switch #1284; its second link and
   `CS_Outro_skipped` #1328 feed #1285. Link 1 -> `TdLevelCompleted` #1315
   names **`Escape_p:Start`**. Equal checkpoint weights are not an ordering.

### Edge census

Actors are from `World::adopt_levels`. Seq/ops count level-owned `Sequence`
objects and `SequenceObject` descendants including variables and sequences,
not activations. Mesh/skin/wave pairs are exports / distinct case-folded
paths. A path is an identity estimate, not proof of byte equality. Source
textures count distinct Texture2D + LightMapTexture2D paths; VTX1 counts the
files actually selected for the static scene (package/export keys, sky and
repacked atlases). LOD0 is the sum over mesh exports, not instances.

| Set | Maps | Actors | Seq/ops | StaticMesh | LOD0 tris | Placed components / tris incl. BSP | Source tex | Skins | Waves |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Z0 | 19 | 4462 | 132/2065 | 606/405 | 367271 | 2578/938148 | 1047 | 29/24 | 1957/672 |
| Z1 | 17 | 4392 | 130/2033 | 570/400 | 335641 | 2520/894458 | 1020 | 28/24 | 1911/670 |
| Bridge | 10 | 1480 | 20/887 | 189/171 | 106752 | 603/191327 | 605 | 17/17 | 729/509 |
| Z2 | 15 | 4304 | 96/1495 | 487/348 | 266487 | 2423/716078 | 918 | 21/19 | 1674/638 |
| Z1 U Z2 (stress only) | 22 | 7216 | 206/2641 | 868/455 | 495376 | 4340/1419209 | 1183 | 32/24 | 2856/681 |

The scripted second half already contributes 21 `TdActorFactoryAI`, 21
`SeqAct_TdActorFactory`, a helicopter factory/action and assault/patrol pawn
content to Z0. No live `TdAIController`, `TdBotPawn` or `TdCover` is adopted
at this stage. The 24 unique Z0 skeletal paths include pedestrians, flags,
cloth, pigeons, the helicopter, character and patrol content; they are not
24 live enemies. `Edge_Pt1_Spt` has 12 crowd spawners and 40 crowd path
nodes. Door assets include locked, half and storefront **static** meshes.

### Residency model

All memory numbers are MiB. ALC = instanced collision meshes / static blocking
brushes / movement brushes. RAM = `Linker::memory_report().accounted()` on
the 64-bit host after releasing body caches + loaded ALC `stats.bytes` +
two geometry copies (`scene_file.cpp:105-107,230-248` reads a file image
and separately decodes its arrays). GPU = 24 B per unique section vertex +
6 B per triangle + sampled mip-chain arena, each buffer aligned separately
to 256 KiB including the texture sentinel (`render.cpp:214-215,1207,1499-1520`,
`me_main.cpp:95-98`). The 128 column removes existing diffuse mips above
128 px, preserving the last mip, sky and 1024-square RGB9E5 light pages.

| Set | Imports / unresolved | Graph | ALC counts | ALC RAM | Geometry | VTX1 / arena | RAM / 365 | GPU / 128 | GPU at 128 px |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Z0 | 7551/0 | 90.29 | 2588/72/3 | 15.42 | 37.25 | 522/55.31 | 180.20 | 93.00 | 80.00 |
| Z1 | 7157/0 | 88.98 | 2530/72/3 | 14.28 | 35.35 | 454/53.20 | 173.95 | 88.75 | 77.50 |
| Bridge | 5115/0 | 65.97 | 609/45/2 | 4.38 | 8.04 | 192/20.23 | 86.43 | 28.50 | 24.00 |
| Z2 | 6641/0 | 83.91 | 2439/83/3 | 11.91 | 28.25 | 391/43.31 | 152.32 | 72.00 | 62.00 |
| Z1 U Z2 | 8683/0 | 104.57 | 4360/110/4 | 21.80 | 55.56 | 653/76.28 | 237.48 | **132.25** | **115.50** |

The **88 MiB** planning envelope for static GPU resources reserves 40 MiB
of 128: `ME_SP00.md:23-24,63-64,100-101` reports about 33 MiB geometry,
39.7 MiB textures and 15 MiB free with the outdoor profile. This is a
calibration, not a fixed platform limit. Z0 and Z1 exceed that envelope by
5 and 0.75 MiB. At 128 px, Z0 leaves only 8 MiB within it. All RAM estimates
are below 365, but exclude allocator slack, renderer scratch, decoded audio,
localized packages, dynamic meshes, AI, effects and staging workers. No row
is a device pass. Uploading two complete independent scenes would be worse
than the merged, non-duplicated map union above.

## SP01b boundary check

`Escape_p` has 57 unique sublevels, 58 descriptors (#1132 duplicates
`Escape_R1_LW` #1133 outside WorldInfo), one disabled volume, nine restore
sets and 15 multi-level actions. The external graph gives every sublevel
and pin. `ChaseFlyby` also weighs zero but `Start` is the default. These
are **restore sets**, not a linear ordering of the nine rows.

| Set / checkpoint names | Maps | Actors | SM / placed tris | Skel / waves | ALC mesh/brush/trigger | VTX1 / arena | RAM | GPU / at 128 px |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| E0 Start, after_intro_flight, RPA_Lower | 15 | 3210 | 453/519393 | 9/1339 | 2143/49/1 | 356/36.88 | 128.45 | 57.25/47.75 |
| E1 ChaseFlyby **R** | 21 | 4779 | 698/794400 | 16/2315 | 2895/141/0 | 537/51.86 | 171.23 | 82.75/68.00 |
| E2 Office | 18 | 4093 | 504/653623 | 12/1500 | 2402/61/0 | 411/44.26 | 150.10 | 69.00/56.75 |
| E3 Office_AfterCS | 17 | 4208 | 513/655927 | 8/1589 | 2403/61/0 | 413/44.37 | 153.03 | 69.25/57.00 |
| E4 After_Office **R** | 18 | 4315 | 640/741797 | 13/2079 | 2521/113/0 | 497/50.42 | 164.16 | 79.25/65.50 |
| E5 Chase **R** | 17 | 4180 | 630/739469 | 13/1988 | 2518/113/0 | 495/50.31 | 160.98 | 79.00/65.25 |
| E6 Chase_SoftLanding, Chase_SolarPanels **R** | 18 | 3946 | 590/691962 | 13/1794 | 2428/115/0 | 451/48.02 | 154.83 | 75.25/63.25 |
| E7 Elev_R1-St1, Avenue | 18 | 3581 | 490/523137 | 14/1997 | 1514/173/0 | 358/37.22 | 146.61 | 57.00/47.25 |
| E8 01bPlaza_Tunnels, Plaza **P** | 16 | 3648 | 423/629294 | 23/1627 | 1930/59/2 | 372/37.38 | 142.54 | 60.75/50.75 |

**R and P are incomplete**, not deployable. `Intro_Elevator_Checkpoint`
unloads #1442 then loads #1443; `Office_Checkpoint_Event` #1449 -> #1448;
volume #2210 #1440 -> #1441; trigger #2284 only sets a checkpoint;
volume #2214 #1451 -> #1452 -> music #1444, then removes the AI connector (#1450); `Avenue_Stream_Event` via delay
#1423 #1446 -> #1445 -> #1447; volume #2216 #1439 -> #1438.
`Escape_Finished` #1503 -> #1491 selects `Stormdrain_p:Canals`.

## Port gates

**What actually ran.** Both unmodified executables were given an isolated
data root with config/localization and the expanded SP01 inputs but no
tutorial. Both returned 1 at `ERROR Tutorial_p: cannot open .../plain/Tutorial_p.upk`.
There is **no Zone 0 VSC**. The probe uses `MeRuntime` storage, real
`Package::Mode::kStream`, `Linker`, `instantiate_all`, config/CDOs, Core
and player bindings, `instance_me_meshes` and `World::adopt_levels` directly,
not a successful call to the fixed `MeRuntime::boot` or `MeWorld::start`.

Z0: 25 packages including six scripts, 154981 exports, 7551 imports,
**175 synthesized shells, 0 unresolved**, 11817/11817 scripts, 2088 CDOs,
99771 instances, 743774 tags, no instance failures, exposure 0.5..1.5.
The host pre-cook wrote and reloaded **19 blocking + 2 volume ALC3** files
(15873277 B), checking bounds, corner hashes and triangles. It emitted
**522 VTX1** (58088192 B; 57992704 B upload), including nine baked pages
from 1847 charts. The 171 source planes under `planes/` are intermediate,
not additional upload files. 620 placements use vertex lighting. Of 4310
section draws, 223 lack a selected texture; 101 moving bindings were
captured. This is static topology, not a validated material/render pass.

### Source changes required (base e02ef83)

| File:lines | Gate to replace, not delete |
|---|---|
| `src/core/me_runtime.cpp:73-77` | Six shared scripts plus a fixed seven-map tutorial closure. Accept an ordered manifest with the persistent package first. |
| `src/core/me_world.cpp:264,282-291,312,318-319` | `Tutorial_` filter, volumes only on `Tutorial_p`, seven-map assertion, login without `LoadCheckpoint`, stick-only sample gate. Use per-level volume presence and a checkpoint URL. `src/core/game.cpp:66-86` already chooses the map's GameMode from config. |
| `src/core/collision.cpp:2631-2632,2896` | Only four exact movement brush classes; no `TdBalanceWalkVolume` or `TdTriggerVolume`. Preserve tutorial/camera exclusions. Z0 volumes are one zipline in `Edge_Pt1` and two ladders in `Edge_Pt1-Pt2_Slc`, **none in Edge_p**. Add separate touch/spline support; do not turn them into blockers. |
| `tools/me_cook_assets.cpp:30,38,123-133` | Fixed boot, prefix and SP00 decoder totals. Parameterize level membership and keep totals as a tutorial fixture. |
| `tools/me_cook_scene.cpp:98,113,296-305,312-320,384,389,398` | Fixed output/sidecar, texture source and map filters, checkpoint plus two tutorial views, seven models/three views/1492 atlases/29 bindings and fixed material totals, tutorial post settings. Select persistent checkpoints by name, not export order. |
| `tools/me_cook_collision.cpp:39,48,82-84` | Fixed boot/prefix and 7/113/73/2411/62 gate. Keep per-level ALC3 verification, separate volume keys and source hashes. |
| `tools/me_boot.cpp:23-27`, `tools/me_world.cpp:71,158-181,201-206,241-245` | SP00 closure counters, movement census, tutorial checkpoint count, actor/binding counts, floor actor and Z, seven ALCs, Kismet event/sequence totals. Retain as SP00 regression fixtures. |
| `src/vita/me_main.cpp:77-109,135-139` | Tutorial post, fixed `/sp00/SP00.vsc`, texture directory, qualification views and launch check. Select a manifest and support scene retirement. |
| `tools/me_audit.py:141`, `tools/me_scene.py:219,260`, `tools/me_run_cook.py:131,172`, `tools/me_check_scene.py:147`, `tools/me_check_input.py:92` | Tutorial-only survey, legacy preview and replay helpers, not alternate SP01 cookers. |

R: `Escape_R1_Spt` imports `FX_TextureGeneric.Light.T_FX_BoatFlare_01_D`.
Even adding the loose Effects package (#82, outer #7 `Light`) leaves one
unresolved import. `src/core/linker.cpp:415-430,466-474,524-526` treats
outer-zero package exports as top-level forced exports. The probe finds
`Light.T_FX_BoatFlare_01_D` instead. Distinguish loose package groups from
forced exports before indexing; do not fabricate a texture or silence the error.

P: `Escape_Plaza` #9846 `S_GarageBoom_01` and #9853 `S_SprinklerStation_01`
have **four** LODs, rejected at `src/core/mesh.cpp:437`. #9831
`S_SP01_PlazaOverpass_03` has a non-finite UV (`:516`). Three collision
component probes also fail: `StaticMeshActor_1370.StaticMeshComponent_1071`,
`_1676.StaticMeshComponent_901`, `_57.StaticMeshComponent_1219` (see log
for full names). The kDOP reader depends on render LOD validation at
`src/core/collision.cpp:493-503`. Audit positions and kDOP indices separately
from UVs; do not assume the three render and collision failures are identical.

### Native work in priority order

The tool walks bytecode, not the string table. Of 469 `TdGame` native
declarations, 24 are bound by `register_me_player_natives` and 7 more by the
private startup registration (`me_world.cpp:198-216`). For each Edge set,
**52** missing functions have final/index references from candidate root
classes, **80** more have name-only calls, **147** only have other callers
and **159** are declarations without such calls. Every unbound declaration
and a witness where available are in `missing.tsv`; `sites.tsv` includes
all callers and bytecode offsets. Roots include placed actors, level sequence
objects, story/player managers, pawn move classes, factories, corresponding
controller candidates and superclasses. This is not exact runtime reachability:
debug states can be counted, virtual dispatch is ambiguous and callbacks or
spawned classes can be missed. Do not implement all 438 as blockers.

1. **P0 - select and restore.** `TdCheckpointManager.FindCurrentCheckpoint`
   is a direct call from `TdSPStoryGame.FindPlayerStart+110`. Bind it before
   testing login. Resolve the persistent checkpoint, restore the manifest,
   then dispatch `SeqEvt_TdCheckpointLoaded`, `SeqAct_TdCheckpoint`,
   `SeqAct_DisableLoadFromLastCheckpoint`, `SeqAct_TdBlockWhileLoading` and
   `SeqAct_TdLevelCompleted`. These are sequence classes, not native function
   names. `UIDataStore_TdGameData.GetMapNumCheckpoints`,
   `GetFileNameFromMapIndex`, `GetCheckpointNameFromIndexAndMap` are name
   candidates from `CacheCheckpointInformation`. Map `Edge_Start`,
   `After_Intro`, `Rooftop_Action` to `Obj0ASub1`, `SWAT_Response` to
   `Obj0ASub2`, `SWAT_Response2` to `Obj0ASub3` (`DefaultGame.ini:311-315`).
   `UIDataStore_TdGameObjectivesData.SetActiveSubObjective` is called by
   `ResolveAndSetCheckpointObjective`; `UpdateObjectives` is declaration-only.
2. **P0 - intro and roofs.** Validate `TdPlayerPawn.MAT_BeginAnimControl`,
   `MAT_SetAnimPosition`, `MAT_SetAnimWeights`, `MAT_FinishAnimControl`
   (name matches), `TdPawn.PlayCustomAnim`, `GetCameraAnimation`,
   `TdMove_Jump.IsOkToJump`, `TdMove.MovementTrace`, `MovementTraceForBlocking`,
   `MovementTraceForBlockingEx`, `FindLedge`, `CalculateRelativeExtent`,
   `GetMovementExclusionVolume`. Balance uses `TdMovementVolume.FindClosestPointOnDSpline`
   and `GetSlopeOnSpline` by name. Check wall-run `FindWallForward/Side`,
   `TdLadderVolume.GetClosestStep`, `GetClosestStepDown`, `GetLadderLocation`,
   `GetLastStep` against actual movement traces.
3. **P1 - connector, doors and lifts.** `TdPawn.OkToInteract`,
   `TdMove_Barge.FindAdditionalTargets` (name), `InterpActor` transforms
   and remote events `Close_Slc_Door`, `LookAt_Door`, `spawn1stcops_bargedoor`.
   No dedicated door/elevator native was found. `SeqAct_TdInElevator` belongs
   to Escape. Implement input and sequence dispatch before inventing bindings.
4. **P1 - dynamic actors.** `AITemplate.GetClassFromName` and
   `TdBotPawn.OnContentLoaded` are called by `SetupTemplate`. Check the
   `TdBotPawn.InitMoveObjects` override (the base is bound), `TdAIController.PreSuperTick`,
   `PostSuperTick`, `GetNearestAnchor`, `SetMoveTarget`, `TdMoveTo`,
   `UpdateCurrentRouteDist`, `PointsLeftInPath`, `TdAIManager.SetLastSeenLocation`
   and helicopter `TdAttackPathNode.PointInside` (name). `TdAI_HeliController.DrawPath`
   is not proof of a missing flight simulation.
5. **P2 - later encounter coverage.** Trace `TdAIController.SetCoverAction`,
   `TdBotPawn.SetAIFiringState`, `GetCurrentPose`, `UpdateHitReaction`,
   `TdSkeletalMeshComponent.GetPhysicalMaterialFromBone`,
   `TdHudEffectManager.DisplayHit`. `TdCover.FindClosestUsableCover`,
   `IsCoverValid` and `SelectCoverDirectionInternal` have other-caller
   evidence only. Confirm the actual missing set with VM execution per
   checkpoint after startup, not by assuming that every AI state runs.

### Streaming implementation plan

1. Pin scripts, `Edge_p` and the shared nine. `Edge_p` exports two classes;
   `Edge_Pt2_Spt` exports four classes and a function. They are not unloadable
   (`linker.cpp:1368-1376`, `streaming.cpp:1741-1744`). Other Edge groups
   have no reflected field exports. Escape has additional code-bearing
   `*_Spt` and `Escape_R1-R2_Slc` packages: do not assume identical eviction.
2. Cook independently releasable geometry, texture and light pages per group.
   The measured pages are packed per closure, not sharable as-is. Use stable
   package/export IDs, reference counts and explicit page owners. Re-measure
   page fragmentation. Keep ALC3 identities consistent with pinned field
   packages. Never keep a full VSC per checkpoint in memory.
3. Prefetch B from disk into bounded user buffers, not into CDRAM. At the
   authored release cancel callbacks, remove Kismet/actors/ALCs and retire
   GPU pages only after their last frame fence. Finish unloading before
   acknowledging #1280. Enable stock unload pin semantics
   (`kismet.cpp:1915-1933`) and attach a streaming service; test #1290 with
   delayed I/O. Do not show B until collision and textures are ready.
4. Re-test from each menu checkpoint, retry/death, skip intro and outro,
   and repeat the A -> bridge -> B path while measuring RAM/CDRAM high-water,
   holes, stale handles, frame stalls and active natives. At #1315 tear down
   the story world before constructing Escape's different class graph.
