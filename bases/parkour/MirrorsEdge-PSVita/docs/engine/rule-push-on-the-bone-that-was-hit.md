---
title: A dead policeman is pushed at the bone that was hit
kind: rule
scope: game
status: host-proven
commits: [aa00c4f6]
files: [src/core/me_ragdoll.cpp, src/core/me_ragdoll.h, src/core/animtree.cpp, src/core/animtree.h, src/core/me_sp01.cpp, src/core/natives_engine.cpp, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
The body of a policeman who was shot fell as if every bullet had hit the middle of it. `TdBotPawn.GiveBoneImpulse`
pushes the bone that was hit, and our `AddImpulse` dropped the push.

## Cause
`AddImpulse` looked for a rigid body, and only `MeRagdoll` has some.

## Change
- `AddImpulse` as `0x00D459E0`: a push at a place changes the speed of one body by push / mass and its spin by
  lever x push / inertia. At the place zero it goes to the middle, without spin. The body wakes up.
- The masses of the PC are volumes in cubic metres times the density, to the power .75 (`0x00BDA90C`). Ours came from world
  units, which no joint or contact notices. The push takes the missing factor into account, 1 / (50^3)^.75.
- `SetAllBodiesFixed` (`0x00BD7590`) and `SetNamedBodiesFixed` (`0x00BD8780`) are kept. The PC drops a push on a body that a
  script still holds, and so do we.
- Our bodies start with the tick of the tree that follows the script. A push on a body that is already free waits for that
  tick. If the bodies do not start then, the push is lost.

## Why it is safe
Only `TdBotPawn.GiveBoneImpulse` reaches this in Mirror's Edge. Components without a tree (`KActor`, `KAsset`) still log and
drop. Without a push nothing changes in the solver.

## Proof
`me_sp01_bot_dead_body_is_pushed_at_the_bone_that_was_hit`: with a push of 400, `Spine2` (22.5 kg) gets 17.8 units/s and
`RightLeg` (15.4 kg) 26.0, each alone among the 16 bodies. `Hips` gets nothing, because the scripts let it go later. A push
that comes before `EnableRagdoll` is lost, also when the body is let go in the same tick. The wrong programs in this list
are red: another mass factor, the wrong bone, a push on a held body, a push that stays for later ticks, and names that free nothing.

## Limits and reuse
- No film or recording of a falling body on the PC was compared. The values are COMPUTED from the formula of the program.
- The PC lets the arms, the legs, the neck and `Spine2` go first, and the rest up to .3 s later. Ours fall all together.
- `DeathFrontHard` asks for its push .2 s before the bodies are free. The PC loses it too: that is a mistake in the game.
- The inertia is one number per body, as in the rest of `me_ragdoll.cpp`. The PC has three, so the spin differs.
- A change of speed (`bVelChange`) at a place moves the body and does not spin it. No script asks for that on a body.
