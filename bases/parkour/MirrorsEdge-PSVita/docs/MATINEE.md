# Matinee (SeqAct_Interp)

The first level's Matinees are the `Engine.SeqAct_Interp` objects in the streamed
sublevels' `Main_Sequence` trees. This file records what the packages hold, how
the engine plays them (from the game's own recompiled functions and cooked
classes), what `src/core/matinee.cpp` implements, and the measured host and
Vita3K results.

## Historical PlayerStart inventory

This 35-start inventory predates the checkpoint-default streaming changes. The
current checkpoint run starts 46 interps; current measured results appear below.

50 `Engine.SeqAct_Interp` instances live in 6 of the 23 level packages (all
non-CDO, with real property storage). `bLooping` is the cooked value; lengths
are `InterpData.InterpLength`.

| Package | Interps | Looping | Sum of lengths | Activated by LevelLoaded (first 900 frames) |
|---|---:|---:|---:|---:|
| Chapter1_L1_LSP_Market | 29 | 22 | 319.46 s | 22 |
| Chapter1_L1_LSP_Road | 11 | 9 | 246.67 s | 6 |
| Chapter1_L1_LSP_DocUp | 5 | 5 | 77.10 s | 5 |
| Chapter1_L1_LSP_DocLow | 3 | 2 | 40.60 s | 2 |
| Chapter1_L1_Cin_114 | 1 | 0 | 61.00 s | 0 |
| Chapter1_L1_Minge_01 | 1 | 0 | 0.57 s | 0 |
| **total** | **50** | **38** | **530.26 s** | **35** |

`Chapter1_L1_P`, `Doctor_Ins`, `Doctor_Ext`, `Doctor_Office`, `Doctor_S`,
`Doctor_Ins2`, `Minge_02`, `Minge_World`, `Sound_01` and `Music_01` hold no
`SeqAct_Interp`. The one in `Cin_114` is the opening cinematic.

The 35 that activate in the first 900 frames are exactly the
`SeqEvent_LevelLoaded` output-0 targets of the streamed levels (2 DocLow,
5 DocUp, 6 Road, 22 Market). **All 35 have `bLooping=1`**, so the game never
reaches their end and never fires "Completed"; all three of their output links
("Completed", "Reversed", "Skipped") have no linked op in these packages. They
are ambient loops: 49 movement tracks, 62 anim-control tracks, 2 event tracks,
1 director track and 1 sound track. All 49 movement tracks have **zero keys**
(49 `PosTrack` and 49 `EulerTrack` empty). The earlier report that both event
tracks had zero keys was incorrect: the Market violinist track has a key at
Time=0 linked through its action's Sound_Violinist output. The single director
track has zero cuts. Skeletal/audio track limitations are listed below.
Their lengths run from 3.33 s to 32.90 s, so over the historical 900-frame run the
35 actions wrap 67 times.

All 50 Matinees together carry 230 tracks:

| Track class | Count | Supported |
|---|---:|---|
| Engine.InterpTrackAnimControl | 101 | no (skeletal animation) |
| Engine.InterpTrackMove | 83 | yes |
| Engine.InterpTrackFloatProp | 11 | yes |
| Engine.InterpTrackSound | 19 | no (audio) |
| Engine.InterpTrackEvent | 6 | yes |
| Engine.InterpTrackFaceFX | 4 | no; yes in Mirror's Edge ([the faces](engine/rule-face-clips.md)) |
| Engine.InterpTrackDirector | 3 | streaming view and live camera target |
| Engine.InterpTrackVisibility | 2 | yes |
| Engine.InterpTrackFade | 1 | yes (`me_camera_fade`, drawn by the colour table) |

Group actors are bound through the `SeqAct_Interp` variable links: the link
desc "Data" holds the `InterpData` object directly in this cook (not a
`SeqVar_InterpData`), and every other link desc names an `InterpGroup` and
stores the bound actor directly (for example `CamSofa -> CameraActor_0`,
`Alice -> AliceGameSkeletalMeshActorMAT_0`, `SkDoor ->
SkeletalMeshActorMAT_1`). `InterpGroup.GroupName` matches the link desc
case-insensitively. Example: `Cin_114` has 19 groups (1 director, 3 characters,
7 cameras, doors, props, Foley), 40 tracks and a 61.00 s length.

## Engine behaviour (from the recompiled game)

The script-visible class is `Engine.SeqAct_Interp`; its engine side is C++
(`USeqAct_Interp`), so the cooked class has no `Activated`/`Update` bytecode.
The three script natives and the curve evaluator are the symbolised entry
points used here:

| Function | Evidence | Effect |
|---|---|---|
| `Engine.SeqAct_Interp.SetPosition` | `SUB_824D8F60` | reads `NewPosition`/`bJump`, then calls the internal position update `SUB_825B8F98`, which jumps through the op's virtual table slot +472 and republishes linked variables (`SUB_826BBFB8`) |
| `Engine.SeqAct_Interp.Stop` | `SUB_824D9028` | stops playback and terminates the groups |
| `Engine.SeqAct_Interp.AddPlayerToDirectorTracks` | `SUB_824D9038` | binds a player controller to a director group |
| `Engine.SequenceOp.GetInterpDataVars` | `SUB_826BC920` | returns the `SeqVar_InterpData` variables of the "Data" link |
| `Core.Object.EvalInterpCurveVector` | `SUB_822F0CF8` -> `SUB_82300E08` | evaluates an `FInterpCurveVector` |
| `Core.Object.EvalInterpCurveFloat` / `Vector2D` | `SUB_822F0C18` / `SUB_822F0E00` | same point modes for 1D/2D curves |

`SUB_82300E08` fixes the point layout and the modes: the cooked
`FInterpCurvePointVector` stride is 44 bytes (InVal +0, OutVal +4,
ArriveTangent +16, LeaveTangent +28, InterpMode +40, `InterpMethod` at curve
+12). Mode 0 (`CIM_Linear`) interpolates the two OutVals; mode 2
(`CIM_Constant`) returns the first OutVal; modes 1/3/4/5
(`CIM_CurveAuto`/`CurveUser`/`CurveBreak`/`CurveAutoClamped`) use the cubic
Hermite basis with the **stored** tangents scaled by the segment length. The
`InterpMethod` value 2 (`IMT_UseBrokenTangentEval`) branches to a variant
evaluator (`SUB_82302CA8`); the cooked tracks use method 0. Clamped auto modes
carry the tangents the cooker baked, so no runtime clamp is added.

The class properties that drive the behaviour (offsets are the engine's; the
runtime uses the linker's layout):

- `InputLinks`: Play (0), Reverse (1), Stop (2), Pause (3), Change Dir (4),
  BlendOut (5), BlendIn (6).
- `OutputLinks`: Completed (0), Reversed (1), Skipped (2).
- `InterpData`, `PlayRate` (1.0), `Position`, `ForceStartPosition`,
  `bIsPlaying`, `bPaused`, `bLooping`, `bRewindOnPlay`, `bNoResetOnRewind`,
  `bRewindIfAlreadyPlaying`, `bReversePlayback`, `bForceStartPos`,
  `bSkipUpdateIfNotVisible`, `bIsSkippable`, `GroupInst`, `TerminationTime`,
  `CameraCuts`. This build stores the saved transforms and visibilities in
  `SavedActorTransforms`/`SavedActorVisibilities` map properties.
- `Engine.InterpData`: `InterpLength`, `InterpGroups`.
- `Engine.InterpGroup`: `GroupName`, `InterpTracks`, `bVisible`.
  `Engine.InterpGroupDirector` is the camera-director group.
- `Engine.InterpGroupInst`: `Group`, `GroupActor`, `TrackInst`.

The engine order this runtime follows (names from the UE3 class interface; the
cooked fields and the evaluator above are the evidence):

1. **Activated(input)**: first play resolves `InterpData` through the "Data"
   link, creates a group instance per `InterpGroup`, binds each group actor
   through the variable link whose desc is the group name, saves the actor
   transforms/visibility/physics and initialises the track instances. `Play`
   rewinds to 0 (or `ForceStartPosition` when `bForceStartPos`), `Reverse`
   starts at `InterpLength`, `Stop` terminates, `Pause` pauses (Play resumes),
   `Change Dir`
   flips `bReversePlayback`; `BlendIn`/`BlendOut` change the blend weight.
2. **Update(dt)**: when playing and not paused, `Position += dt * PlayRate *
   (+1|-1)`. At the end `bLooping` wraps the position (no output), otherwise
   the position clamps to `InterpLength` or 0 and the action fires
   `Completed` (index 0) or `Reversed` (index 1) and terminates.
3. **UpdateInterp(position)**: every group instance runs its track instances
   at the new position: movement, float/vector/colour properties, event,
   visibility; the other track classes are activated and logged once (below).
4. **TermInterp**: restores the actors' saved physics (and, on Stop, their
   saved transforms/visibility), then `InterpolationFinished`.
5. **Event tracks**: a crossed key activates the owning `SeqAct_Interp` output
   whose `LinkDesc` matches `EventName`. It does not search for a global
   `SeqEvent_RemoteEvent` with that name. The cooked Market action
   `SeqAct_Interp_9` has `Sound_Violinist` output 3 linked to `SeqAct_PlaySound_0`.
   The initial position is included once on the first advancing update and each
   loop entry; ordinary forward ranges are `(previous,current]`, backward ranges
   `[current,previous)`. Pause/resume does not rearm the initial boundary; explicit
   seeking does not leave a stale pending start. Exact boundaries replace the old
   epsilon extension that could fire a key early and then again on the next tick.
6. **Actor callbacks**: `InterpolationStarted`/`InterpolationChanged`/
   `InterpolationFinished` are `AActor` engine virtuals. This game's cooked
   `Actor` class defines no script functions with those names, so the runtime
   sends them as optional script events (no-ops here) and applies the visible
   effects: `Physics = PHYS_Interpolating` (7) while a movement track drives an
   actor, the saved physics afterwards, and the transform writes.
7. **Enums**: `EInterpCurveMode` (Linear 0, CurveAuto 1, Constant 2,
   CurveUser 3, CurveBreak 4, CurveAutoClamped 5), `EPhysics`
   (`PHYS_Interpolating` 7), `EInterpTrackMoveFrame` (`IMF_World` 0,
   `IMF_RelativeToInitial` 1), `EInterpTrackMoveRotMode` (`IMR_Keyframed` 0,
   `IMR_LookAtGroup` 1). `InterpTrackMove` stores `EulerTrack` as
   `FRotator::Euler()`: (Roll, Pitch, Yaw) in degrees, converted to the
   runtime's 65536-per-turn rotator.

## Implementation

`src/core/matinee.{h,cpp}` owns the play state; `Kismet` creates one instance
and calls it from `activate_input` (the interp inputs act immediately, they are
not queued like other latent ops), from the latent `Update` path, and from the
`SetPosition`/`Stop`/`AddPlayerToDirectorTracks` natives. The Kismet trace gets
the Matinee lines through the same buffer (`--kismet-trace`).

Implemented:

- Curve evaluation over the real `InterpCurveFloat`/`InterpCurveVector`/
  `InterpCurveLinearColor` structs: all point modes, stored tangents, out-of-
  range values, constant segments, linear segments, cubic Hermite.
- Movement tracks: `PosTrack`, `EulerTrack`, `MoveFrame` world/relative-to-
  initial, `LookupTrack` group selection, `RotMode` LookAtGroup,
  `bUseQuatInterpolation`, `bDisableMovement`, zero-key tracks dropped, `Physics = PHYS_Interpolating`
  and the saved physics restored on completion.
- Float, vector, colour and linear-colour property tracks writing
  `PropertyName` on each actor of the group or on one of its components (`Component.Property`; float/byte/int/bool and Vector/FColor/
  FLinearColor structs).
- Material (number and colour) and particle parameter tracks.
- Event tracks (`EventTrack` keys, forward/backward and jump flags, owning
  action's named output links) and visibility tracks (`bHidden`).
- For level streaming, the latest active Director with a resolvable camera
  supplies the view. Its last `CutTrack` key at or before `Position` selects
  a group by `TargetCamGroup`. Streaming samples the camera actor's current
  location, including during pause and reverse playback. An explicit streaming
  view override still takes priority.
- With live pad input, `Engine.Camera.CheckViewTarget` uses that same
  `CameraActor` as the local camera's active target. Cooked `UpdateCamera`
  computes the POV and FOV. Pending blends and script-local copies of
  `ViewTarget` are left alone.
- Completion/reverse outputs, looping wraps, `PlayRate`, `bReversePlayback`,
  `bRewindOnPlay`, `bRewindIfAlreadyPlaying`, `bNoResetOnRewind`,
  `bForceStartPos`/`ForceStartPosition`, Pause/Change Dir/Stop, `Position` and
  `bIsPlaying`/`bPaused` script fields.
- Saved actor state for Stop restore; group actors are released if destroyed
  (`Matinee::remove_actor` hook).

Streaming runs before Kismet. On natural completion a parked player can
still be outside every streaming volume. In that case the last cut can
cover the next two streaming passes, one for the completion output and
one for its linked actions. This bound uses Kismet updates, so menu pauses
do not consume the handoff. A covered player view takes priority during
the handoff. Explicit Stop, a disabled track or a missing camera supplies
no fallback. No level is pinned by a Director.

The live camera remembers the target it held before the first cut.
During the handoff it can keep its own last cut, but an explicit new
target takes priority. At release it restores the prior target if still
live. A missing or destroyed target, including a pawn replaced by
`SwitchLand` outside a cinematic, falls back to the controller's live
view target and then its pawn. Unloading a level clears saved references
to its actors. With no valid replacement, the camera still reports the
invalid target.

The Chapter 3 London Ride exercises this distinction. Start
`Chapter3_L1_P` with chapter arrival 27 and a host movie backend.
Without an explicit view or level request, `Cin_Ride` must stay visible
after the opening teleport. Check for one `C3_312` start, the authored
unload of `Cin_Ride`, and the `CP_AfterRide_Done` remote with both
`Thread_01` and `Thread_01_S` visible. Verify both checkpoint writes
after draining the worker so I/O timing cannot change the gameplay check.
For the live path also apply a neutral pad each tick. Compare the cached
POV with each active camera's location, rotation and `FOVAngle`, then
check the camera returns to the replacement pawn after teleportation.

Run the host regression on either edition with a fresh private output.
For NRM1, stage `packages/`, the corresponding `pack-id`, and the matching
`native-retention/Chapter3_L1_P.nrm` together. The retained pass only
needs the packages and configuration. Use the same build for the
retention cook and the fixture.

```sh
cmake --build "$BUILD" --target amr_ch3_ride_fixture amr_native_retention_cook
mkdir -p "$DATA/native-retention"
"$BUILD/amr_native_retention_cook" "$DATA/packages" "$CONFIG" "$DATA/pack-id" \
    "$DATA/native-retention" Chapter3_L1_P
for storage in retained nrm1; do
    for mode in live headless; do
        "$BUILD/amr_ch3_ride_fixture" "$DATA/packages" "$CONFIG" "$storage" "$mode" \
            "$DATA/save-$storage-$mode" || exit 1
    done
done
```

The fixture refuses an existing save directory. A 45-tick test backend
stands in for movie playback. With the two measured cooks, each of the
four runs reaches the remote on frame 3253 and drains two successful
writes. The live path checks all 3237 active camera samples and the
return to the controller's current pawn at frame 3245. These are checks
of camera state, streaming and chapter logic. Movie decoding, fades,
interpolation and the device renderer need separate qualification.

Divergences (also listed in `docs/KNOWN_DIVERGENCES.md`):

- Director switches are cuts. Interpolation between camera targets and
  per-player Director binding are unsupported.
- Anim-control, sound, FaceFX, fade
  (post-process), particle and toggle tracks are activated, counted and
  dropped by Matinee. This does not describe the separate Alice animation or
  cue/mixer/audio-output systems, which exist. The ambient Matinees advance
  and loop; their zero-key movement tracks do not move actors. Event tracks
  can still start real cue playback through linked SeqAct_PlaySound actions.
- No blend weight (`BlendIn`/`BlendOut` log once), no client-side skip
  (`bIsSkippable`/`bSkipUpdateIfNotVisible` ignored), no replication
  (`ReplicatedActor` ignored), no `Base`-children propagation (the world has no
  attachment update), no multi-`InterpGroupActorInfo` binding (this cook
  stores direct actors in the variable links).
- `bLooping` Matinees never fire Completed, exactly as the engine: none of the
  35 first-900-frame actions completes.

## Chapter 1 progression route

The `chapter1_progress` route never reaches a moving door: the only
`InterpActor` it meets (`Doctor_Ins.InterpActor_0`) is unhidden by the first
touch and has no Matinee, and the street/door Matinees (`LSP_Road`
`SeqAct_Interp_9`, 15.67 s keyed move) are outside the orphanage floor. A moved
actor's cook-time static triangles do not move. Instanced `InterpActor`
meshes and movable blocking brushes have separate live collision paths.

The retail movement profile applies the hard-relative branch of
`UWorld::MoveActor` when a move track changes or restores a base's pose.
Non-skeletal `PHYS_Interpolating` children, and non-blocking hard attachments,
use the child's relative transform composed with the new base transform.
This also reaches children whose `Base` is set before `Attached` is populated.
Movable brushes keep their local geometry and query it under the new pose.
This is the transform propagation only. Swept encroachment and rollback,
soft-base pawn movement and skeletal attachments remain separate.

## Current integrated host results (3862e51)

Frozen archive, 900 ticks, 0 script-error groups in checkpoint, PlayerStart and
progress scenarios. Checkpoint/progress: 46 interps, 46 starts, 45 playing,
1 completed, 9 events, 87 loop wraps, 45 latent. PlayerStart: 35 interps, 35 starts,
35 playing, 0 completed, 9 events, 67 loop wraps, 35 latent. The natural violinist
request now occurs without an injected audio diagnostic. Hardware playback of
this correction is not yet qualified. Proof: ../amr-data/integrated-3862-proof.

Sixteen Matinee unit cases include initial-position once-only firing, pause/
resume/seek/restart, forward wrap, reverse endpoints, no epsilon-early firing
and a same-name remote-event negative control. Full integrated suite: 248 cases,
zero failures. The older figures below are retained as historical evidence.

## Historical results

Host, `./build/host-t/amr_world ../amr-data/packages --ticks 900` (no input):
527 actors, 0 script error groups, 3,784 steps/tick, pawn final
(36633.00, 2159.00, 116782.99), Matinee line:
`matinee: 35 interp(s), 35 start(s), 35 playing, 0 completed, 0 reversed,
0 event(s), 67 loop wrap(s), 35 latent`.

Host with `--input forward:30-150`: same 527 actors, 0 script errors,
3,808 steps/tick, pawn final (36470.95, 1512.07, 116782.99), the same Matinee
line. The ranked Kismet stops lose the 35 Matinee entries; the remaining are
20 "Beginning of Level" unlinked outputs, 3 `SeqAct_AttachToActor`, the
SwitchLand/PlaySound/multi-level outputs.

Vita3K run `20261114T073943` (`tools/vita3k_run.py`, 900 ticks, forward
30-150, staging `../amr-data/vita-stage`): identical Matinee line, 527 actors,
0 script errors, 3,808 steps/tick, pawn final
(36470.95, 1512.07, 116782.99); VPK 738,285 B. The 35 Matinee states add a few
hundred bytes (35 `Play` records, no live track instances), not a measurable
heap change.

`tests/unit/test_matinee.cpp`: 12 cases (linear/constant/range, cubic and
clamped tangents, synthetic move + completion, float property track, event
track, looping wrap, reverse output, pause/change-dir, stop restore, real
`Cin_114` camera keys, real `LSP_Road` 15.67 s non-looping move whose Completed
output starts `SeqAct_Interp_9`, relative frame with a rotated actor). Full
suite 162 cases, 0 failed.
