# Level streaming (the first level)

`Chapter1_L1_P` is the persistent level (`WorldInfo`), but most of the orphanage
is cooked as separate sublevel packages listed in `WorldInfo.StreamingLevels`.
This file records the inventory, the engine order recovered from the game's
classes and recompiled functions, and what `src/core/streaming.cpp` implements.
The engine function names below are the ones the cooked classes' `cpptext`
declares (`USeqAct_*`, `ULevelStreaming`, `ULevelStreamingVolume`); the Xbox 360
binary carries no C++ symbols, so each row also names the object data that pins
the behaviour (class fields, Kismet inputs, volume geometry).

## Inventory

`WorldInfo_4` (the `Chapter1_L1_P` persistent level) holds 34 `Engine.LevelStreamingKismet`
objects. Every one has `bShouldBeLoaded=false` and `bShouldBeVisible=false` in
the cooked package: the starting state comes from volumes, Kismet or the
checkpoint save (see "The chapter 1 checkpoint set" below), not from per-level
flags. The class has no `bInitiallyLoaded`/`bInitiallyVisible` fields
in this build.

| Package | Streaming object | Volumes | Actors | First request |
|---|---|---|---:|---|
| `Chapter1_L1_Minge_World` | `LevelStreamingKismet_11` | `_2` | 12 | volume `_2` |
| `Chapter1_L1_Cin_114` | `LevelStreamingKismet_16` | `_14` | 16 | volume `_14` |
| `Chapter1_L1_Doctor_Ext` | `LevelStreamingKismet_3` | `_3` | 3 | volume `_3` |
| `Chapter1_L1_Doctor_Office` | `LevelStreamingKismet_15` | `_13` | 7 | none at this checkpoint (save flags 0/0) |
| `Chapter1_L1_LSP_DocUp` | `LevelStreamingKismet_20` | `_18`,`_19` | 20 | volume `_18` |
| `Chapter1_L1_Doctor_Ins` | `LevelStreamingKismet_4` | `_4` | 56 | map load (initial) |
| `Chapter1_L1_LSP_DocLow` | `LevelStreamingKismet_21` | `_16` | 10 | volume `_16` |
| `Chapter1_L1_Doctor_Ins2` | `LevelStreamingKismet_9` | `_10`,`_1` | 55 | volume `_10` |
| `Chapter1_L1_Doctor_S` | `LevelStreamingKismet_17` | `_24` | 24 | volume `_24` |
| `Chapter1_L1_LSP_Road` | `LevelStreamingKismet_22` | `_20` | 36 | volume `_20` |
| `Chapter1_L1_Minge_01` | `LevelStreamingKismet_1` | `_5` | 49 | volume `_5` |
| `Chapter1_L1_LSP_Market` | `LevelStreamingKismet_23` | `_21` | 63 | volume `_21` |
| `Chapter1_L1_Minge_02` | `LevelStreamingKismet_5` | `_6` | 23 | volume `_6` |
| `Chapter1_L1_Minge_03` | `LevelStreamingKismet_6` | `_7` | - | never in 900 frames |
| `Chapter1_L1_LSP_Pubs` | `LevelStreamingKismet_24` | `_22` | 50 | checkpoint flags (f56) |
| `Chapter1_L1_Minge_04` | `LevelStreamingKismet_7` | `_9` | - | never |
| `Chapter1_L1_Minge_04_S` | `LevelStreamingKismet_27` | `_9` | - | never |
| `Chapter1_L1_Minge_05` | `LevelStreamingKismet_8` | `_8` | - | never |
| `Chapter1_L1_LSP_Alley` | `LevelStreamingKismet_25` | `_23` | - | never |
| `Chapter1_L1_Alley_01` | `LevelStreamingKismet_10` | `_11` | - | never |
| `Chapter1_L1_Cin_115` | `LevelStreamingKismet_18` | `_15` | - | never |
| `Chapter1_L1_Roof_01` | `LevelStreamingKismet_0` | `_12` | - | never |
| `Chapter1_L1_Roof_01_S` | `LevelStreamingKismet_26` | `_12` | - | never |
| `Chapter1_L1_Cin_117` | `LevelStreamingKismet_19` | `_12`,`_0` | - | never |
| `Chapter1_L1_Roof_02` | `LevelStreamingKismet_12` | `_0` | - | never |
| `Chapter1_L1_Sound_01` | `LevelStreamingKismet_2` | - | 85 | checkpoint flags (f58), Kismet (f1) |
| `Chapter1_L1_Music_01` | `LevelStreamingKismet_13` | - | 2 | checkpoint flags (f60), Kismet (f1) |
| 7 `*_PhysX` packages | `_28`..`_34` | - | - | never |

The 24 non-CDO `Engine.LevelStreamingVolume` objects (`_0`..`_24`, no `_17`)
are brushes. Each `StreamingLevels` entry is a `LevelStreaming` object pointer,
and `StreamingUsage` is 1 (`SVB_LoadingAndVisibility` from the game's
`EStreamingVolumeUsage`) for all 24; `bDisabled=false`. The convex element's
`FacePlaneData` is the half-space set used below (6 planes for a box, 8/14 for
the two shaped volumes). Thirteen volumes contain the `PlayerStart` point
`(36633, 2159, 116785.54)` and therefore request their levels at map load;
twelve contain the checkpoint view at `PathNode_9` (the same set minus
`Volume_13`, the office). `LSP_Pubs`'s `Volume_22` contains neither point, so
its load comes from the checkpoint's saved flag, not coverage.

Sizes of the packages the run reads (uncompressed, `amr_unpack.py` output) and
the actors they contribute:

| Package | Bytes | Actors |
|---|---:|---:|
| Chapter1_L1_Minge_World | 2,791,187 | 12 |
| Chapter1_L1_Cin_114 | 3,186,896 | 16 |
| Chapter1_L1_Doctor_Ext | 2,840,019 | 3 |
| Chapter1_L1_Doctor_Office | 6,996,750 | 7 (not at this checkpoint) |
| Chapter1_L1_LSP_DocUp | 2,521,474 | 20 |
| Chapter1_L1_LSP_DocLow | 1,652,168 | 10 |
| Chapter1_L1_Doctor_Ins2 | 13,061,788 | 55 |
| Chapter1_L1_Doctor_S | 120,999 | 24 |
| Chapter1_L1_LSP_Road | 5,039,506 | 36 |
| Chapter1_L1_Minge_01 | 17,263,775 | 49 |
| Chapter1_L1_LSP_Market | 13,224,575 | 63 |
| Chapter1_L1_Minge_02 | 17,917,698 | 23 |
| Chapter1_L1_LSP_Pubs | 18,175,462 | 50 |
| Chapter1_L1_Sound_01 | 3,687,391 | 85 |
| Chapter1_L1_Music_01 | 2,924,837 | 2 |
| **streamed at the checkpoint** | **104,407,775** | **448** |

`Chapter1_L1_Doctor_Ins` (12,036,821 B, 56 actors) is adopted with the map:
its actors are already in the world before frame 0.

## The chapter 1 checkpoint set (measured)

The chapter start is a checkpoint restore, not a volume pass from `PlayerStart_0`.
The game's `AliceGame.AliceCheckpoint` object (cooked class fields
`CheckpointLocation`, `LevelRecords`, `ActorRecords`, `KismetData`) is saved by
`AliceGameEngine.SaveCheckpoint` and applied by
`AliceGameInfo.LoadLastCheckpointFromTitleMenu` + `AliceGameEngine.LoadCheckpoint`;
`AliceGame.SeqAct_Checkpoint.Activated` is the script-side caller (it chooses
`SaveCheckpoint`/`LoadCheckpoint`, and the action has
`TeleportTargetPlayer`/`ShouldTeleport`). The run 2 save
(`../amr-data/ground-truth/run2/userdata/.../Alice2Checkpoint.sav`, big-endian
UE3 archive, header 49/0xF20F) contains:

- the checkpoint record with the map `Chapter1_L1_P`, the saved player point
  **(35915.6484, 1735.9916, 116781.9922)** and the actor record
  `Chapter1_L1_P...AlicePlayerController_1` at
  `(35914.898, 1736.097, 116753.992)` rotation `(0, -32768, 0)`, which is exactly
  the live `PathNode_9` (persistent level, `(35914.898, 1736.097, 116753.992)`,
  yaw -32768). The saved player point is the node plus the 28-unit capsule floor
  offset (116753.992 + 28 = 116781.992). The node's cylinder is 50 units, so the
  28 is the checkpoint's own player offset, not the node brush.
- a 34-entry streaming table: one `bShouldBeLoaded`/`bShouldBeVisible` pair per
  `WorldInfo.StreamingLevels` entry. Fifteen entries are `1/1`:
  Minge_World, Cin_114, Doctor_Ext, LSP_DocUp, Doctor_Ins, LSP_DocLow,
  Doctor_Ins2, Doctor_S, LSP_Road, Minge_01, LSP_Market, Minge_02, **LSP_Pubs**,
  Sound_01, Music_01. `Doctor_Office` and `Minge_03` are `0/0`; the other 17
  (four Minge_0x, LSP_Alley, Alley_01, three Cin, three Roof and the seven
  `_PhysX` packages) are `0/0` too.

This table is the measured game's set: `run3/files.log` opens exactly those 15
levels (minus the map-adopted Doctor_Ins, which is one of the 15) in
`StreamingLevels` order and never opens `Doctor_Office`. The `Lighting.xxx`
open at 2358 ms is not a level: every level package imports the shared
`Lighting` texture package (19 packages carry one exact `Lighting` import), the
renderer's texture streamer requests it, and this cooked set has only
`Lighting.tfc`, so the engine's `NtCreateFile` fails with `0xc000000f`
(`STATUS_NO_SUCH_FILE`). It never becomes a `ULevelStreaming` or a `ULevel`.

Why `LSP_Pubs` is in the set even though its only volume (`LevelStreamingVolume_22`)
does not contain the checkpoint view: the save's per-level flag is the source of
the request on a Continue. Volume coverage at the checkpoint point is 12 volumes
(Doctor_Ins2, Cin_114, LSP_DocLow, LSP_DocUp, Minge_World, LSP_Road,
LSP_Market, Doctor_S, Doctor_Ext, Doctor_Ins, Minge_01, Minge_02); at
`PlayerStart` it is 13 (the same list plus `Doctor_Office`'s `Volume_13`).
`Volume_22` (`LSP_Pubs`) contains neither point. So `Pubs` cannot come from
volume coverage, and the game's own save flag is decisive.

## Package lifetime and memory

Streaming used to keep every sublevel package image, table and export-body
prefix resident for the whole run because the collision build reads the cooked
native tails (BSP, UPolys, kDOP, collection matrices) after adoption. The
lifetime now follows the readers:

1. A level package is linked and its exports instantiated. Its bodies are
   dropped immediately (`Package::release_bodies()`): the file stays open, and
   a later `export_reader` re-reads the prefix it needs into the one parser
   scratch buffer instead of a per-export arena. Re-read bytes are not counted
   twice in the read accounting (only exports that had been read before the
   release are discounted), so the reported byte totals are unchanged.
2. Collision is built after the starting volume loads. It is the last reader of
   the cooked tails.
3. The scenario then calls `Streaming::release_package_bytes()` (Vita and
   `--release-packages`): bodies and files are freed for every linked package.
   In the checkpoint start the streamed levels are linked in step 1 and their
   actors are adopted later from the object graph, so the release does not
   change the load order; a level adopted later never reads its package bytes
   again.

What stays resident is the object graph and property storage (the actors and
their script values), the transcoded bytecode, the interned names, the path
index and the collision triangles. In the checkpoint start the streamed set is
larger than the old PlayerStart set (104,407,775 B of packages instead of
93,229,063 B: `LSP_Pubs` replaces `Doctor_Office`), but its bodies are released
the same way; the Vita3K forward run reports 103,482,416 B used after startup
and a 106,830,424 B peak during the ticks, with the counts, read totals, steps
per tick and the pawn's final point unchanged from the host (see "Vita result"
below). The category budget and release rules are in `docs/VITA_BUILD.md`,
"Memory choices".

## Engine order from the game's classes and recompiled code

| Step | Function | Evidence / effect |
|---|---|---|
| Level list | `AWorldInfo::WorldInfo.StreamingLevels`, `ULevelStreaming::PackageName` | 34 `LevelStreamingKismet` exports in `Chapter1_L1_P`, each with `PackageName`, `LoadedLevel`, `bShouldBeLoaded`, `bShouldBeVisible`, `bIsVisible`, `bHasLoadRequestPending`; the cooked values are all false/None. |
| Volume coverage | `ULevelStreamingVolume::StreamingLevels`, `StreamingUsage`, `bDisabled`; `ULevelStreaming::ShouldBeLoaded( ViewLocation )` / `ShouldBeVisible( ViewLocation )` | 24 volumes; each points at `LevelStreaming` objects and uses `SVB_LoadingAndVisibility`. The volume brush's convex `FacePlaneData` is the point test. The view location is the player camera POV, or the checkpoint start view before the local player exists (12 volumes; `PlayerStart` covers 13). |
| Kismet request | `USeqAct_LevelStreamingBase::ActivateLevel`, `USeqAct_MultiLevelStreaming::Activated`/`UpdateOp`/`UpdateStatus`, `USeqAct_LevelStreaming::Activated`/`UpdateOp` | `SeqAct_MultiLevelStreaming.Levels` is an array of `LevelStreamingNameCombo {LevelStreaming Level; Name LevelName}`; the cooked `Level` pointers are None, the names are the payload. The start action `Main_Sequence.SeqAct_MultiLevelStreaming_6` names `Chapter1_L1_Sound_01` and `Chapter1_L1_Music_01`, `bMakeVisibleAfterLoad=true`, `bShouldBlockOnLoad=false`. |
| Latent wait | `USeqAct_WaitForLevelsVisible::CheckLevelsVisible`/`UpdateOp` | `LevelNames` array; the action completes when every named level is loaded and visible. |
| Per-frame update | `UWorld::UpdateLevelStreaming`, `ULevelStreaming::UpdateStreamingStatus`, `RequestLevel`, `SetLoaded`, `SetShouldBeLoaded`, `SetShouldBeVisible` | `bShouldBeLoaded` starts a package load and `bHasLoadRequestPending` stays set; `SetLoaded` attaches the new `ULevel`, routes `ULevel::RouteBeginPlay`, and `bIsVisible` follows `bShouldBeVisible` once loaded. `ClientUpdateLevelStreamingStatus` (`SUB_82577138`) is the client-side copy of the same three flags by package name. |
| New-level actors | `UWorld::AddLevel`, `ULevel::RouteBeginPlay`, `AActor::PreBeginPlay`/`PostBeginPlay`/`SetInitialState`; `ULevel::GameSequences` | The streamed level's actors join the world and go through the same BeginPlay route; its `Engine.Sequence` objects are added to the GameSequence list and their `SeqEvent_LevelLoaded` is checked with "Loaded and Visible". |
| Level start | `AWorldInfo::NotifyMatchStarted` `SUB_82585628` | At map load it reaches the persistent and already-streamed sequences; `SeqEvent_LevelLoaded` outputs 0 and 1. A level streamed later only gets output 0 (`bLoaded`). |

The `LevelStreamingKismet` class:
`ShouldBeLoaded` returns its transient `bShouldBeLoaded` flag (set by Kismet),
and `ShouldBeVisible` the `bShouldBeVisible` flag. Volume coverage writes the
same two flags through the base `ShouldBeLoaded`/`ShouldBeVisible` virtuals, so
a level with an `EditorStreamingVolumes` list is loaded when the view is inside
one of them and made visible according to `StreamingUsage`. In this level the
usage is `SVB_LoadingAndVisibility` everywhere, so load and visible requests
move together.

## Runtime mapping and divergences

`src/core/streaming.{h,cpp}` implements:

1. **State machine.** `StreamingState` holds every streaming level, the
   Kismet request flags and the per-frame volume flags. `update()` returns
   `kLoad`/`kShow`/`kHide` transitions; a load is pending until `loaded()` or
   `failed()`. Unit tests cover request, visibility, volume loss and failure.
2. **Loading.** On a `kLoad` the host's `ScenarioHost::load_package` opens
   `<dir>/<PackageName>.upk` with the same mode as the startup packages.
   `Linker::link_package` adds the package to the already linked `Linker`
   (shells, paths, import resolution, class/archetype resolution and field
   bodies, defined in `streaming.cpp`), and the same tagged-property parser
   instantiates its exports. The level's actors are adopted through
   `World::adopt_streamed_level`; if this happens before `World::begin_play`
   they take part in the normal BeginPlay pass, otherwise each is routed
   through PreBeginPlay/PostBeginPlay/SetInitialState immediately.
3. **Checkpoint start.** `src/core/checkpoint.{h,cpp}` holds the measured
   chapter 1 record (map, `PathNode_9`, the saved position and yaw, and the 15
   saved streaming flags). With `--start checkpoint` (the default) the scenario
   calls `checkpoint_begin` before `Streaming::level_start`: it sets the
   streamer's start view to the saved position (plus the pawn eye height) and
   requests the saved levels with `Streaming::request(..., count=false)`.
   `Streaming::set_deferred(true)` then makes `level_start` link every requested
   package (so the collision build sees it) while the actors are adopted on the
   queue schedule. `--start playerstart` keeps the old map start: the view is
   `PlayerStart`, the 13 covering volumes request their levels, everything loads
   on frame 0, and `Doctor_Office` is included.
4. **Volume coverage.** `Streaming::tick` reads the view location, tests the
   local point against the baked convex half-spaces of every enabled volume,
   and applies `StreamingUsage` (0/1/3/4 request a load, 1/2 request
   visibility). Before the local player exists the view is the checkpoint start
   view (checkpoint mode) or `PlayerStart` (playerstart mode); afterwards the
   local player's `PlayerCamera.CameraCache.POV.Location`.
5. **Load timing.** `StreamingQueue` keeps one package in flight and services
   the queue FIFO in `StreamingLevels` order. A request occupies
   `1 + ceil(package_bytes / 4 MiB)` frames at 30 Hz
   (`stream_load_frames`); the first job waits `kFirstStreamDelayFrames` (15
   frames, the measured 490 ms between the persistent package and the first
   sublevel). Completion adopts the level, applies its visibility and emits the
   `stream fN ...` line. No wall clock is read.
6. **Kismet.** `SeqAct_MultiLevelStreaming`, `SeqAct_LevelStreaming` and
   `SeqAct_WaitForLevelsVisible` are latent; they complete when their levels
   are loaded/visible and then fire `Finished`. A failed load logs once and
   completes the action so the sequence cannot hang. Sound_01/Music_01 are
   already requested by the checkpoint flags and sit in the queue; the start
   action's request at f1 does not duplicate them.
7. **New sequences.** `Kismet::add_level_package` registers the sequences and
   events of a level adopted after `Initialize` and fires its
   `SeqEvent_LevelLoaded` output 0. At map load the packages are already in the
   package scan, so `Kismet::level_start` covers them.

Divergences (also in `docs/KNOWN_DIVERGENCES.md`):

- **Package bytes are read at the request frame in checkpoint mode.** The
  collision build needs the streamed levels' cooked geometry before frame 0,
  so `level_start` links all requested packages then; only the actors, the
  visibility and the `stream` events follow the frame rule. In `playerstart`
  mode the whole load is still synchronous on the request frame. No
  `bShouldBlockOnLoad` difference and no loading-screen state is modelled.
- **Doctor_Ins is map-adopted.** The game opens it at 691 ms in
  `StreamingLevels` order; this runtime adopts it with the persistent level
  (the `level actors 90` / movement-world set the whole collision design uses).
  The other 14 saved levels follow the measured order, and its `stream f0` line
  is the one ordering difference in the host log.
- **BeginPlay is staged.** Because the streamed actors are not in the world at
  `World::begin_play`, `BeginPlay on 100 actors` covers the persistent level and
  Doctor_Ins; each streamed level's actors get their own
  PreBeginPlay/PostBeginPlay/SetInitialState pass on their adoption frame
  (`World::adopt_streamed_level`). The game routes the same events when
  `ULevel::RouteBeginPlay` adds the sublevel.
- **Lighting is not requested.** The renderer's shared `Lighting` texture
  package is not a streaming level; this runtime has no texture streamer, so it
  never opens the (missing) file. See the checkpoint section above.
- **Unload qualification.** Unwanted levels are now removed and collected (see
  below). The exact original engine's RemoveFromWorld/event/GC tick schedule
  remains unqualified; immediate collection is a deterministic runtime policy.
- **Volume geometry** is the cooked convex element, not the BSP brush; the
  convex hull matches the boxes and wedges in this level (the point tests agree
  with the 13 volumes at `PlayerStart` and 12 at the checkpoint).
- **Component natives.** The streamed sublevels reach `Engine.SkeletalMeshComponent`,
  `Engine.Terrain` and `AliceGame.ContextActor` BeginPlay paths that the
  startup packages did not. `SaveAnimSets`, `SetSkeletalMesh`,
  `SetRefSkelMesh`, `SetClothFrozen`, `GetFaceFXSkelMeshComp`,
  `CalcLayerBounds`, `TransformParticleOffset` and `AudioComponent.Stop` are
  registered in `streaming.cpp`: they consume their parameters, store the
  script-visible fields they can, and log once; there is no renderer, skeleton,
  terrain or audio device.

## Host result (900 frames)

    ./build/host-ah/amr_world ../amr-data/packages --ticks 900

- 34 streaming levels, 24 volumes (13 covering `PlayerStart`, 12 covering the
  checkpoint), 14 packages loaded (0 failed), 448 actors added; 116 live after
  startup, 570 after frame 60.
- The checkpoint's 15 saved flags are applied before the first frame. The
  streamed order is the measured one: Minge_World f15, Cin_114 f17, Doctor_Ext
  f19, LSP_DocUp f21, LSP_DocLow f23, Doctor_Ins2 f28, Doctor_S f30, LSP_Road
  f33, Minge_01 f39, LSP_Market f44, Minge_02 f50, LSP_Pubs f56, Sound_01 f58,
  Music_01 f60. `Doctor_Ins` is the map-adopted level (`stream f0`).
  `Doctor_Office` never loads. The start action
  (`Chapterpoints.SeqAct_MultiLevelStreaming_6`) finishes at f60 and its
  `Finished` output fires at f61 (no linked op).
- 0 script error groups. The only new runtime notes are the component natives
  above (one line per class) and `ContextActor`'s own guarded `Accessed None`.
- With `--input forward:30-150` the pawn walks west from the checkpoint and
  stops against the hallway wall at `(35832.86, 1584.69, 116783.00)`; the saved
  visibility flags keep the checkpoint levels visible (no hide events).
- The streamed actors join over f15-f60; the collision trace world already
  holds every preloaded level (859,143 triangles, 34.74 MB), the movement world
  keeps the startup set (113,764 triangles), as `docs/COLLISION.md` describes.
  The 40,233-triangle difference from the `--start playerstart` run is
  `Doctor_Office` (not in this checkpoint) and `LSP_Pubs` (in it).
- 25,848,344 B read of the 104,407,775 B checkpoint-set packages (91,563,439 B
  of export bodies opened); 11,185 objects and 170,753 tags parsed.
- Steps per tick 3,899 against 3,784 in the `--start playerstart` run; the
  difference is the checkpoint set's actors and their BeginPlay/state code.

## Vita result

Vita3K run `20261114T113442` (headless, no movement, 900 ticks),
`20261114T112637` (headless, forward:30-150, 900 ticks) and
`20261114T113027` (route `chapter1_first_event`, 1800 ticks); emulator, not a
Vita measurement. The same scenario reports the same counts:

| item | host | Vita3K |
| --- | ---: | ---: |
| streaming levels / loaded / failed | 34 / 14 / 0 | same |
| streaming events / requests | 15 / 2 | same |
| actors added / live after startup / final | 448 / 116 / 570 | same |
| streamed objects / tags parsed | 11,185 / 170,753 | same |
| streamed bytes read / package bytes | 25,411,256 / 104,407,775 | same |
| export bodies opened | 91,563,439 | same |
| script error groups | 0 | 0 |
| collision trace / movement triangles | 859,143 / 113,764 | same |
| pawn final (default) | (35915.65, 1735.99, 116783.00) | same |
| pawn final (forward run) | (35832.86, 1584.69, 116783.00) | same |
| pawn final (route run) | (35799.21, 1584.69, 116783.00) | same |
| steps per tick (default / forward / route) | 3,899 / 3,924 / 3,895 | same |

The host figures above are the `--release-packages` run, which matches the Vita's
release mode byte for byte on the read accounting. The default host run (no
release) reads 25,848,344 B; the package set and actor/object counts are
identical.

The Vita heap (`mallinfo`, bytes): 103,482,416 used after startup,
106,827,928 peak in the default run (106,830,424 with forward input),
75,236,616 at the end; arena 190,107,648 B. The route run peaks at
104,199,072 B. These are below the older numbers in `docs/VITA_BUILD.md`
because the collision storage changed in the same working tree; the delta
against `--start playerstart` is the set: `LSP_Pubs` (18,175,462 B) replaces
`Doctor_Office` (6,996,750 B).

Run folders: `../amr-data/vita3k-runs/20261114T113442` (default),
`../amr-data/vita3k-runs/20261114T112637` (forward) and
`../amr-data/vita3k-runs-ah/20261114T113027` (route).

## Streaming unload (BP)

The cooked `Engine.Actor.Destroyed` and `Detach` events have empty 3-byte base
bodies, so subclasses can override them; they do not establish their native
call order. `Actor.Destroy`, `Actor.DetachComponent` and
`PlayerController.ClientUpdateLevelStreamingStatus` have native parameter
prologues. `LevelStreamingKismet.ShouldBeLoaded`, `ShouldBeVisible`,
`Actor.RemoveFromWorld` and `SeqAct_LevelStreaming.Activated` have no cooked
script bodies here. The existing cpptext inventory describes the C++ virtuals;
it is not executable evidence of their tick schedule.

Recompiled entries inspected: `sub_826A84C8` (Destroy wrapper) calls
`sub_825DC7E8`; `sub_8258A660` (DetachComponent) removes a component from the
actor array before `sub_82465D70`; `sub_826A64D8` (SetBase wrapper) consumes
base/floor/skeletal arguments; `sub_82577138` consumes a package name and three
streaming flags. These corroborate native lifetime/attachment/status work.
They do **not** identify UWorld::RemoveFromWorld, establish whether streaming
removal emits Destroyed for every static actor, or prove the original GC tick.
No original-game execution was performed for BP. Exact parity of those details
is an open acceptance item, rather than a claim based on the empty scripts.

Runtime policy, at the pre-actor-tick streaming update:

1. Union volume and explicit Kismet/checkpoint/startup requests. A false union
   emits Hide then Unload; a hidden but still load-requested level stays resident.
   Startup `--level` entries are explicit requests, released by release_request;
   initial adoption is not an irrevocable pin. Pending FIFO jobs can be cancelled.
2. Disable that level's Kismet roots, events, delayed/latent ops and Matinee
   plays. End touch/volume relationships while both endpoints are valid.
3. Detach bases (Detach/BaseChange), invoke Destroyed and owner LostChild,
   mark bDeleteMe, clear timers and detach Components. Static/no-delete actors
   participate: this is engine removal, not a script Destroy() request.
4. Stop associated audio, drop native animation bindings, remove collision
   groups and unused vertices, rebuild the surviving BVH. Later loads append
   geometry before releasing cooked bytes; existing released files are not needed.
5. Clear persistent/VM object, component, delegate and interface references,
   recursively through structs and arrays, and bytecode object constants.
   Free level exports and their property payloads, VM outer-owned subobjects,
   script states, path entries, link tables and Package/file buffers. Recycle
   object IDs only after clearing bytecode constants, preventing stale-ID aliasing.
6. Clear LoadedLevel and pending flags and emit loaded=0. Preserve the streaming
   descriptor: normal unload is different from removing the descriptor itself;
   bIsRequestingUnloadAndRemoval is not a normal unload indicator. Re-entry
   loads a fresh package, actors, sequence registration and collision geometry.

Reference policy is **None**, not package retention: the collected level closure
is treated as pending-kill. This deliberately includes level-owned nonactor
objects; ordinary UE3 strong-reference reachability for assets is not implemented.
Code/field-export packages are retained instead of invalidating class layouts.
The process name table and shared import/package placeholders remain interned;
slots are reused, so revisiting does not append an unbounded object-ID array.
The independent baked VSC/GXM buffers have no per-sublevel asset residency
manager; this work frees runtime scene objects, not those static renderer buffers.
Animation bindings rebuild lazily after collection, including surviving pawns;
original animation phase continuity across collection remains unqualified.

`amr_stream_unload_probe DIR --level P --view X,Y,Z --view X,Y,Z ... --hold 120`
uses the shared scenario and advances actual world/Kismet/collision ticks. Views
come from streamwalk/--stream-view coordinates, not a claim that physical input
traversed the gaps. It checks wanted/resident equality, actor ownership and zero
script-error groups, and prints allocator bytes and accounted graph/collision
bytes per step. REPORT-BP records the retained proof paths and measurements.
