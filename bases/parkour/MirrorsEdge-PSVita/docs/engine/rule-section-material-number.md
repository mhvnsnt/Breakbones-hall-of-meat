---
title: The number of a section, not its stored material, says what the PC draws it with
kind: rule
scope: engine
status: host-proven
commits: [644c18816]
files: [src/core/mesh.cpp, src/core/mesh.h, src/core/collision.cpp, src/core/natives_engine.cpp, tests/unit/test_mesh.cpp, tests/unit/test_me_loose_bodies.cpp]
games: [Mirror's Edge]
---
## Problem
The lower walls of a large shed of chapter 1 had a dark grey band with a sharp edge. The PC picture has white walls there. Trees had
the picture of the bark on the leaves and that of the leaves on the bark.

## Cause
Each section of a static mesh stores a material and a number. Our reader drew the section with its stored material.
The PC program does not (READ):
- 0x00db6602, where a component prepares its sections for drawing, asks for the material of the **number**.
- 0x00be5640, which answers: a material that the component sets at this number wins. Otherwise the number is a place in the list of
  the sections; the number of the section found there is taken, and the first section that has it gives the material.

The two agree as long as the sections stand in the order of their numbers. When they do not, the materials change places.

An earlier explanation, that a missing cube reflection made the band, was wrong. With the reflection the band became darker.

## Change
`me_section_materials`, called by the reader of the PC mesh for the whole list. `RenderSection::source_index` stays the number.

For script calls to `GetMaterial`, a non-null component override wins. A missing or cleared override uses the same
section lookup for a static mesh. A skeletal mesh indexes its material array directly (0x00d19710).

## Why it is safe
A mesh whose sections stand in the order of their numbers keeps its materials. The other readers of the number agree:
- A material set on the component, in the package or later by `SetMaterial`, is kept by number. The cook reads
  `Materials[source_index]` and `mutable-draws` carries the same number, so an override lands on the section that the PC gives it to.
- The material of a contact (0x00be3ec0) goes through the same PC function. The lists of the collision are in the order of the
  sections and are read at the number of the triangle, which is the same answer. Unchanged.
- The light map belongs to the component and its level of detail, not to a section.

## Proof
- `me_mesh_material_uses_the_asset_without_an_override` checks two static slots and a skeletal slot after package release.
  It sets and clears an override and checks that a repeated lookup does no disk reads.
- `mesh_pc_section_materials_are_looked_up_twice`: red without the rule (3 checks), green with it.
- MEASURED, 670 retail packages of chapters 0 to 9 and the menu, every mesh read: 17 of 2380 meshes change. `S_RooftopStructure_04`
  to `_07`, `S_TreeA_01`, `S_DeskOffice_01`, `S_SignAd_03a`, `_03d`, `_03e`, `_03f`, `S_R_04_02_F`, `S_R_04_03_F`, `S_R_05_02_F`,
  `S_R_05_02_S`, `S_R_05_03_F`, `SP01_Ground_ST01_PLZ_01`, `SP01_Ground_ST01_PLZBac_01`. Each chapter has at least one.
- The shed at the camera of the PC picture, PC / before / after: the band is gone and the vent plates have their metal. The picture
  is of the host. Not played, not seen on the console. The trees were not compared with a PC picture.

## Limits and reuse
Drawing uses the cooked result. The number of draws can change where two sections now share a material. The scenes must be cooked again.
The first script lookup without an override reads the mesh header and caches package-local references. After package release,
this requires the original file with matching version and size. First-use cost on the console has not been measured.
