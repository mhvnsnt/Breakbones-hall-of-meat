---
title: The force fields of a level push the loose bodies in them
kind: rule
scope: engine
status: proposed
commits: [b9c14a10, b3bc3f07]
files: [src/core/me_force_field.h, src/core/me_force_field.cpp, src/core/me_rigid_body.cpp, src/core/me_rigid_body.h, src/core/natives_engine.cpp, src/core/world.cpp, src/core/world.h, src/core/me_world.h, src/core/me_native_gaps.cpp]
games: [Mirror's Edge]
---
## Problem
`RB_CylindricalForceActor` (a funnel of wind) and `RB_RadialForceActor` (a round push or a blast) did nothing. A loose door that hits the floor made
no sound and no dust, although the rules for both were there.

## Cause
The two classes work in native `TickSpecial` functions (0x00ea8250, 0x00ea7360), which were missing. The sound and the dust come from parts that the
script of a prop makes after it asks `GetKActorPhysMaterial`, and that native answered nothing.

## Change
1. **The push of a field at a point** (0x00ea79e0, 0x00ea6dd0): `MeCylinderField`, `MeRoundField`.
2. **The fields of a tick**: `MeForceFields::tick` lists those with `bForceActive`. A round field of the kind `RFT_Impulse` goes off after one tick.
3. **Whom they push** (0x00d45220): each body in the box of a field with `bForceApplyToRigidBodies`, when its channel is in `CollideWithChannels`, not
   with `bIgnoreForceField`, and for a round field not with `bIgnoreRadialForce`. The push acts on the centre of mass and wakes the body. A prop of the
   level that a field reaches gets its body then.
   **Units**: the place goes in in world units, the speed in metres a second, and the answer is a force in newtons (0x00f8c9a0 and 0x00f8c4f0 copy the
   numbers as they are). A lift of 15 on a box of mass 3 is 5 m/s2. The first version here took world units for both: 50 times too fast and too weak.
   A round field also turns each body with `SpinTorque` about the z axis of the world (0x00ea7190).
4. **A field that was shut down.** With PhysX off the script shuts the actors of the group `PhysXOnly` down when their level begins. That sets `bStasis`
   and leaves `bForceActive`. The PC then skips the tick after 5 seconds without being seen (0x00b51860), so the field pushes for the first 5 seconds
   of the world. `World::rests_in_stasis` asks the same.
5. **The material of a prop** (0x00af8fe0): the override of the part, else that of the mesh. `me_prop_material`.

Switch: off by default. `ME_LOOSE_NEW=1`, on the console `loose_new.flag`, as for [the loose props](rule-loose-props-of-a-level.md).

## Why it is safe
- With PhysX off, the only props near a live field are those of the storm drain pile, which has no bodies here. So only a thrown or dropped thing can
  feel a field.
- A level without fields walks an empty list.

## Proof
MEASURED on the host on 25 December 2026, all of them pass, and the Vita compiler takes the changed files. With the old units put back,
`me_force_field_pushes_a_loose_body` fails twice (-0.522 instead of 0.009 m/s after a tick in the lift, 2.999 instead of 2.458 m/s in the pull). The two
bench cases were not run again: the push at a point did not change.

| Case | What it holds |
|---|---|
| bench `field_cylinder`, `field_round` | the push at a point against the PC program |
| `me_force_field_pushes_a_loose_body` | a body in a funnel gets lift and gravity in SI units, not when the field is off, for other channels or with a flag of the part; the speed that `EscapeVelocity` asks; `SpinTorque` |
| `me_force_field_of_the_impulse_kind_lives_one_tick` | the blast of the boss room is there for one tick |
| `me_loose_prop_with_a_material_gets_its_sound_and_dust` | the office door has both parts |
| `me_actors_that_need_physx_are_shut_down` | who is shut down and who stays, and that a shut-down field stops after 5 seconds |

## Gain
None measured. In the retail levels little is seen: the sound and the dust of one door, and a grenade or a weapon that lies in a funnel.

## Limits and reuse
- Her hair is not pushed. A dead figure is, see [the fallen figure](rule-a-fallen-figure-is-pushed-in-each-part.md). Every placed cloth is off on the PC too.
- A field leaves the list with its actor. A linear round field without a radius gives 0 in its middle, where the PC divides 0 by 0.
- Particles take the push too, see [the fluid](rule-particle-fluid-moves-smoke.md).
- Exclude volumes are not read. No package has one.
- The default material of the engine is left out. It is in no package.
- `World::tick` itself does not apply stasis, see [the list of differences](../KNOWN_DIVERGENCES.md).
