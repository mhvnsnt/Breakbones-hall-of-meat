---
title: The first person view leans when she turns
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [d66dbd41]
files: [src/core/animtree.cpp, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
The view stayed level in every turn. On the PC it leans into the turn, about 3 degrees at half a turn per second in a run.

## Cause
`CameraRoll`, a `UTdSkelControlLazySpring` of `AT_C1P`, is the first control of the bone `EyeJoint`, before the two
[noise controls](rule-camera-shake-action.md). Nothing ticked it.

## Change
`tick_spring` in `animtree.cpp` is the tick at GOG 01223210:

- `LazyRotation` follows the yaw of the controller. One tick closes `dt / InterpolateTime` of the way, at least one unit
  and at most all of it. With `bIgnoreSlomo` the time is `WorldInfo.SavedDeltaSeconds`, so slow motion does not slow it.
- What is left, times the horizontal speed over `MaxVelocity` (never under `MinVelocity`, never over 1), times
  `SpringMultiplier`, cut to an integer and to `MinAngle`..`MaxAngle`, goes to one axis of `BoneRotation`. A heavy weapon
  multiplies it by `HeavyWeaponModifier`.
- With a strength of 0 the spring starts again from the yaw of the controller and asks for full strength over .1 s.

The bone then turns as for the noise. The template gives .2 s, -0.15, 100 and 400 units per second, 8192 units.

The tick is that of the whole class: any bone, any axis as source and as target, every parameter read from the object.
Its other branches:

- `bOnlyPositiveInput` takes the size of what is left. Without `bScaleByVelocity` the speed does not count.
- A spring that does not scale by the speed rests while the `AimMode` of the current move is 3. `ATdPawn::GetAimMode`
  (012BA920) gives 3 in no other case. The strength then falls to 0 over .1 s, and the angle stays.
- A policeman's spring also rests unless his `myAnimationController` has `bUseLazySpring` and he does not have
  `bDisableSkelControlSpring` (0120CFB0).

`turn_controls` holds the controls that run, each with its bone. `bind_turn_controls` takes `EyeJoint` of the first
person mesh alone. For another bone, let its list through there: ticks, strength and the turn of the bone follow.

## Why it is safe
It turns one bone of the first person mesh. `TdPlayerPawn.CalcCamera` gives the yaw of the bone to the roll of the
view alone. The direction of the view stays within one unit in the test, so a shot goes where it went. Grabs read the
pawn, not the camera.

## Proof
`me_camera_leans_in_a_turn_as_the_pc` compares 48 ticks with the numbers of the machine code of the PC run on made-up
objects: a run, standing, and slow motion, across the wrap of the angle. Before the change nothing
ticked the control, so the bone never turned.

`me_lazy_spring_follows_its_own_parameters_as_the_pc` does the same for 40 ticks with the parameters of the arm springs:
each axis as source and as target, one sign only, a heavy weapon, limits, a speed that does not count, and off and on
again with aim mode 3. The switch of the policemen is read from the code of the PC and has no test: nothing binds their
springs.

Flight from Start to Plaza on seeds 1 to 5, 82,919 ticks against the build before it: position, speed, turn, pitch and
yaw of the view, stance and buttons are the same numbers on every tick. Only the roll of the view changes, and no shot
or grab reads it.

## Limits and reuse
- The springs and the noise of the arms, the weapon and the policemen are the same classes on other bones, and are not
  bound yet.
- Only controls that turn a bone in its own space (`BoneRotationSpace` 4) are taken.
