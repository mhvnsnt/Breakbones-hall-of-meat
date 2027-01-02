---
title: A trace names the material of the thing that it met
kind: rule
scope: engine
status: host-proven
commits: [99f177d9, 97bf003d]
files: [src/core/natives_engine.cpp, src/core/natives_engine.h, src/core/me_parkour.cpp, src/core/mesh.cpp, src/core/mesh.h, src/vita/me_main.cpp, tests/unit/test_me_sp01_vita.cpp, tools/pc_function_bench/cases_td.py]
games: [Mirror's Edge]
---
## Problem
`Actor.Trace` gave a physical material only when the component had one of its own. Faith died on the tent of the chase that should
catch her, no floor could make her slide, and a pane of the office did not start the clip of the kick through glass.

## Cause
The check of a component leaves in the contact the body for a hull (0x00dbb10a), or the material of the element for a line on a
triangle (0x00db015a) and on the BSP (0x00f0c67e). `DetermineCorrectPhysicalMaterial` (0x00ef6ff0) then takes, in this order, the
override of the component, the physical material of the contact, the one of its material, and for a `StaticMeshActor` alone the
first element that has one (0x00ef6510). We had the first step only.

## Change
- `me_hit_materials` fills the contact from [the lists of the cook](format-collision-materials.md), and
  `me_trace_physical_material` is the PC function.
- The landing (0x011f9fc0), the look ahead of a long fall (0x011f9970) and the slide flag (0x00f00a10) read the same contact.
- Off switch: `ME_NO_HIT_MATERIALS=1` on the host, `no_hit_materials.flag` on the console.

## Why it is safe
A material changes no contact. It changes the game in three places of the scripts only: the soft landing, the slide and the clip
of the kick through glass. Everywhere else it chooses a sound, an effect or a mark. Alice keeps her own function.

## Proof
- Function bench, case `trace_material`: 4,000 inputs, 23 of 28 branches of the PC function, all the same. The function with every
  actor taken for a `StaticMeshActor` is red on 202.
- `me_soft_landing_on_the_tent_of_the_chase`: dropped 2,487 units above the tent by the checkpoint `Chase_SoftLanding` she goes
  through the moves 2, 78, 20 and 1 and keeps 100 of health. With the switch she dies.
- `me_air_barge_knows_the_glass_of_the_office`: the pane at (7488, 4224, 12528) is `PM_Glass`. With the switch it is nothing.
- `me_slide_wants_the_material_and_the_slope`: a slope with the material starts move 38. The same slope without it does not, and
  a flat roof with it does not. The skylight of Escape_Intro gets the material from the test, see below.

## Limits and reuse
- Where the owner can meet it in chapters 0 and 1: soft landings on tents, dumpsters, trash bins and packages of building
  material (`PM_Plastic_PropLarge`), and the panes of the office. Six materials start a slide. No floor of chapters 0 and 1 that
  she can stand on wears one. The first are the chutes of the storm drain in chapter 2.
- Panes that are an `InterpActor` give no material by the fourth step, as on the PC.
- The effects and marks of a shot are still those of the package effect that the script names.
