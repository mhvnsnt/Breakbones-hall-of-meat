# SP00 parkour on the host (GOG 41238, v536/lic43)

`me_parkour_probe` runs the PC `TdSPTutorialGame`, `TdTutorialPawn` and
`TdPlayerMoveManager` in `MeWorld`. It requires the matching SP00 ALC3 level
and volume cooks. It does not run a second controller or write back to the
packages. Each case boots a **fresh** world, settles for 60 ticks and uses
fixed 1/60 s input samples. These are independent movement tests, not a
continuous playthrough or a hardware result.

## Integration

`MeWorld::prepare` retains the root tracks of the ladders, the rolls and the falls from a beam before
releasing package bytes, then registers the v536 natives. After a successful
`session.start()`, the one gameplay call per unpaused frame is:

```cpp
session.tick_pad(sample);
```

The session owns one `MeParkourInput` and dispatches held and released
buttons across frames. Do not instantiate or register a second input path.
This also runs the world and audio ticks. Menu edges go to `press_hud`.
See `tools/me_parkour_probe.cpp` for the complete call order.

Translate platform buttons to **MeButton**, not raw Vita or `LivePadButton`
bits. Axes use the PC gamepad dead zone (0.3); L1 also holds `aUp`. Releases
precede presses and held actions do not repeat. The physical suggestions
match the prompts already displayed by `MeHud` on this base:

| Physical suggestion | Logical bit | Press | Release |
|---|---|---|---|
| L | `MeL1` | `Jump` | `StopJump` |
| R | `MeL2` | `Crouch` | `StopCrouch` |
| D-pad right | `MeR1` | `LookBehind` | - |
| D-pad left | `MeR2` | `AttemptReactionTime` | - |
| Cross | `MeCross` | `UsePress` | `UseRelease` |
| Square | `MeSquare` | `AttackPress` | `AttackRelease` |
| Circle | `MeCircle` | `LookAtPress` | `LookAtRelease` |
| Triangle | `MeTriangle` | `PressedSwitchWeapon` | `ReleasedSwitchWeapon` |
| D-pad up | `MeUp` | `ZoomWeapon` | - |
| Start | `MeStart` | - | `PauseGame` |

L2/R2 are logical triggers. A front end with extra triggers can use them
directly. Do not send attack together with QuickTurn or use together with
focus. Combat, use interactions and pause UI are not certified by these
replays. No shared player, world, audio or device source was changed.

## What runs

- `TdPlayerInput.Jump/StopJump` and `Crouch/StopCrouch` feed the controller.
  `CheckJumpPressed/Released` dispatch actions 1/2. `CheckCrouch` dispatches
  6/5. `LookBehind` dispatches 16. The move manager and the real move
  `CanDoMove`, `StartMove`, `StopMove` and landing scripts own transitions.
  The replay sets up the initial pose, not a sequence of movement states.
- `register_me_parkour_natives` is the binding inventory. It includes
  `TdMove_Jump.IsOkToJump`, `TdMove.MovementTrace`, `FindLedge`,
  `FindLedgeInFrontOfPlayer`, `CalculateRelativeExtent`,
  `GetMovementExclusionVolume`, `TdMove_WallRun.FindWallForward/FindWallSide`,
  `TdMove_WallClimb.DetectPossibleHandPlant`, `TdMove_Grab.CheckWallLegPlacement`
  and `IsHangingFree`, `TdMove_GrabTransfer.CheckContextMove`,
  `TdMovementVolume.FindClosestPointOnDSpline/GetSlopeOnSpline` and
  `TdMove_Landing.IsLandingOnSoftObject`. Other bindings cover speed sampling,
  mesh offsets, custom animation slots, the charged effect and the v536
  `Engine.Actor.Move/IsOverlapping/PlaySound` calls. Landing uses the
  seven-argument sound ABI and the existing particle lifecycle.
- PC addresses in `src/core/me_parkour.cpp` refer to this build only. Examples:
  `0x011ac0f0 -> 0x011f3620` gates jump notification, not launch;
  `0x01206f60` checks slots 81 and 9 after a ledge result of 2;
  `0x011fcee3` and `0x011fd24c` distinguish precise and arcing legs;
  `0x011f5000` gates frontal wall climb, `0x012062c0` probes the next hand
  plant, and `0x012a9580` evaluates the spline derivative. This is targeted
  behavior for the tested routes, not binary parity for every v536 branch.
- Scripted flying and wall modes need motion and ordinary actor touches
  outside the shared walking/falling integrator. In particular, riding the
  cable must touch the cylinder of checkpoint 159. For checkpoint brushes
  without a usable model shape, the layer tests the specific ALC3 component,
  maintains both `Touching` arrays and dispatches `Touch`/`UnTouch`. A lone
  `Touch` is insufficient: `WalkThrough.IsTouchingCheckpoint` queries the
  list again when `TdMove_SpeedVault.StartMove` emits tutorial event 21.
  The game evaluates order, movement criteria and resets. No completion
  event is injected by the probe.
- SP00 has one balance spline and one zipline. The beam brush is not in the
  volume cook; balance requires the authored spline **and** floor support.
  The cable also requires its nonblocking brush. The scoped collision adapter
  recovers upward support from reversed convex decks. On balance, a sub-unit
  detail-mesh seam can be cleared only after separate vertical and raised
  full-cylinder sweeps. No global collision or damage switch is used.

## Authored order and live checks

`audit` walks 35 sequences and 231 events, prints `link` edges, slots,
`MOVE_*` and `EMC_*` enums, starts, checkpoint criteria, movement volumes and
script call sites. The integers in parentheses on link lines are the event's
`MovementChallenge` and the action's `MovementChallege` (PC spelling); -1
means not a challenge endpoint. Node suffixes are not challenge IDs.

The movement track in `Tutorial_p.Main_Sequence`, following those edges:

```text
36 ButtonTest -> [EnablePlayerInput_5] -> 1 JumpTimingOne -> 2 SlideOne
 -> 3 JumpTimingTwo -> [FadeEffect_21] -> 5 JumpTimingThree -> 6 VaultOver
 -> 8 HorizontalWallrun -> 4 SpeedVault -> 9 Barge -> 10 BalanceWalk
 -> 11 VerticalWallrun -> 35 Swing -> 12 Climb -> 15 Turn180
 -> 17 JumpToGrab -> 34 LedgeWalk -> 18 ZipLine -> 19 SoftLanding
 -> 37 CoilJump -> 23 BackToStart -> 21 SpringBoard -> combat section
```

The probe starts selected tracks through `StartMovementChallenge` and checks
`WalkThrough`. It matches the specific start event, not wildcard 38.
For `vent`, `fence`, `gap`, `vault`, `beam` and `zip` it requires the matching
completion, the **subsequent** next start and the actual active challenge.
For checkpoint/message pairs it checks the event originator and a later
message activation. Checkpoint 106 is triggered on the approach, before the
jump; launch and landing are separate assertions. `wall` exercises a wall
in sector 17, not completion of `JumpToGrab`. `climb` is a pull-up in sector
11, not proof of all of challenge 12. `roll` starts on the upper deck of
that sector, not a dedicated roll challenge. `reaction` starts charged via
`ForceFullReactionTimeEnergy`; it does not test energy acquisition.

## Measured replays

Host build `f4a3028`, Debug, WSL Ubuntu 24.04. Positions are final minus
initial pawn centers in Unreal units, not peaks. `S` denotes the suffix of
`TdTutorialStart_*`; the probe aligns selected lanes to a checkpoint, duct
or spline and checks the starting floor. The beam begins outside the first
checkpoint cylinder so the active track sees the entry. `CP` means a
checkpoint, `M` its Kismet message, and actor numbers are `StaticMeshActor_*`.
States are sampled at frame boundaries, including the initial state.

| Case | S | TdMove suffix or action | MovementState | dX, dY, dZ | Evidence |
|---|---:|---|---|---|---|
| jump | - | Jump | 1>11>2>1 | 0, 0, 0 | peak +242.83 |
| runjump | - | Jump | 1>11>2>1 | 1104.04, 0, 0 | peak +242.83 |
| challenge | 1 | Jump | 1>11>2>1 | 1307.17, 0, 0 | CP106/M68; peak +242.83 |
| crouch | - | Crouch | 1>15>1 | 0, 0, 0 | half-height 90>61>90 |
| slide | - | Slide | 1>16>1 | 675.00, 0, 0 | half-height 90>61>90 |
| vent | 3 | Slide | 1>16>1 | 1214.02, 0, 16.00 | head 5882, duct 484 at 5888.31, standing 5940; 2>3 |
| turn | 10 | 180Turn | 1>24>1 | 0, 0, 0 | yaw 179.10 degrees |
| vault | 8 | VaultOver | 1>11>9>1 | -1301.84, 0, 5.42 | over 186, land on 88, 258.00 past lip; 4>9 |
| fence | 0 | VaultOver | 1>11>9>1 | -1191.33, 0.92, -16.00 | over 1761, land on 172, 40.89 past lip; 6>8 |
| wall | 11 | WallRun | 1>11>5>2>15>1 | -1248.51, 386.08, 0 | 45 contact frames on 157, 551.04 along |
| gap | 7 | WallRun, WallrunJump | 1>11>5>12>1 | -1926.83, 102.48, 48.00 | 26 frames on 128, 355.13 along; 8>4 |
| grab | 22 | IntoGrab, Grab | 1>11>14>3>2>1 | 0, 183.23, 0 | 67 frames hanging from 271, release; CP24/M3 |
| climb | 22 | GrabPullUp | 1>11>14>3>10>1 | 0, 357.93, 345.07 | 48 hang frames, pull-up; CP24/M3 |
| vertical | 22 | WallClimb, GrabPullUp | 1>11>6>14>3>10>1 | 0, 357.93, 345.07 | 7 contact frames, +77.73 on 271; CP24/M3 |
| roll | 22 | SkillRoll | 1>2>91>1 | -0.04, -468.42, -340.00 | 184.38 forward in state 91 |
| spring | 16 | SpringBoard | 1>7>15>1 | 1292.22, 0, 500.00 | plants 3977.13/4053.20, peak +679.21; CP85/M20, CP78/M23 |
| beam | 9 | Balance | 1>15>1>29>1>15>2>1 | -2400.36, 395.81, 0 | one entry, 257 supported frames, 1129.85 along; 10>11 |
| zip | 12 | IntoZipLine, ZipLine, Landing | 1>11>27>28>2>20>1 | 4357.30, 1586.43, -1890.70 | 150 frames, 2089.13 along; 18>19, CP64/M16, CP43/M56 |
| reaction | - | AttemptReactionTime | 1 | 0, 0, 0 | active, GameSpeed 0.25 at frame 100 |

The zip replay releases at frame 195 onto actor 48 (`PM_Plastic_PropLarge`,
soft landing enabled, `fallinglandsoftlanding`). It is not an end-post
test. The PC enum calls 11 `MOVE_Jump`, 3 `MOVE_Grabbing` and 5
`MOVE_WallRunningLeft`. Neither the right wall slot 4 nor the separate
`MOVE_SpeedVaulting` slot 8 is claimed as observed. State 1 is walking,
2 falling and 20 landing. The entire tutorial, all failure/restart UI paths,
off-axis balance recovery and all 94 slots are not covered.

## Reproduce

Use a separately configured host build with the GOG dependencies. `D` is the
data root containing `game`, not `game` itself. Use the matching existing cook
or run `me_cook_collision "$D" "$O/alc"` once with a **new** destination.
No packages, cooks, executables or logs belong in Git.

```bash
set -eu
export LC_ALL=C
D=/mnt/e/PSVita/Mirrors-Edge/MirrorsEdge-Data
B="$D/wt-parkour-build"
O="$D/wt-parkour-out"
cmake --build "$B" -j 6 --target me_parkour_probe amr_unit_tests
(cd "$B" && ./amr_unit_tests)
for pass in a b; do
    for c in audit jump runjump slide crouch reaction turn vent vault fence wall gap \
             grab vertical climb roll spring beam zip challenge; do
        timeout 65 "$B/me_parkour_probe" "$D" "$O/alc" "$c" >"$O/check-$pass-$c.log" 2>&1
    done
    cat "$O"/check-"$pass"-*.log | sha256sum
done
for f in "$O"/check-a-*.log; do cmp "$f" "${f/check-a-/check-b-}"; done
```

Reference: **1149 cases, 0 failed, 0 checks failed**. Both passes had
20 successful processes including the audit, no VM errors, missing natives
or native export errors, and 19 walking finishes with `phys=1 floor=1`.
All 20 log pairs compared byte for byte. SHA-256 of each pass in filename
order: `23aa7a8b284edd8b76f9ea7d17416df511a9549074afc21d746a23e1f95367d4`.
Only the boot I/O timing line is excluded by the probe. The hash is evidence
for this host and asset set, not a cross-platform golden file.
