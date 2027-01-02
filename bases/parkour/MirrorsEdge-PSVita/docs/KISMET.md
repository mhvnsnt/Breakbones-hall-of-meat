# Kismet (the level's Sequences)

The first level's Kismet is the `Engine.Sequence` object tree in
`Chapter1_L1_P` and `Chapter1_L1_Doctor_Ins`. This file records what the
packages hold, how the engine initializes and updates Kismet (from the game's
own code), and what `src/core/kismet.cpp` implements.

## Inventory

The sequences are instantiated as level objects (they carry property storage
from the cooked packages, not CDOs): 5 sequences in the two packages, 98
sequence objects, 131 input+output links, 46 variable links and 3 event links.

| Package | Sequence | Objects | Events | Actions | Conditions | Variables | Frames | Nested | In+Out links | Var links | Event links | Latent |
|---|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Chapter1_L1_P | `Main_Sequence` | 26 | 6 | 7 | 0 | 4 | 6 | 3 | 34 | 9 | 0 | 5 |
| Chapter1_L1_P | `Main_Sequence.Chapterpoints` | 31 | 2 | 16 | 0 | 10 | 3 | 0 | 43 | 17 | 0 | 6 |
| Chapter1_L1_P | `Main_Sequence.Checkpoints` | 20 | 4 | 8 | 0 | 4 | 4 | 0 | 31 | 11 | 0 | 4 |
| Chapter1_L1_P | `Main_Sequence.Streaming` | 18 | 2 | 4 | 0 | 10 | 2 | 0 | 16 | 6 | 2 | 2 |
| Chapter1_L1_Doctor_Ins | `Main_Sequence` | 3 | 1 | 1 | 0 | 1 | 0 | 0 | 7 | 3 | 1 | 0 |
| **total** | | **98** | **15** | **36** | **0** | **29** | **15** | **3** | **131** | **46** | **3** | **17** |

"Conditions" are `SeqCond_*`: none in these two packages. There is no
`SeqAct_Interp` (Matinee) in these two packages either; the 35 Matinees that
activate in the first 900 frames live in the streamed sublevels' own
`Main_Sequence` trees (docs/MATINEE.md), and the level's first sequence is
driven by level-loaded, touch and remote events.

Per op class (operators, input+output links, variable links):

| Class | Ops | In+Out links | Var links |
|---|---:|---:|---:|
| AliceGame.SeqAct_Chapterpoint | 1 | 3 | 0 |
| AliceGame.SeqAct_Checkpoint | 7 | 28 | 7 |
| AliceGame.SeqAct_SwitchLand | 3 | 6 | 3 |
| Engine.SeqAct_ActivateRemoteEvent | 4 | 8 | 4 |
| Engine.SeqAct_CameraFade | 3 | 9 | 3 |
| Engine.SeqAct_Delay | 1 | 5 | 1 |
| Engine.SeqAct_FinishSequence | 1 | 1 | 0 |
| Engine.SeqAct_MultiLevelStreaming | 5 | 15 | 0 |
| Engine.SeqAct_SetBool | 1 | 2 | 2 |
| Engine.SeqAct_SetPhysics | 1 | 2 | 1 |
| Engine.SeqAct_Teleport | 3 | 6 | 6 |
| Engine.SeqAct_Toggle | 2 | 8 | 4 |
| Engine.SeqAct_ToggleHidden | 1 | 4 | 2 |
| Engine.SeqAct_WaitForLevelsVisible | 3 | 6 | 0 |
| Engine.SeqEvent_ChapterPointLoaded | 2 | 2 | 2 |
| Engine.SeqEvent_Console | 1 | 1 | 1 |
| Engine.SeqEvent_LevelLoaded | 2 | 6 | 0 |
| Engine.SeqEvent_RemoteEvent | 5 | 5 | 5 |
| Engine.SeqEvent_SequenceActivated | 2 | 2 | 2 |
| Engine.SeqEvent_Touch | 3 | 9 | 3 |
| Engine.SeqVar_Bool | 2 | 0 | 0 |
| Engine.SeqVar_Named | 1 | 0 | 0 |
| Engine.SeqVar_Object | 19 | 0 | 0 |
| Engine.SeqVar_Player | 7 | 0 | 0 |
| Engine.Sequence (nested) | 3 | 3 | 0 |
| Engine.SequenceFrame / FrameWrapped | 15 | 0 | 0 |

Which op classes carry a script body of their own, and which are engine
natives (function names with `native` have no bytecode here):

| Class | Own script bodies | Native bodies (class or base) |
|---|---|---|
| AliceGame.SeqAct_Chapterpoint | `Activated` (142 B), `LoadChapterPoint` (86 B) | none |
| AliceGame.SeqAct_Checkpoint | `Activated` (351 B), `SaveCheckpoint` (421 B), `LoadCheckpoint` (3 B), `Deactivated` (52 B), `Update` (434 B), `ShouldTeleport` (13 B), `GetObjClassVersion` (26 B) | none |
| AliceGame.SeqAct_SwitchLand | none: the land switch is a C++ override | C++ `Activated` |
| Engine.SeqAct_ActivateRemoteEvent | `GetObjClassVersion` only | C++ `Activated` (remote-event lookup) |
| Engine.SeqAct_CameraFade | `GetObjClassVersion` only | C++ `Activated` + fade completion |
| Engine.SeqAct_Delay | `Reset` (13 B), `IsValidUISequenceObject` (14 B) | `ResetDelayActive` (native) + C++ timing |
| Engine.SeqAct_FinishSequence | none | C++ `Activated` |
| Engine.SeqAct_MultiLevelStreaming | none | C++ `Activated`/`Update` |
| Engine.SeqAct_SetBool | none | C++ `Activated` |
| Engine.SeqAct_SetPhysics | none | C++ `Activated` |
| Engine.SeqAct_Teleport | none | C++ `Activated` |
| Engine.SeqAct_Toggle | `IsValidUISequenceObject` only | C++ `Activated` |
| Engine.SeqAct_ToggleHidden | `IsValidUISequenceObject` only | C++ `Activated` |
| Engine.SeqAct_WaitForLevelsVisible | none | C++ `Activated`/`Update` |
| Engine.SeqEvent_ChapterPointLoaded / Console / SequenceActivated | none | C++ `CheckActivate` |
| Engine.SeqEvent_LevelLoaded / RemoteEvent | `GetObjClassVersion` only | C++ `CheckActivate` |
| Engine.SeqEvent_Touch | `Toggled` (176 B), `NotifyTouchingPawnDied` (47 B), `GetObjClassVersion` (25 B) | `CheckTouchActivate` / `CheckUnTouchActivate` (native) |
| Engine.SeqVar_Bool / Named | none | value storage only |
| Engine.SeqVar_Object | `GetObjectValue` (21 B), `SetObjectValue` (22 B) | none |
| Engine.SeqVar_Player | `GetObjectValue` (259 B) | `UpdatePlayersList` (native) |
| Engine.Sequence | `Reset` (136 B) | `FindSeqObjectsByClass`, `FindSeqObjectsByName`, `SetEnabled` (native) |
| Engine.SequenceFrame / FrameWrapped | `IsValidUISequenceObject` only | none |

The engine-facing base functions the game calls by name are script stubs:
`Engine.SequenceOp.Activated` (3 B `Return`), `Deactivated` (3 B),
`Engine.SeqAct_Latent.Update` (11 B `Return`), `Engine.SequenceEvent.RegisterEvent`
(3 B). Their bodies do nothing; subclasses override them (only the two AliceGame
actions above do), so the driving logic is native.

## Engine order (from the recompiled game)

The engine-private `USequence::Initialize`, `USequence::Update`/`UpdateOp` and
`USequence::QueueSequenceOp` are not UnrealScript functions and have no script
bodies, so they carry no native index; their order is fixed by the fields and
by the functions below that were isolated by address:

| Step | Recompiled function | Evidence / effect |
|---|---|---|
| Level start entry | `AWorldInfo::NotifyMatchStarted` SUB_82585628 | reads `bStartup`, `bBeginning`, `bLoaded`; loops `World->Levels` (data +68, count +72), then each `Level->GameSequences` (data +160, count +164) and calls the sequence's virtual slot +492 with the three flags. `USequence::StaticClass` is SUB_824D65A8. |
| Object lookup | `USequenceObject::GetSequence` SUB_826D4100 | walks `Outer` (+40) until the object's class is `USequence`; every op, event and variable finds its owning sequence this way. |
| Object walk | `USequence::FindSeqObjectsByClass` SUB_826C19E8 -> SUB_826C0530 | iterates `SequenceObjects` (data +212, count +216) and, recursively, `NestedSequences` (data +236, count +240); `USequence::FindSeqObjectsByName` shares it. |
| Event trigger | `USequenceEvent::CheckActivate` SUB_826C2390 -> virtual +460 (SUB_826C1DA8) | reads `InOriginator`, `InInstigator`, `bTest`, `ActivateIndices`, `bPushTop`; the implementation writes `Originator` +220, `Instigator` +224, `ActivationTime` +228, `TriggerCount` +232 and appends a `QueuedActivationInfo` to the sequence's `QueuedActivations` (data +276, count +280, max +284). |
| Output impulse | `USequenceOp::ActivateOutputLink` SUB_824D61B8 -> SUB_826BCEB8 | bounds-checks `OutputLinks` (data +156, count +160, stride 48), rejects `bDisabled` (0x40000000) and `bDisabledPIE` (0x10000000), sets `bHasImpulse` (0x80000000) and returns true. |
| Named output | `USequenceOp::ActivateNamedOutputLink` SUB_824D6230 -> SUB_825B9958 | compares the `LinkDesc` string of each output link with the argument, then calls the same impulse core. |
| Enable gate | `USequence::SetEnabled` SUB_824D6518 | writes bit 0 of the flag word at +272 (`bEnabled`); the sequence update and the event checks consult it. |
| Variables | `USequenceOp.LinkedVariables` SUB_826BCB28, `Get*Vars` SUB_826BC408/…, `Populate`/`Publish` SUB_824D62C0/SUB_824D62E0 | walk `VariableLinks` (stride 72: `LinkedVariables`, `ExpectedType`, `bWriteable`, `PropertyName`) and fill or publish the op's property. |
| Latent ops | `USeqAct_Latent.AbortFor` SUB_824E4320, `SeqAct_Delay.ResetDelayActive` SUB_824D8B68, `SeqAct_Interp` SUB_824D8F60/9028/9038 | latent actions keep a countdown/state and complete later; the base `Update` is the 11-byte script stub, so `USequence` drives them from native code. Matinee playback is in `src/core/matinee.cpp` (docs/MATINEE.md). |

The order this runtime implements, matching those functions:

1. **Level load.** Every `Engine.Sequence` of the level packages is found in
   object order. `USequence::Initialize` walks each root's `SequenceObjects`,
   recurses into nested sequences and calls `RegisterEvent` on every
   `SequenceEvent`; the event is then in the registered set. No output fires
   yet.
2. **Level start.** `AWorldInfo::NotifyMatchStarted(Startup, Beginning, Loaded)`
   reaches each sequence; here the level start hook checks every
   `SeqEvent_LevelLoaded` with `ActivateIndices = {0}` ("Loaded and Visible")
   and `{1}` ("Beginning of Level"). `CheckActivate` applies
   `MaxTriggerCount`/`ReTriggerDelay`, sets `Originator`/`Instigator` and marks
   the output links' impulses.
3. **Per world tick**, after the actor tick: for every active sequence, each
   output link with `bHasImpulse` passes the impulse to each linked op's
   `InputLinks[InputLinkIdx]` and clears the impulse. Non-latent ops run their
   `Activated` override (or the native action), then auto-fire every output
   when `bAutoActivateOutputLinks` is set. Latent ops are put on the sequence's
   active list; their `Update` counts down or waits, then fires the completion
   output. `bEnabled` gates sequences, ops and events; input links gate their
   own impulse.
4. **Remote events.** `SeqAct_ActivateRemoteEvent` looks up every registered
   `SeqEvent_RemoteEvent` with the same `EventName` and checks it. The level
   has five remote events (`Rooftop`, `Tp_rooftops`, `SwitchPersistent`,
   `Cin114Ended`, `DisableStreamingInHouse`); the `PlayCin*` events the
   chapter points request are not in these two packages.
5. **Other event sources.** Touch is driven by the actor collision pass
   (`src/core/actor_collision.cpp`, docs/ENGINE_NATIVES.md): a moved pawn that
   overlaps a trigger calls the `SeqEvent_Touch` events whose `Originator` is
   that trigger. The level's touch events fire in the route below. Console
   needs an input console and `SeqEvent_ChapterPointLoaded` needs the chapter
   point manager. The engine events that fire at level start are the two
   `SeqEvent_LevelLoaded` objects.

### Order inside a tick, Mirror's Edge

Read in the PC program: sequence tick 0x00e12300, its loop 0x00e11ae0, the queue 0x00e0e530, an event 0x00e123d0. Each
sequence keeps one list of ops, and takes the last one.

1. A sequence runs when it and all its parents have `bEnabled`. Its own ops first, then each nested sequence, same dt.
2. The links with a delay count down. One that ends gives its impulse and puts its op at the bottom of the list, unless the
   input is disabled.
3. While the list has ops, at most 999 steps:
   - the last op is activated, then updated in the same step with the dt of the tick;
   - an op that ends, and a latent op that goes on, send their impulses. A link with a delay goes to the list of
     delays, one record per op and input. The other links put their op on top of the list, the last link first, so
     the first link of the first output runs first, and its whole branch before the second link;
   - an op already in the list is not added twice. It receives the impulse all the same.
4. The latent ops that go on are put back on top, for the next tick.

What follows from it:

- A chain without a delay runs whole in one tick, depth first.
- An event queues itself at the bottom, or on top with `bPushTop`. It runs in the next pass of its sequence.
- `ActivateCount` of an event grows when it is asked, not when it runs, so `MaxTriggerCount` 1 holds against a second touch
  in the same tick. An event that `CheckActivate` repeats at the start of the match does not count twice.
- No event is taken before the world has begun play (0x00e067b0). The world has begun when its sequences start (0x00b8896b, then
  0x00e378f0), so the events of the first level are taken there. A script that asks them again at the start of the match is
  refused by `MaxTriggerCount`. The tutorial has no such script.
- `SeqAct_Delay` (0x00e088a0) does not count down in the tick that starts it.
- A film gives its outputs one update after it stops (0x00e522e0, 0x00e44f80).

`Kismet::chained()` tells which order runs. Alice keeps the older pass over all outputs, one link of a chain per tick. On a host
`ME_OLD_KISMET=1` gives that pass to Mirror's Edge too, for comparison.

## Runtime mapping and divergences

`src/core/kismet.cpp` implements steps 1-5 and registers 24 Kismet natives
(11 on `SequenceOp`, 3 on `Sequence`, `SequenceObject.ScriptLog`, 1 on
`SequenceEvent`, 2 on `SeqEvent_Touch`, `SeqVar_Player.UpdatePlayersList`, and
`SeqAct_Delay`/`SeqAct_Latent`/`SeqAct_Interp`; `SequenceObject.GetWorldInfo`
is registered by `World`), plus the `RegisterEvent`/`Activated`/`Update`/
`Deactivated` script calls. Actions that need a system this runtime
does not have are activated, logged once and listed in
`docs/KNOWN_DIVERGENCES.md`; the level-loaded path and its stops are in the
`REPORT-J.md` trace.

### Script-triggered events

`WorldInfo.GetGameSequence` returns the initialized root owned by the
persistent level. `FindSeqObjectsByClass` appends immediate matches and, when
requested, visits each child sequence. For lookup, visible streamed roots
appear as children of the persistent root. Kismet ticks and removes each
streamed root through its level lifecycle. Direct reads of `SequenceObjects`,
including the cooked `Sequence.Reset` loop, still see the authored array.
UE3’s special nesting under a secondary persistent streaming world is
represented as direct nesting under the main persistent root.

`Actor.TriggerGlobalEventClass` uses that lookup, then calls
`SequenceEvent.CheckActivate` on each match. The existing activation path
checks registration, event enable, trigger count and retrigger delay, and
raises the chosen output indices. The general native does not model UE3’s
player-ownership, network-role, parent-sequence and begun-play checks, nor
`bPushTop` priority or queued reactivation. Matinee’s
`AddPlayerToDirectorTracks` records calls. The camera and viewport binding
is unimplemented.

Alice’s lock-on follows `AlicePawn.TriggerContextEventClass` and
`ActivateContextEventClass`. The latter calls the separate native
`GetContextEvents` and filters by `ContextItem` before `CheckActivate`.
`GetContextEvents` is unimplemented.

## Touch: the first player-triggered event

The two startup packages hold three `SeqEvent_Touch` objects. Each is attached
to one `Engine.Trigger` through its `Originator` property:

| Event | Trigger | Location | Cylinder | Output |
|---|---|---|---|---|
| `Chapter1_L1_Doctor_Ins/Main_Sequence.SeqEvent_Touch_0` | `Trigger_0` | (35765.06, 1687.00, 116744.09) | r 368.125, half height 40 | `Touched` -> `SeqAct_ToggleHidden_0` input 1 (`UnHide`) |
| `Chapter1_L1_P/…/Checkpoints.SeqEvent_Touch_0` | `Trigger_2` | (44172.67, -3608.10, 115913.10) | r 143.12, half height 40 | `Checkpoints` |
| `Chapter1_L1_P/…/Checkpoints.SeqEvent_Touch_1` | `Trigger_3` | (39288.70, 984.06, 116126.52) | r 340, half height 40 | `Checkpoints` |

The streamed sublevels add 29 more (LSP_DocUp, LSP_DocLow, Doctor_S, LSP_Road,
Minge_01, LSP_Market) but their triggers are on other floors or outside the
start hallway. The three startup events are `bPlayerOnly`, `MaxTriggerCount`
1, `ReTriggerDelay` 0, `ClassProximityTypes` `{Engine.Pawn,
Engine.ApexDestructibleActor}`, `bForceOverlapping` true, `bUseInstigator`
false and `bAllowDeadPawns` false. The loaded level objects hold no
`SeqEvent_Used`, no `SeqEvent_PlayerSpawned` and no other player-driven class;
the only other event classes are `SeqEvent_LevelLoaded`, `RemoteEvent`,
`SequenceActivated`, `Console` and `ChapterPointLoaded`. The two
`TriggerVolume`s of the loaded set are in `Chapter1_L1_Doctor_S` at
(34451.68, 1974.55, 116090.63) and (34025.58, 1521.64, 116704.00), below the
start hallway's floor and off its route.

The Doctor_Ins event is the first the level design reaches. Its target
`SeqVar_Object_0` is `InterpActor_0`, the hidden
`IntDoor.IntDoor_C` mesh at (36224, 1664, 116704). The hallway's
`PathNode_9` (35914.9, 1736.1, 116754, yaw -32768) is inside the trigger, and
the `Checkpoints` sequence writes it as the chapter's start point
(`SeqAct_Checkpoint_2` -> `SeqVar_Object_5`). `PlayerStart_0` (36633, 2159,
116785.54) is the boys' room on the other side of a sealed doorway:
`BlockingVolume_21` (brush bounds x 36203..36287, y 1488..1968, z
116523..116918) and the InterpActor cover the BSP opening, and no Kismet
action toggles either. The shipped game leaves the boys' room through its
intro cinematic and checkpoint load, which this runtime does not simulate
(`docs/KNOWN_DIVERGENCES.md`); the route therefore reproduces that handoff by
starting the pawn on the checkpoint and walking the hallway.

`src/core/kismet.cpp` implements `CheckTouchActivate` /
`CheckUnTouchActivate` (`Kismet::touch_check`): `bPlayerOnly` accepts only a
pawn whose `Controller.Player` is set, the proximity class arrays are tested
with `is_a`, and `activate_event` applies `MaxTriggerCount` and
`ReTriggerDelay`. Output index 0 is `Touched`, 1 is `UnTouched`. The actor
layer (`src/core/actor_collision.cpp`) finds the overlap from the trigger's
`CylinderComponent` and sends `Touch`/`PostTouch` to the trigger and `Touch` to
the pawn; the first pass after placement reports an existing overlap because
`bForceOverlapping` is set.

    ./build/host-w/amr_world ../amr-data/packages --ticks 80 --route chapter1_first_event --every 20

The route starts at PathNode_9 (35914.90, 1736.10, 116783.00), faces
west-southwest, walks 40 frames west with a 5-frame turn, enters the
`BlockingVolume`/wall at (35798.38, 1584.69) and stops. The Kismet trace:

    f0 event Engine.SeqEvent_Touch SeqEvent_Touch_0 [Main_Sequence] [0] "Touched"
    f1 out … [0] "Touched" -> Engine.SeqAct_ToggleHidden SeqAct_ToggleHidden_0 [Main_Sequence] [1]
    f1 activate Engine.SeqAct_ToggleHidden SeqAct_ToggleHidden_0 [Main_Sequence]
    f1 out Engine.SeqAct_ToggleHidden … [0] "Out" (no linked op)

Host and Vita3K (`20261114T082920`) report the same 1 touch firing, 22 event
activations, 43 op activations, the same five poses, 527 live actors, 3,936
steps per tick and 0 script errors. The only Kismet stop is
`SeqAct_ToggleHidden`'s unconnected `Out`.

## Chapter 1 progression after the first touch

`--route chapter1_progress` starts at the same checkpoint restore
(`PathNode_9`, 35915.65, 1735.99, floor-snapped to 116783.00) and walks 16 stops
planned on the collision world (A* over a 20-unit grid with a
27x27x80 probe, then line-of-sight simplified). The pawn walks on every loaded
level's collision: the route promotes the movement world to the trace world, so
the streamed sublevels' floor joins the startup set (the default run keeps the
startup set). Each stop is a waypoint inside a trigger or interaction cylinder;
the "use" stop stands in the Doctor_S `Trigger_2` cylinder around
`ContextActor_0` and presses the game's context button path
(`AlicePlayerController.PlayerWalking.StartContextAction`) through
`LocalPlayer::set_context_button`. A held sample does not repeat the call and
release rearms the input without inventing a context lifecycle event. The route
does not substitute `Use` or direct Kismet activation when the script gate fails.

| # | Stop | Event / action | Outputs (Kismet trace) | Status |
|---:|---|---|---|---|
| 1 | `Doctor_Ins` `Trigger_0` (35765.06, 1687.00) | `SeqEvent_Touch_0` -> `SeqAct_ToggleHidden_0` input 1 | `InterpActor_0` unhidden; `Out` unlinked | fired f0 |
| 2 | `LSP_DocUp` `Trigger_4` (35298.72, 2068.48) | `SeqEvent_Touch_4` -> `SeqAct_Switch_1` | `Link 2` (Indices `[1]`) -> `SeqAct_PlaySound_3` (1.726 s) -> `SeqAct_Speak_1` (1.012 s) | fired f108 and again f277 (`ReTriggerDelay` 3 s) |
| 3 | `Doctor_S` `Trigger_2` / `ContextActor_0` (34828.66, 2078.42) | Context press through the controller script | `SeqAct_ToggleUI_1` and `SeqAct_SetCameraTargetAdvanced_0` | natural event verified on host at f216 after intrinsic-property/native-argument fixes; visible UI/camera effects remain unimplemented |
| 4 | `LSP_DocUp` `Trigger_3` (34916.08, 1457.87) | `SeqEvent_Touch_6` -> `SeqAct_PlaySound_8` | `SeqAct_Speak` (cue duration) | fired f349 |

Removing the earlier diagnostic rescue exposed a missing event (AM: 30 events /
64 operations). The AP fix restores the natural event through public button input;
the coordinator's combined Matinee/context check reports 31 events / 67 operations,
including the newly restored named Matinee sound output. The route still reaches
16 geometric stops with 6 touch activations and zero script-error groups, ending
at `(34985.15, 1453.82, 116783.00)`. Post-call `context_started == false` does not
mean failure: this non-blending action starts and ends synchronously. Its real
event TriggerCount and downstream operation states are the acceptance checks.
Manual equivalence remains unproven because the route overrides collision
selection and heading. See `../REPORT-AM.md` and `../REPORT-AP.md`.

### Corrected diagnosis of the context lifecycle

The earlier inference that StartContextAction returned before its flag writes
was incorrect. AP traced the cooked operands: the gates pass, both flags are set,
then the action's own EndContextAction clears them synchronously. The first
divergence occurred later in Actor.ActivateEventClass, where Core.Object.Class
was incorrectly read from an empty serialized slot instead of the object header.
Intrinsic Class/Name reads and CheckActivate index/optional-argument handling are
now corrected. Required-data tests observe the actual event and linked operations
without direct Kismet rescue, forced flags or premature host lifecycle calls.

### Ranked remaining stops

| Rank | Stop (op class or native, why) |
|---:|---|
| 1 | `LSP_DocUp` `Trigger_5` (34423.55, 1360.25) -> `SeqAct_PlaySound_5` and `Trigger_7` (33800.29, 2515.84) -> `SeqAct_Switch_2`: behind the west-room wall from the reachable strip; the 27-unit planner finds no path from `Trigger_3`, and the pawn sweep cannot pass the pocket at (34870, 2340). |
| 2 | `LSP_DocUp` `Trigger_6` (35672.56, 2224.45) -> `SeqAct_Switch_3`: the north hallway; reached once by accident in the first attempt but not on the final route (the doorway from the start hall is behind the player). |
| 3 | `LSP_DocLow` `Trigger_0` (36666.17, 2319.24) -> `SeqAct_BlendTwoMatineeAnim_1` and `Trigger_8` (34702.50, 2081.47) -> `SeqAct_PlaySound_15`: lower floor (z 116160), no staircase in the walkable world; the Matinee anim op also needs the skeletal system. |
| 4 | `Chapter1_L1_P` `Checkpoints.SeqEvent_Touch_0`/`_1` (44172.67,-3608.10 and 39288.70,984.06) -> `SeqAct_Checkpoint_4`/`_3`: far outside the orphanage floor; the chapter's cinematic/checkpoint load is the transition the route reproduces at its start, and the checkpoint manager still has no save data. |
| 5 | `LSP_Road` `SeqAct_Interp_9` (15.67 s non-looping move) and the `Cin_114` opening Matinee: need the street sublevel and moved-actor collision updates; the route never leaves the orphanage. |
| 6 | `SeqAct_AttachToActor` (3 first-frame activations), `AliceGame.SeqAct_ToggleUI`, `Engine.SeqAct_SetCameraTargetAdvanced`: reached, outputs fire, but the attachment/UI/camera systems are absent and logged. |

## Host results

    ./build/host-j/amr_world ../amr-data/packages --ticks 900 --kismet-trace
The pre-streaming 900-frame trace has 15 registered events, the two
level-loaded events at frame 0, and two op activations at frame 1:
`AliceGame.SeqAct_SwitchLand SeqAct_SwitchLand_0` (from
`SeqEvent_LevelLoaded_0`'s "Loaded and Visible") and
`Engine.SeqAct_MultiLevelStreaming SeqAct_MultiLevelStreaming_6` (from
`SeqEvent_LevelLoaded_1`). Before streaming existed both completed at once;
that paragraph is superseded by the next section.

## Streamed levels

`src/core/streaming.cpp` (docs/STREAMING.md) loads the sublevels the starting
LevelStreamingVolumes request before `World::begin_play` routes the actors and
before Kismet's level-start scan. The scan therefore finds the `Engine.Sequence`
objects of every loaded sublevel, not only the two startup packages: the
`--kismet-trace` run with 900 frames reports 28 sequences (16 roots), 895
objects and 128 registered events (15 at the pre-streaming run). The level's
own Kismet is unchanged; the extra events are the sublevels' LevelLoaded,
Touch, RemoteEvent, SequenceActivated and ContextAction events.

`SeqAct_MultiLevelStreaming_6` requests `Chapter1_L1_Sound_01` and
`Chapter1_L1_Music_01` at frame 1 and now waits for them:
`stream f2` loads both, `stream f3` makes them visible, the action finishes at
f3 and its `Finished` output fires at f4 (no linked op, the one remaining
streaming stop). A level loaded after `Kismet::initialize` goes through
`Kismet::add_level_package`, which adds its sequences/events and fires its
`SeqEvent_LevelLoaded` output 0. The old `MultiLevelStreaming`/`WaitForLevelsVisible`
"count the loaded packages as visible" stop is gone.

## Matinee

The 35 `Engine.SeqAct_Interp` objects that the streamed levels' `LevelLoaded`
events activate at frame 1 are now latent Matinees: `Matinee` resolves their
`InterpData` through the "Data" variable link, binds the group actors through
the links named after each group, advances `Position` with `PlayRate`, and
evaluates the movement/float/vector/colour/event/visibility tracks at the new
position. All 35 are `bLooping=1` and their movement/event tracks are empty, so
they loop (67 wraps in 900 frames) and never fire Completed; the cooked
`Completed` links are empty. The anim-control, sound and director tracks are
counted and dropped (no skeletal/audio/camera systems). `docs/MATINEE.md` has
the inventory, the recompiled-function evidence, the supported tracks and the
host/Vita3K numbers. `--kismet-trace` prints `matinee ...` lines next to the
`kismet ...` lines; the per-tick Matinee cost is ~0.03 ms for the 35 ambient
actions.

## Natural context lifecycle: operand diagnosis (AP)

This supersedes the earlier claim that StartContextAction returns at its gate.
On integrated a982aec, the chapter1_progress press reaches
`Chapter1_L1_Doctor_S.TheWorld.PersistentLevel.ContextActor_0`, with Alice set
to the live AlicePawn, MaxTriggerTimers=-1, bEnabled=true, Physics=1
(PHYS_Walking), and bShrinkingModeActive=false. All three early-return tests
pass. The cooked function sets both action flags, then ExecuteContextAction
increments TriggerTimes and calls EndContextAction synchronously: this actor's
bBlendRotation and bBlendPosition are both false. A post-dispatch
bContextActionStarted=false is therefore expected, not evidence of rejection.

The first divergence is Engine.Actor.ActivateEventClass's ClassIsChildOf
expression (bytecode 41, Evt.Class at 65, conditional jump 38 to 171).
Core.Object.Class is a ClassProperty at property-buffer offset 64. The old VM
reads a null serialized slot even though the event's object header identifies
AliceGame.SeqEvent_ContextActionActivated. The VM now reads that intrinsic
property from the dynamic object header; ordinary ClassProperties keep their
existing storage semantics. No gameplay predicate or flag is overridden.

That correction exposes CheckActivate's native argument bugs: the returned
ActivateIndices reference was discarded, the fifth optional bPushTop argument
was not consumed, and an empty array was treated as no outputs. The native now
reads the array, consumes the optional argument, releases its temporary copy,
and maps an empty list to all outputs, as the game's SUB_826C2390 wrapper does.
Explicit nonempty indices still select only those outputs. Queue priority
remains outside the existing immediate activation model.

The required-data player test now checks the actual prefab event identity
(`Main_Sequence.Prefabs.PRE_LDN_Interact_Seq_0.SeqEvent_ContextActionActivated_0`),
Originator=ContextActor_0, Instigator=the pawn, TriggerTimes and TriggerCount
changing from zero to one, both action flags cleared, and the linked
SeqAct_ToggleUI_1 and SeqAct_SetCameraTargetAdvanced_0 activating and leaving
the active state on later ticks. It also retains hold/release coverage and
fails on absent assets. The route calls only LocalPlayer::set_context_button;
no rescue event, premature EndContextAction, teleport, or forced gate is used.

A like-for-like 900-tick host comparison reports 30 -> 31 events and 64 -> 66
operations, with six touch firings, 16/16 geometric stops and zero script-error
groups on both sides. The real event fires at Kismet f216; downstream ops
activate f217 and finish f218. These counts describe this snapshot, not fixed
acceptance criteria. The route still changes collision selection and heading;
manual equivalence remains open. UI/camera operations still use documented
subsystem placeholders: their script lifecycle completion does not establish a
visible door/camera/UI result or original-game/hardware fidelity.

The broader script-smoke check also reaches UI warning strings using Class.Name.
Core.Object.Name must likewise read the object header, including class objects
without property storage. A separate synthetic case covers this. Treating Name
as an ordinary stored field after fixing Class would turn eight previously
successful synthetic UI calls into storage errors; the header-backed Name read
closes that directly exposed regression without changing the UI scripts.

## Standard Engine ops (kismet-ops branch)

The VoT_03 Cheshire Cat cinematic uses the inherited SequenceAction handler
for ForceResetCamera. Its player variable supplies player controllers rather
than the Matinee camera or the player's pawn. The same handler path dispatches
the cinematic input toggle in this sequence. The cooked controller can refuse
the reset while that input veto is set. The enabled, unlinked Out still fires
immediately, and the Matinee's separate Completed pin clears the input veto.
An admitted request arms the pawn for the cooked camera modifier. It does not
set the view or wait for a camera update. Other cinematics retain their existing
host coverage.

`src/core/kismet.cpp` also implements the plain Engine ops the W1 fight graph
reaches, all dispatched in `run_native_activated` by exact class path, with
one unit case per op in `tests/unit/test_kismet_ops.cpp`:

- `Engine.SeqAct_Gate`: In/Open/Close/Toggle. Open and a fresh Toggle arm
  `CurrentCloseCount = ActivateCount + AutoCloseCount` (one less when the In
  impulse is present in the same activation); an In impulse fires Out only
  while `bOpen`, and an open gate closes itself when `ActivateCount` reaches
  the threshold.
- `Engine.SeqCond_CompareBool`: `bResult` = AND of the linked "Bool" vars
  (written to the writeable "Result" link when present); True (0) or False (1)
  fires.
- `Engine.SeqCond_CompareInt` / `Engine.SeqCond_Increment`: `ValueA`/`ValueB`
  are read from the "A"/"B" `SeqVar_Int` links (`IntValue`), Increment adds
  `IncrementAmount` to A and writes it back to the linked "A" var; outputs
  0..4 are A<=B, A>B, A==B, A<B, A>=B.
- `Engine.SeqAct_ToggleGodMode`: Enable/Disable/Toggle set the target
  controller's `bGodMode` (a pawn target resolves to its `Controller`).
- `Engine.SeqAct_ChangeCollision`: `CollisionType` is derived from
  `bBlockActors`/`bCollideActors` (COLLIDE_BlockAll=2, COLLIDE_TouchAll=4,
  else COLLIDE_NoCollision=1) and applied to every Target's
  `bCollideActors`/`bBlockActors`/`bIgnoreEncroachers`/`CollisionType`; the
  component untouch/reattach has no physics system to run on and is logged
  once.
- `Engine.SeqAct_AttachToEvent`: each linked event of `EventLinks[0]` is
  duplicated into the parent sequence (template copy of the source event),
  its `Originator` set to the resolved attachee and registered, so the
  actor's `TriggerEventClass` -> `FindEventsOfClass` path fires the copy.
- `Engine.SeqEvent_Death` / `Engine.SeqEvent_Destroyed`: registered like every
  event; `Kismet::notify_death` (pawn or its controller as originator) and
  `Kismet::notify_destroyed` (called from `World::destroy`) fire them. With no
  damage system, the only death signal is a dead pawn being destroyed, noted
  once.
- `Engine.SeqVar_External`: linked variables resolve through the parent
  sequence's `VariableLinks` entry whose `LinkVar` is the external's name,
  recursing through nested externals, in `link_objects`/`var_object`/`var_bool`/
  `var_int`.
