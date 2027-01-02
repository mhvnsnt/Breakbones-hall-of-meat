---
title: The cooked collision names the materials of its meshes and of the BSP
kind: format
scope: engine
status: host-proven
commits: [96d962d4]
files: [src/core/collision_instanced.h, src/core/collision_instanced.cpp, src/core/collision_solids.cpp, src/core/collision.cpp, src/core/collision.h, src/core/level_collision.cpp, src/core/async_level_loader.cpp, src/core/mesh.cpp, src/core/mesh.h, tests/unit/test_level_collision.cpp]
games: [Mirror's Edge]
---
## Problem
A contact did not know what the thing it met is made of. A shot at a wall and a landing on a tent need that.

## Cause
On the PC a triangle of a mesh carries the number of its element, and the mesh and its body are in memory. The console throws the
package away after the load. The cook kept the shape and lost the element.

## Change
ALC3 version 6, algorithm `level-collision-6`. It is version 5 plus the following. [Version 7](perf-shared-collision-meshes.md) has the same arrays in another order.
- `Triangle::section`, the element of a kDOP triangle, in a byte that was free.
- `Instance::materials`, a place in the lists. The field held a second copy of `first_id` before.
- `BspNode::material`, a place in the list of the BSP, where the number of the surface was.
- After the solids, lists of 32 bit words: `MeshMaterials` with the export of the mesh, of its body, the count of its elements,
  then one reference for each. References are those of the package that owns the mesh. Equal lists stand once.
- Two bits of `Group::blocks`, `RayFaces` 32 and `BoxFaces` 64, for
  [a mesh without simple collision](rule-mesh-without-simple-collision.md).

`CollisionHit` gets `materials` and `section`, only when the query asks with `material`, and `bsp_material` for the BSP.

## Why it is safe
- A file of version 3 or 5 stops the load with a line that says which version it has and which one is needed.
- The contacts are the same with and without the lists. They are read after the contact is chosen.
- The live component is asked first, so a material that a script sets still wins.

## Proof
- `alc3_contact_names_its_material`, `alc3_cook_of_another_version_stops_with_a_clear_line`.
- `me_materials_of_named_things_as_in_the_package` compares lines at things of the Edge, the Office, the Avenue and the Plaza
  with what their packages name.
- MEASURED with the sweep bench, which runs the PC program beside ours. Five runs of lines that ask for the material named no
  wrong element and no wrong body.

## Gain
MEASURED bytes of the files, version 5 and 6:

| Chapter | Version 5 | Version 6 |
|---|---|---|
| Tutorial | 12,448,520 | 12,456,340 |
| Edge, 27 files | 24,319,032 | 24,335,480 |
| Flight, 161 files | 117,067,472 | 117,160,240 |

## Limits and reuse
- A NEW COOK OF THE COLLISION OF EVERY LEVEL IS NEEDED.
- A box that meets a triangle names its element since [the function of the PC](rule-box-meets-a-triangle.md).
- Terrain has no material yet.
