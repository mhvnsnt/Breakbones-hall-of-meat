# Ground truth: chapter 1 on the real game and on our runtime

The recompiled game runs on this Mac (`mac-run/alice-mac`, see REPORT-C/E). This file compares
chapter 1's startup, Kismet, streaming, Matinee and player state on the real game (measured, with
probes described below) against `amr_world`. Raw logs, traces, screenshots and the checkpoint save
are under `../amr-data/ground-truth/` (`run1`..`run5`).

## 1. Answer: where does the real game put Alice, and what happens first?

The real game does **not** start the player on `PlayerStart_0`. On a CONTINUE from the chapter
checkpoint it restores Alice to **`PathNode_9`** in the orphanage hallway:

- The game's own checkpoint file
  `run2/userdata/.../Alice2Checkpoint.sav` stores the player start
  **(35915.6484, 1735.9916, 116781.9922)**, which is `PathNode_9` (cooked
  `(35914.90, 1736.10, 116754)` plus the 28-unit capsule floor offset) and not
  `PlayerStart_0` `(36633, 2159, 116785.54)`.
- The live chapter map (guest-memory probe, run 3) still contains `PlayerStart_0` at
  `(36633.00, 2159.00, 116785.54)` and `PathNode_9` at `(35914.90, 1736.10, 116753.99)`;
  `BlockingVolume_21`'s doorway is between them (x 36203..36287), `InterpActor_0` is at
  `(36224, 1664, 116704)` and `Trigger_0` at `(35765.06, 1687, 116744.09)`. These are the
  coordinates REPORT-W measured in the cooked packages.
- The first frame under player control (run 5, CONTINUE) shows Alice in the hallway with the
  "boys room" sign ahead of her (`run3/shots/after_continue.png`); holding W walks her through the
  doorway opposite into the room with the fish skeleton (`run5/shots/after_w2.png`), i.e. the
  sealed boys' room is behind her, not in front.

So the real game's sequence is: the chapter map loads (persistent level + sublevels), the 2D
storybook movie plays (`C1_111.bik`), the in-engine orphanage cutscene plays in the boys' room
(the camera is there; the player pawn is not), then the checkpoint restores the pawn at
`PathNode_9` and control starts. `PlayerStart_0` is the map's literal start point but is used only
before that handoff; the room is sealed by design and the shipped game never asks the player to
walk out of it. Our scenario used to spawn at `PlayerStart_0` (the pre-cinematic state); since
this comparison it defaults to `--start checkpoint`, which applies the measured `PathNode_9`
record and the checkpoint's saved streaming flags through `src/core/checkpoint.{h,cpp}`
(`--start playerstart` keeps the old spawn). The route `chapter1_first_event` no longer
teleports: it starts from the restored checkpoint and only keeps its tuned initial yaw for the
walk.

Measured timeline of a NEW GAME (run 2; boot 42-90 s, menus at 92-140 s):

| time (s) | frame | what |
|---|---:|---|
| 129.2 | 3860 | chapter map start (`AWorldInfo::NotifyMatchStarted`) |
| 129.2-131.6 | 3860-3930 | Kismet event activations (35 in run 2, 27 in the clean run 3), streamed packages open |
| 140-300 | ~4200-9000 | storybook movie (screenshots `run1/shots/t180..t280.png`) |
| 360-410 | ~10800-12300 | in-engine orphanage cutscene, boys' room (t360/t400) |
| 420 | ~9965* | pad A ends the cutscene; player control |
| 420-480 | 9965-11765 | first 60 s of gameplay: no Kismet event activation |

`*` the dump thread's fault spam stretched wall time; the frame number comes from the swap
counter, not wall time.

## 2. Method (words and function names only)

The Mac build was instrumented locally (all files under `mac-run/`, nothing in the Vita repo):

1. **Frame counter.** `librexruntime` exports `rex_gt_frame_count()`, incremented once in
   `VulkanCommandProcessor::IssueSwap` (the guest's 30 Hz swap). Every probe line carries that
   frame number and a monotonic millisecond stamp.
2. **Kismet probes.** Host wrappers installed with `FunctionDispatcher::SetFunction` on:
   `USequenceEvent::CheckActivate` (the virtual core, originator/instigator logged),
   `USequenceOp::ActivateOutputLink` (the impulse core, op + output index),
   `USeqAct_Interp::SetPosition`/`Stop`, `AWorldInfo::NotifyMatchStarted`,
   `APlayerController::ClientTravel`/`ServerNotifyLoadedWorld`/`ClientUpdateLevelStreamingStatus`/
   `ClientFlushLevelStreaming`, `AliceGameEngine.LoadCheckpoint`/`SaveCheckpoint`,
   `AliceGameInfo.InitLoadPersistentSaveData`/`LoadLastCheckpointFromTitleMenu`,
   `AWorldInfo::PrepareMapChange`/`CommitMapChange`, plus the touch checks
   `SeqEvent_Touch.CheckTouchActivate`/`CheckUnTouchActivate`. Each wrapper calls the original
   function unchanged; no guest state is written.
3. **Package opens.** `NtCreateFile` logs every `.xxx` package path with a wall-clock stamp
   (`ALICE_GT_FILES`), which gives the streaming order without touching the engine.
4. **Guest dumps.** At a chosen delay the app writes every non-zero 64 KiB block of selected
   guest ranges (`ALICE_DUMP_RANGES`): the user heap (0x40000000-0x46000000) and the image
   (0x82000000-0x84000000). Objects were identified from their cooked coordinates and class
   pointers, not from names (see limits).
5. **Live reads.** `lldb` attached read-only to the process; the shared-memory arena is mapped
   at a per-process host offset (guest 0x4025f180 = host 0x34025f180 in run 5), so an object's
   bytes and Location (+0x64) can be read without a dump.
6. **Screenshots** by window id (`screencapture -l`), keys posted to the pid (`keytopid`,
   `holdkey`), no console or window server change.

Our runtime side is the normal `amr_world` with `--kismet-trace --anim-trace --every 30`.
Raw: `our-runtime/route.txt` (1800 ticks, `--route chapter1_first_event`),
`our-runtime/default.txt` (1800 ticks, default spawn).

## 3. Streaming: which sublevels, in what order

The real game at the chapter checkpoint (run 3 CONTINUE, `files.log`; the same map is loaded by
NEW GAME behind the movie):

| delta | package | in our runtime (checkpoint start) |
|---:|---|---|
| 0 ms | Chapter1_L1_P (persistent) | loaded at map start |
| 490 | Chapter1_L1_Minge_World | f15 |
| 557 | Chapter1_L1_Cin_114 | f17 |
| 610 | Chapter1_L1_Doctor_Ext | f19 |
| 652 | Chapter1_L1_LSP_DocUp | f21 |
| 691 | Chapter1_L1_Doctor_Ins | f0 (map-adopted; see note) |
| 831 | Chapter1_L1_LSP_DocLow | f23 |
| 853 | Chapter1_L1_Doctor_Ins2 | f28 |
| 976 | Chapter1_L1_Doctor_S | f30 |
| 984 | Chapter1_L1_LSP_Road | f33 |
| 1059 | Chapter1_L1_Minge_01 | f39 |
| 1258 | Chapter1_L1_LSP_Market | f44 |
| 1417 | Chapter1_L1_Minge_02 | f50 |
| 1580 | Chapter1_L1_LSP_Pubs | f56 |
| 2021 | Chapter1_L1_Sound_01 | f58 |
| 2074 | Chapter1_L1_Music_01 | f60 |
| 2358 | Lighting | not a streaming level; renderer texture request (see below) |

The checkpoint's saved flags (the 34-entry table in the save; 15 true) are the set the game
restores: the 15 rows above minus the map-adopted `Doctor_Ins` are exactly the 14
`Chapter1_L1_*` packages the game opens, and `Doctor_Office` is `0/0` in the same table. The
runtime applies those flags before the first frame and queues the packages in `StreamingLevels`
order; one package is in flight and a package of `bytes` occupies
`1 + ceil(bytes / 4 MiB)` frames, with the first job delayed 15 frames for the measured 490 ms
(`docs/STREAMING.md`). The observed host order is exact; the frame timings are within about ten
frames of the game's wall times (f15-f60 = 0.50-2.00 s against 0.49-2.07 s).

`Doctor_Ins` is different: this runtime adopts it with the persistent map because the pawn's
walking collision is the startup set (the design in `docs/COLLISION.md`), so its log line is
`stream f0` while the game opens it at 691 ms. The other 14 streamed levels keep the game's order.

`Chapter1_L1_LSP_Pubs` is in the set because the save marks it loaded/visible, not because a
volume covers the start: its only volume (`LevelStreamingVolume_22`) contains neither
`PlayerStart` nor the checkpoint, while `Volume_13` (`Doctor_Office`) contains `PlayerStart`
only. That is also why the old `--start playerstart` run opened `Doctor_Office` and not `Pubs`.

`Lighting` is not a sublevel: every level package imports the shared `Lighting` texture package
(19 packages carry the exact import), the renderer requests it at 2358 ms, and the cooked set has
only `Lighting.tfc`; the engine's own open fails with `0xc000000f` (`STATUS_NO_SUCH_FILE`). Our
runtime has no texture streamer, so it does not make that request.

## 4. Kismet and Matinee in the first 60 s

| Item | real game | our runtime (`--route chapter1_first_event`) |
|---|---|---|
| `NotifyMatchStarted` | frame 3860 (`run2`), 4233 (`run3`) | frame 0 |
| `CheckActivate` fires at map load | 27 (run 3, frames 4171-4235; 35 in run 2 including cutscene-start events) | 22 event activations (frames 0-1) |
| `CheckActivate` fires in the first 60 s after control | 0 | 0 (except the touch at f0, see below) |
| Doctor_Ins touch firing | not seen after control; one map-load fire has a non-WorldInfo originator/instigator | 1, at f0 |
| `ActivateOutputLink` (ops) | not captured (engine internal path; see limits) | 43 |
| `SeqAct_Interp` play | not captured; the opening cutscene is a movie, not a Matinee | 35 ambient interps, 35 starts, 155 loop wraps, 0 completed |
| GameInfo/PlayerController | map start and Continue load observed; `LoadCheckpoint` not called on the Continue path (the save is loaded before the map) | InitGame, PreLogin, Login, PostLogin, RestartPlayer inside PostLogin |

Interpretation: the game's 27 map-load activations (run 3) are the level-start events of the persistent
and already-loaded streamed levels; our 22 are the same class of events for the 13 levels we
load, on a different frame origin. The touch is the chapter's first *player-driven* event in our
runtime because the checkpoint is inside `Trigger_0` and `bForceOverlapping=1`; the real game
performs the same teleport but the touch check (`CheckTouchActivate`, not `CheckActivate`) was
not captured on the Mac, so this row is a method gap, not a proven divergence.

## 5. Player state

| Sample | real game | our runtime (default checkpoint start) |
|---|---|---|
| chapter start | `(35915.65, 1735.99, 116781.99)` (checkpoint save) | saved `(35915.65, 1735.99, 116781.99)`, floor snap `(35915.65, 1735.99, 116783.00)` |
| after 1 s idle | not sampled numerically (pawn in hallway, screenshots) | static at the floor snap (no input) |
| after 60 s idle | static (no input; screenshots t424/t440/t460/t480) | static from f30 to f1800 |
| physics | not exposed | `PHYS_Walking` (1), floor normal (0,0,1) |
| rotation | not exposed | yaw -32768 -> -18944 at 1 s, then static |
| route walk | holding W leaves the opposite doorway | `--route chapter1_first_event`: `(35799.21, 1584.69, 116783.00)` after 40 frames (old run: `(35798.38, ...)`; the start is the checkpoint's x/y now) |

The Mac numeric pose trace is missing because the pawn moves through the engine movement path
(`AActor::MoveSmooth`/`AutonomousPhysics`), not through the `AActor::SetLocation` core that was
hooked; `SetLocation` was never called for the pawn during the 60 s window (0 lines from the
probe). The position above comes from the checkpoint save and the live `PathNode_9`/`PlayerStart_0`
objects, which is stronger evidence for the start question than a sampled pose would be.

## 6. Ranked divergences

| # | Divergence | Likely cause | File that should change |
|---:|---|---|---|
| 1 | **Fixed (default chapter start).** The default is now the chapter 1 checkpoint at `PathNode_9`: the saved `(35915.65, 1735.99, 116781.99)`, yaw -32768, floor snap `(..., 116783.00)`; `--start playerstart` keeps the old sealed-room spawn. `--route chapter1_first_event` no longer teleports, it only keeps its tuned yaw. | The save records the player at the live `PathNode_9` (`AlicePlayerController_1` actor record) and the scenario now applies that before frame 0 instead of spawning at the map's literal `PlayerStart_0` | `src/core/checkpoint.{h,cpp}` (new), `src/core/scenario.*` (`--start`, default), `src/host/amr_world.cpp`, `src/vita/main.cpp` |
| 2 | No storybook movie and no orphanage cutscene; control starts at t0 | No Bink movie path and the Cin_114 interp is not activated by our runtime | `src/core/scenario.cpp`, `src/core/matinee.cpp`, UI/movie layer |
| 3 | **Fixed (streaming set).** `LSP_Pubs` loads at f56 and `Doctor_Office` no longer loads. `Lighting` is not a streaming level: every level package imports the shared `Lighting` texture package (19 packages), the renderer requests it at 2358 ms, and the cooked set has only `Lighting.tfc`, so the game's own open fails with `0xc000000f`; this runtime has no texture streamer and does not request it | The checkpoint save stores `bShouldBeLoaded`/`bShouldBeVisible` for all 34 levels (15 true; `Doctor_Office` and `Minge_03` false). The start view is the checkpoint, so `Volume_13` (Office) is not covered; `Pubs`' `Volume_22` contains neither point, so its request comes from the saved flag | `src/core/checkpoint.cpp`, `src/core/streaming.cpp` |
| 4 | **Fixed (load order).** The 14 streamed levels are queued in `StreamingLevels` order, one package in flight: f15, f17, f19, f21, f23, f28, f30, f33, f39, f44, f50, f56, f58, f60 against the game's 490-2074 ms. `Doctor_Ins` is the one difference (our `f0` map adoption vs the game's 691 ms) | `StreamingQueue` services one package at a time; `stream_load_frames` is `1 + ceil(package_bytes / 4 MiB)` frames and the first job waits 15 frames for the measured 490 ms | `src/core/streaming.*`, `docs/STREAMING.md` |
| 5 | Touch fires at level frame 0; the game's first 60 s of control has no `CheckActivate` fire | Frame origin differs (no cinematic) and the touch check path is not captured on the Mac | `src/core/kismet.cpp`, `src/core/scenario.cpp` |
| 6 | 35 ambient Matinees play from f1; the game's cutscene is a movie and its Matinee activation was not captured | Hook limit on the Mac; our runtime plays the LevelLoaded interps it can | `src/core/matinee.cpp` (keep), movie layer for the cutscene |
| 7 | Mac pawn pose trace absent; no numeric 60 s pose from the game | Movement bypasses the hooked setter; FName/object name table only partially recovered | `mac-run/alice-mac/src/ground_truth.cpp` (hook `MoveSmooth`/`AutonomousPhysics`), name-table resolver |

## 7. Limits

- The engine's internal Kismet output path does not call the `USequenceOp::ActivateOutputLink`
  native wrapper we can hook, so the real game's op activations are not in the trace; only event
  checks and level start are.
- The Mac build's FName/object-name table was only partially recovered (the 16-bit field in
  `FNameEntry` is not the object name index we first assumed); real-game object names are
  therefore not printed, only pointers and the cooked coordinates that identify the objects.
- The guest dump thread read an unmapped range once (0x70000000) and the resulting access-
  violation log slowed two runs; the affected wall times are marked in the timeline, frame
  numbers remain valid.
- `run4` did not leave the boot screen (key timing), and `run5`'s first W snapshot pair was taken
  before the key registered; they are included only for the screenshots cited.

## 8. W1 combat-tutorial checkpoint start (named test start)

`--start w1_combat_checkpoint` is a host and Vita test start for the first W1 fight. It is never
the default. It is a real game checkpoint location, read from the cooked data, not a hand-placed
point:

- `Chapter1_W1_P` `Main_Sequence.Checkpoints.SeqAct_Checkpoint_3` (export 484) has a
  "Teleport Target" variable link to `SeqVar_Object_5` (688), whose `ObjValue` is
  `PathNode_13` (373) at (-150246.88, -88005.94, -131047.58), yaw 0.
- The start places Alice on that node before frame 0 with zero velocity and runs the common
  floor snap (it finds no floor: the ground there is VoT_05's Terrain, which has no collision in
  this runtime).
- Streaming comes from the LevelStreamingVolumes at the node plus the pawn eye height:
  `VoT_World`, `VoT_05` and `VoT_05_S` (`LevelStreamingVolume_34`, 5 convex elements) and
  `VoT_05_NPC` (`LevelStreamingVolume_20`). Kismet starts as on any map start; the persistent
  `Trigger_1` (794) overlaps the node, so its Touch event 601 fires on frame 0.
- On the Save path the checkpoint does not teleport the player; the Teleport Target link only
  feeds `TeleportTargetPlayer` (SPEC-W1-spawn-lifecycle.md). The start uses it as the location.

Run: `amr_world <W1 packages> --coalesced Coalesced_INT.bin --level Chapter1_W1_P
--start w1_combat_checkpoint --kismet-trace --every 15`. The package set needs the `VoT_05*`
and `Cin_121b` packages (the 21-package W1 start pack does not have them).
