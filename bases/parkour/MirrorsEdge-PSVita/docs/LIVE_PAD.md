# Live pad and host replay

The Vita game frontend and `amr_world --pad-script FILE` share
`LocalPlayer::apply_pad`, the cooked `PlayerTick`, loaded-world collision, and
`AlicePlayerCamera.UpdateCamera`. This mode is opt-in (`ScenarioOptions.live_pad`)
before startup. Fixed-step `--input`/routes retain the baseline native registrations
and camera cache so their pawn/controller/route bit rows remain comparable.

A transcript has one sample per frame, comments starting with `#`, no header:

```
# dt(seconds) lx ly rx ry context_down
0.02 128 128 128 128 0
0.04 128 0 128 128 0
```

Stick values are physical bytes: centre 128, up/left 0, down/right 255. The
simulation delta is the same clamped value used live, in [1/240, 0.1] seconds;
nine significant decimal digits round-trip a recorded float. Every row runs
once; the file determines the tick count. `--input` and `--route` are rejected
with a pad script. `--pad-trace` prints raw bytes/dt, processed axes, RawJoy axes
and camera POV every frame. Without it the diagnostic prints once per simulated
second, as it does in live game mode.

On the Vita, explicit `pad_record 1` in `run.cfg` enables a per-frame transcript
at `ux0:data/amr/pad.txt`; it is off by default. Opening failure stops the run
with a message. The transcript closes at normal game-loop shutdown. A later
host replay consumes that file directly. This change was built on the host;
no deployment, console, FTP, capture or hardware lock was used.

Run the repeatable host proof (private data remains outside git):

```
python3 tools/prove_live_pad.py --build build/host-bi \
  --packages /path/to/amr-data/packages --out /path/to/amr-data/bi-pad-proof
```

It writes synthetic corridor and steering byte samples, runs each twice with
variable dt, checks monotonic corridor movement and steering, and compares all
per-frame pad/camera/pose/bit rows. These samples do not reconstruct the attended
session, whose raw pad samples were not recorded. The required-data CTest also
checks the rendered in-place bone palette and script GetCameraViewPoint identity.

## Evidence and changes

* `Xe-AliceInput.ini` in `Coalesced_INT.bin`, `[Engine.PlayerInput]`, binds
  XboxTypeS_LeftX/LeftY to aStrafe/aBaseY (speed 1, dead zone .3), RightX to
  aTurn (1, .2), RightY to aLookUp (.8, .2). The shared byte adapter follows
  these values and normalizes each side of 128 separately. The cooked
  `AlicePlayerInput.PlayerInput` first copies these axes into RawJoy* itself,
  then applies its 2*4800 movement and dt-scaled look processing. Feeding RawJoy*
  directly would be overwritten. The previous direct-axis choice was valid;
  the scene-camera dead zone of .18 and missing pitch multiplier were not the
  cooked binding policy. Right Y stays down-positive: LookUpScale=-250 then
  makes stick-up produce positive camera pitch, fixing the previous double
  inversion. This adapter covers these four bindings and context,
  not the full command interpreter or user remapping.
* The previous renderer faced the pawn, while movement used controller yaw in
  an eye-only cache. Strafing turned the pawn and therefore the displayed view,
  without turning the movement basis the same way. Live mode now obtains the
  rendered position/rotation/FOV from CameraCache.POV, runs the cooked
  AlicePawn.CalcCamera/CalcCamera3D and camera interpolation/penetration scripts,
  and lets the next input projection read that same cache. Near/far remain
  16/20000. The frontend honors script bAliceHidden and bHidden rather than
  extending a clipped camera back through a wall to satisfy a minimum distance.
* Existing SetCurAbilityCamera/SetCurCameraPreset stubs zero the referenced
  input struct. Script SetAliceAbilityCamera passes a cooked camera preset by
  reference, so this erased camera properties before they could be applied.
  Live mode installs preserving setters and current-preset getters/comparison
  before startup, initializes the pawn view target, and calls the script camera
  reset once. Wrapper evidence: SUB_82AADB28, SUB_82AADCB0, SUB_82AADF18;
  signatures in `tests/golden/native_inventory.csv`. No recompiled code copied.
* The AnimTree render palette retained baked Bip01 forward travel. A run cycle
  moved the visible body away from the collision pawn and then reset it.
  `render_bones(..., true)` now locks local Bip01.Y to bind while retaining X/Z
  sway/bob, matching the existing VAN fallback. Both body and outfit use that
  palette. Raw bone queries and physics remain separate; this is an in-place
  locomotion render policy, not general animation-root-motion extraction.

## Qualified scope

L1 ordinary third-person locomotion is covered. Camera native glue supplies
view location/rotation and the shared world/actor penetration query. It excludes
the controlled pawn from actor traces. The cooked script owns closest distance,
collision offset, interpolation and hide decisions. The native default
third-person solver preserves AlicePawn's already-calculated POV; a non-Alice
target errors rather than pretending to implement a generic solver. Post-process
and shake modifiers, moving-base transforms, complex-material collision and
obstruction translucency fades remain unimplemented and emit runtime notes.
Active stacked presets, previous-ability restore, combat/cinematics and nonzero
camera roll are not qualified. The GXM camera still supports yaw/pitch only.

The preserved autopilot render camera is not evidence for the live script-camera
path. The autopilot bit comparator covers pawn/controller/route fields only,
not rendered vertices or the complete VM. Host motion and camera assertions do
not replace an attended hardware usability check.

## Stationary fast-turn recovery (BL)

The attended pad transcript from 2026-11-14 reproduces a second locomotion
problem: after a wall stop, cooked `PlayerWalking.UpdateAccel` sets its out
acceleration to zero when the input/facing angle exceeds `AngleToFastTurn`
(0.1 radians) at zero planar speed. `UpdateDeltaRotation` receives that zero
acceleration and cannot rotate the pawn. The native turn/root-rotation pass is
absent. Live pad mode now supplies an in-place yaw towards the script's already
projected `InputVector`, bounded by cooked `RotationRate`, only for this stopped
fast-turn gate. Translation still comes from the next cooked PlayerMove and
normal collision; this does not move the pawn out of geometry or change input.
Targeting, cinematic, POI, ledge snapping and active turn/brake flags exclude
this fallback. Turn animation timing/root rotation remains an approximation,
reported once at runtime. Fixed-step public input and routes retain their old
turn path. The required-data corner fixture checks movement from the attended
wall position, separately from a full transcript replay whose trajectory changes
as soon as previously suppressed stationary turns become possible.

## Original stationary turns and London defaults (CR)

Supersedes the BL RotationRate bridge above: the original Mac game's native
view-rotation/pawn/camera snapshots show a 90/135/180-degree stopped turn in
one observed update; translation follows in one or two swaps. Live input now
commits the projected InputVector yaw directly, preserving cooked acceleration
cancellation and all existing special-mode guards. Camera/input projection stays
script-owned. The host first moves at 0.067 s at 30 Hz (formerly 0.833/1.233/1.633).
The original's camera stays steady during the stationary turn; camera changes
once moving or while right-stick input is present are not suppressed.

On the first live sample the checkpoint London pawn also receives its actual
archetype defaults pointer and authored walking/running caps. Cooked UpdateAccel
reads `Pawn.default.MaxRunningSpeed` every tick, so changing only its current
value cannot restore London's 400 uu/s instead of Wonderland's 585. Walking is
150. Fixed-step route startup retains its established path (900 bit rows unchanged).

Evidence: REPORT-CR.md and amr-data/cr-capture-20261115T180100/. The hook observes
GetViewRotation, SetDesiredRotation, PlayerUpdateCamera and CameraPenetrationCheck;
controller injection replaces only XamInputGetState's controller result. Per-frame
binary records and polls are retained. Original pose matching for the face uses
104 SpaceBases atoms and CameraCache.POV in a private copy of the host mesh
rasterizer. It is a geometry/diffuse comparison, not final live-shader parity.

The measured L1 profile/checkpoint also has CamBehaviorStyle=1 and HFOV70.
ResetAliceCameraProperties had reinstated the spawn values 0/90, enabling the
cooked AliceCamMod_BackOfPlayer behavior and rotating the input basis during
sideways movement. Restore the observed 1/70 *after* reset. This is the same
bounded checkpoint/profile projection as the saved start, not a general profile
loader or a blanket suppression of camera updates. Raw look input still works.
The missing basic-state fallback also uses the cooked requested GroundSpeed cap
to distinguish Walk from Run; the script does not set UE's bIsWalking flag for
analogue walking. Original and final host now select AliceL_Walk at 1.2.

## Finite live braking (DH)

The cooked `PlayerWalking.UpdateAccel` cancels acceleration above 150 degrees,
then requires exactly zero planar velocity to enter the stationary fast turn.
Legacy walking friction left a nonzero residual below its own 1e-4 integration
cutoff. Decimal speed 0.00 therefore concealed a permanently closed turn gate.
Live pawns now use the original `sub_82676888` braking: steps up to 0.03 s,
double ground friction, the time-weighted post-step velocity, and an exact zero
when the final squared speed is below 100. The original constants were read
from the guest image. No yaw tolerance or forced acceleration is added.
The existing one-update turn bridge consumes camera-projected InputVector,
so camera-in-front/forward and camera-behind/back take the same path. Its
atan2 target is signed; accumulated pawn yaw is reduced by rotator vector
conversion, and either sign of pi commits the same half-turn orientation.
Paced routes retain their legacy integrator to preserve the 900-row replay;
finite native braking is selected when physical pad control first attaches.
Turn animation/root-rotation parity remains subject to the existing CR limits.
