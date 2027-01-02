---
title: The particle curves come from the tables of the package, and PhysX particles live in the world
kind: rule
scope: engine
status: host-proven
commits: [39b87c06, dedee428]
files: [src/core/particle_program.cpp, src/core/particle_program.h, src/core/particle_visual.cpp, tests/unit/test_particle_tape.cpp]
games: [Mirror's Edge]
---
## Problem
The pictures of the particles did not have the numbers of the PC. In a replay of 16,000 module calls recorded on the PC, 12 kinds
of module gave other colours, sizes, speeds, images or places. The emitters made for PhysX had no modules at all.

## Cause
- Ours computed each curve at the exact time. The PC reads a table of up to 100 entries and draws a line between two of them.
- Ours read random values as one draw where the PC makes one draw for each axis.
- Some curves have `IMT_UseBrokenTangentEval`: their tangents are not multiplied by the distance between the keys.
- Ours knew `TypeDataMesh` only. `TypeDataPhysX` and `TypeDataMeshPhysX` were left out.

## Change
- `bake` makes the table of a distribution object in the way of the PC (0x01169b70, 0x01169f70): two entries for a straight
  line or a range under 0.05 s, else 20 for each second, up to 100. It also gives the operation, which the package leaves out.
- The values and the times are those of the package when it has them. The PC makes a table again only for an object that is
  dirty (0x01169eb0), and a cooked object never is. Thirteen fields of the effect packages hold a table that is older
  than their object, the smoke grenade and the shotgun on concrete among them.
- The two PhysX kinds are drawn like plain sprites and plain meshes. Their particles are in the world, also when
  `bUseLocalSpace` is set. They do not move like plain ones: [a fluid moves them](rule-particle-fluid-moves-smoke.md), also
  with PhysX off.

## Why it is safe
Only the picture side reads this, and only for packages of Mirror's Edge. The game side keeps its own reader and its own
random numbers: births, ends and sounds do not change. No program of Mirror's Edge draws particles yet.

## Proof
- `particle_tape_modules_match_pc`: nine recordings of the PC (roofs, solar panels, plaza, trash, fan, mall, PhysX off and on). All
  values are within 1e-5 of the PC, most have the same bits. It was red on 15 checks with the old reader.
- `particle_tables_equal_those_of_the_package`: 46,000 fields of 19 effect packages. What we read is the table of the package.
  What we make from the object is the same within 2e-5, except the 13 older ones. It was red on 309 without the tangent rule.

Both need `ME_PARTICLE_PACKAGES`, `ME_PARTICLE_EFFECTS` and `ME_PARTICLE_TAPES`, a list of tapes with `:` between them.

## Limits and reuse
- Not replayed: Orbit, LocationEmitter, and the eight calls whose parameter comes from a script. MeshMaterial has no numbers to compare.
- The world rule of the PhysX kinds is read from the recordings (one smoke, two kinds of trash and one window), not from the exe.
- Corrected on 25 December: this sheet said that the PhysX kinds run as plain sprites with PhysX off and that nothing pushes
  them. That was wrong. The fluid exists in software with PhysX off (0x00e87b00, 0x00e86c53, READ by the reader).
- The tape gives the number of a component again when the pool uses it for another template. A reader of these tapes must take the template from
  the path of the module.
