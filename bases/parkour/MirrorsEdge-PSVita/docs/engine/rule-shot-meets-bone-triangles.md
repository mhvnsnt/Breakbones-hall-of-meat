---
title: A shot meets the triangles of a mesh that names PerPolyCollisionBones
kind: rule
scope: engine
status: host-proven
commits: [a941444d, 02d3469c, eb53d350, c717f3cc, 19ff3eea, 87d20a28, 31bf161e]
files: [src/core/skelmesh.cpp, src/core/actor_collision.cpp, src/core/animtree.cpp, src/core/instance.cpp, src/core/linker.cpp, src/core/streaming.cpp, tests/unit/test_me_riot_shield.cpp]
games: [Mirror's Edge]
---
## Problem
The shield of a riot policeman stopped no shot. The shot went through it and hit the man.

## Cause
Four things were missing.

1. A PC skeletal mesh keeps, after its last level, the triangles of the bones that `PerPolyCollisionBones` names, with a tree over
   them. We did not read them. The shield has no physics asset, so nothing else could stop a shot.
2. What hangs on the mesh of a pawn belongs to the pawn (`USkeletalMeshComponent::AttachComponent`, 0x00d24e40). Our trace only
   asked the body.
3. A component below a class default object is saved with the name of its template. We skipped it, and
   `TdBotPawn.TakeDamage` asks `TemplateName == 'RiotShield'` to take the damage away.
4. The shield has no animation tree, and `bone_matrices` gave no bones for such a mesh.

## Change
- `read_bone_triangles` reads the trees, triangles and corners (nodes of 32 bytes, triangles of 8, corners of 12).
- `BoneTriangles::line_check` is the test of the PC (0x00d51540, 0x00d528d0, 0x00d50c70): the nearer node first, .001 at a side.
- `bone_triangle_line_check` is the part of `USkeletalMeshComponent::LineCheck` (0x00d53060) for such a mesh, with its step back.
- The trace also asks the attached meshes that name such bones. The hit gives the pawn as actor, the shield as component.
- `take_template_name` keeps the name of the template. The record stands before the net index: owner class, name, net index.
- `bone_matrices(..., still)` gives the reference pose of a mesh without an animation tree. Only this test asks for it.

## Why it is safe
Only a mesh that names such bones takes this way. The riot shield is the only one of the campaign. The triangles are read when
its mesh is loaded, not in a shot. **It moves the game, as on the PC: a riot policeman is safe from the front.**

## Proof
- MEASURED, function bench `shield_shot` (0x00d53060 with the real triangles of the package): 4000 shots, the same time, place,
  normal, bone and material, bit for bit. 127 of 240 branches: the rest is the cloth and the physics asset. Both sides get the
  same first root, and the inverse of the matrix is computed in double and rounded once. The PC asks D3DX for it.
- MEASURED, unit case `me_riot_shield_stops_a_shot_from_the_front`: a policeman holds the real shield, and 54 of 56 shots, from
  both sides, meet it first. The other two meet his body. A shot that asks for no triangles finds no shield.
- MEASURED, 267 neighbour cases of the player that ran (shots, meshes, weapons, streams): 246 pass, the same 21 fail without this change.
- MEASURED, same case: a shot of a person at the shield and one at the body go to `TakeDamage` with 20 of damage. His health loses 0
  and 20.

## Limits and reuse
- Host only. Not played on the console.
- An attached mesh is asked only when it names such bones.
- With `bEnableLineCheckWithBounds` the PC first tests the bounds (0x00d50570). We do not. Of the packages of the campaign only
  Engine.upk, which declares it, has the name.
- The other callers of `bone_matrices` still get no bones for a mesh without an animation tree.
- Two branches of the PC function are not read: the one for a cloth and the one for a physics asset together with such bones.
- For another UE3 game: the format is that of `FPerPolyBoneCollisionData`. Check the package version.
