---
title: A component that a script attaches to a bone follows that bone, with its own offset, angle and scale
kind: rule
scope: engine
status: proposed
commits: [ff1ea1b39]
files: [src/core/natives_engine.cpp, src/core/particle_life.cpp, src/core/particle_visual.cpp, src/core/animtree.cpp]
games: [Alice, Mirror's Edge]
---
## Problem
The dust of a slide and the burst of a blow start at the middle of the body, not at the foot or the head.

## Cause
`SkeletalMeshComponent.AttachComponent` read the bone, the offset, the angle and the scale, and dropped them. It did not enter the
component in the list `Attachments` of the mesh either. `AttachComponentToSocket` did both.

## Change
As on the PC (0x00d25080, 0x00d24e40):
- The list of the mesh gets the component, the bone, `RelativeLocation`, `RelativeRotation` and `RelativeScale`. A value that the
  script leaves out is 0 for the first two and 1 for the scale.
- A particle effect stands at offset, then bone, then mesh. Its own `Translation`, `Rotation` and `Scale` come before that.
- When the skeleton has no bone of this name, or the name is None, the component stays in the list and is not shown.

## Why it is safe
In the scripts of Mirror's Edge only `StartSlideEffect`, `UpdateSlideEffect` and `PlayMeleeImpact` call it, all with a particle
effect. A socket keeps its own way: its offset is empty and the numbers are the same as before.

## Proof
- `me_slide_pose_sp01_particle_reset_on_material_change`: in a real slide, the effect is in the list of the body with the bone that
  the script named, and its place, axis and scale are those of the bone, without an offset and with one.
- `particle_visual_scaled_socket_attachment`: the scale of an attachment stretches the offset and the effect.
- `w1_detach_from_any_detaches_from_owner_and_skel`: needs the packages of Alice.

## Limits and reuse
Only the picture side of a particle effect moves with the bone. Another kind of component attached this way (a sound, a mesh)
gets its entry in the list and no place from it. No script of Mirror's Edge does that.
