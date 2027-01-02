# GOG 41238 tutorial world

Run the host checks in `contracts/2026-12-16-me-tutorial-world.contract.md`.
`me_world` checks adoption, not gameplay. `--play` starts a separate fresh
world, selects the GameMode of `TrainingArea UIDataProvider_TdMaps`, runs
InitGame, routes BeginPlay by level, and checks local player creation and
the first 60 ticks. A missing binding or event error is a failure, even if
the script subsequently creates a controller.

## Ownership correction

The old bake iterated every mesh component export in a map package. A
package is not a list of placements. The independent package census
(`$D/reports/me-actor-inheritance.log`) found 3746 native actor slots, 3744
non-null references, 2564 direct component exports under those actors and
219 component templates outside the level. Of the templates, 198 carried
meshes. Six template owners were InterpActors.

There are **29** live InterpActors: 21 own explicit component exports, eight
inherit a prefab component without exporting an override. Each of the eight
needs a separate VM child with its own owner and transform. The VSC binding
uses the child path; ALC3 relocates the pair (actor export, template export)
to the matching private child. The PC cache identity changed. The cooker
compares each relocated triangle's corners, rank, actor, component and flags
against the flat source. Do not mix the old scene or ALC3 with this world.

## Host results, 2026-12-16

- `$D/world-qual-2`: 2408 rendered placements, 736039 triangles, 3419 draws,
  957 batches, 284 textures, 1492 atlas and 885 vertex lightmaps. All 533
  material overrides preserved. Six levels emit LOD clusters; seven maps
  load. The audio level has no static collision.
- Seven ALC3 levels, 2411 mesh instances, 73 blockers, 113 BSP faces.
  Separate trigger image: 62 volumes, 744 faces. 12066105 bytes total.
- After releasing package bytes: 3744 actors, 159 tutorial checkpoints,
  29 resolved mobile bindings, 28 visible. The checkpoint trace hits
  `StaticMeshActor_162` at Z=5760 with normal Z=1.
- Of 338 sequence exports, 228 are UIStateSequence, 70 UISequence and five
  belong to Prefabs. The 35 level-owned graphs contain 127 `SeqEvent_`
  and 104 `SeqEvt_` events. Registration: 231 VM calls, zero errors.
- The old ALC3 is rejected at load. The old VSC fails the live actor set
  check. Logs: `$D/reports/me-j3a-stale*.log`, `me-j3-b-{tests,collision,scene,lod,play}.log`
  and `me-j3-c-world.log`. 1131 unit tests passed.

The original play probe crashed on a write to `TimerTimeDilation`. The PC
`Engine.Actor.TimerData` exports only TimerObj, Count, Rate, FuncName and
bLoop. Both the set and tick paths now support that layout. The next probe
reached `TdSPTutorialGame` and `TdPlayerController` login but failed during
InitInputSystem. No device metrics in `ME_SP00.md` apply to the corrected
assets until another physical qualification.

## Stationary startup (host)

`$D/reports/me-j3-fresh-*.log` covers the 1131 unit cases, loader smoke,
collision, scene, LOD and both world runs. All eight ALC images, VSC and
LOD in `$D/world-qual-3/fresh` match the previous cook by SHA-256.
Offline registration plus the rotation check: 232 VM calls, zero errors.

`--play` selected `TdSPTutorialGame`, created the local player, input and
camera, then ran the script's PostLogin/RestartPlayer. At frame 60:

- 35 sequences, 231 events, 41 activations, 16847 VM calls and 310571
  steps including the checks. No failed events or missing natives.
- `TdTutorialPawn` at (-4813.6, -7903.8, 5850.0), `MOVE_Walking`.
  The test checks both Pawn and myPawn: the parent Possess can set Pawn
  and fail before its override assigns myPawn. In that case PlayerMove
  used to access a null context for GetWalkAcceleration at offset 908.
- 94 movement slots, 61 private move objects. Right, left and generic
  wall-run states (4, 5, 40) share the instance created from class 40.
  CacheAnimNodes found both private MasterSync nodes. Graph lookup
  precedes mesh decoding; these checks do not certify a skinned pose.

No audio manifest was configured (`ready=0`). Group gain was exercised
on the mixer, not on a speaker. The unexercised arm material/pose path
and team formations still fail explicitly if requested. No controller
motion, parkour, replay, checkpoint completion or Vita FPS is inferred
from this run.

## PC stick replay (host)

`me_world <data> <collision> <scene.vsc> --pad` reads `PadSample` rows on
stdin after parsing `dt lx ly rx ry context [mask]`. The stick gate uses
no buttons. Each row applies to the real player after the 60 startup ticks.
`pad` output columns are player tick, raw LY, script aForward, XYZ position,
XYZ velocity, XYZ acceleration, pawn yaw, physics, movement and Kismet count.

`python3 tools/me_check_input.py "$D/host-me/me_world" "$D" "$OUT"` launches
two processes and compares every row. No transform or velocity is replayed.
On the fresh SP00 cook, six samples inside the dead zone held the spawn.
Thirty full forward samples at 60 Hz moved 141.08 units along heading, with
485.40 units/s at tick 96 (above SpeedMaxBaseVelocity 400). After 90 neutral
samples speed was 0.00146 units/s. Z stayed 5850. All 126 rows matched.

The first two forward samples exercise both GetWalkAcceleration and
GetSprintAcceleration. The latter reads a transient curve, not a serialized
acceleration table. The PC builder (0x012c2db0) samples the supplied linear
speed curve, inverts it, and estimates acceleration at eleven speeds.
The fourth sample reaches the custom animation stop path. An inactive
slot has no blend to cancel; this result does not test an animated pose.
This is a host check of forward movement, not camera or hardware validation.

## Live view (GOG 41238)

The extended gate also reads `view` rows (tick, eye XYZ, pitch/yaw/roll,
horizontal FOV, controller pitch/yaw). It turns both axes for 12 ticks,
strafes for 14, then brakes for 60. Two new processes matched across all
212 player and camera samples. Travel was 141.08 forward and 85.37 sideways.
The camera follows the current input rather than a one-frame-old yaw with
zero pitch. CheckViewTarget now sees the possessed pawn, not the controller.
The script reads EyeJoint with mesh import, component and actor transforms;
the blocking query uses the seven ALC3 levels and live actors. Camera cuts
are supported, not timed blends. The renderer still ignores camera roll.

At 60 ticks the host had decoded two meshes and three clips (1,099,082
bytes decoded, 7,588,435 retained). This is not a character rendering test.
Player bodies are staged from the tutorial pawn defaults before streams
close. The previous fixed-view path does not stage them.

On MEDGE0001 only, `ux0:data/MirrorsEdge/sp00/live.flag` selects stick control.
The matching scene, VSL and VTX files belong in `sp00`, and all eight
ALC3 files in `sp00/collision`. No `.views` sequence or free camera runs
in this mode. START ends the render loop. Without the marker the earlier
loader / fixed-view behavior remains available. The first live build uses
eboot SHA-256 `71498c005179f626614281b57de94415f573ae62e13d41ade26517f871641bed`.
