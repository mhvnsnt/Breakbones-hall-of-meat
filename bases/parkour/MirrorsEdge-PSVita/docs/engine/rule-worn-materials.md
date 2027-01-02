---
title: Cook every material that Kismet puts on a mesh, and follow the colours that a scene moves
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [af8acf9a, 4130d983, c3bb64ab]
files: [src/core/me_material_params.h, src/core/natives_engine.cpp, src/core/world.cpp, src/vita/me_scene_material.h, src/vita/scene_worn.h, src/vita/scene_materials.h, src/vita/scene_app.cpp, src/vita/render.cpp, tools/me_worn_materials.h, tools/me_material_states.h, tools/me_diffuse_material.h, tools/me_sp01_cook.cpp]
games: [Mirror's Edge]
---
## Problem
Things that Kismet gives another material kept the old one. READ in the maps: the screens of seven lifts stay on
the news and never show the advertisement, one pair of lift buttons, one pane that must show its cracks, one
door and one rotor. Two materials whose colour a scene moves kept their first colour: the box scanner of the
factory (red or green, blinking) and the lamp of the lift to the last roof (blue to orange in 35 seconds).

## Cause
The cook makes one picture of each surface. `SetMaterial` stored the new material in the component and nothing read
it. `SetVectorParameterValue` stored the colour in the instance and nothing read it.

## Change
- **Another material.** The cook lists the `SeqAct_SetMaterial` of the loaded maps. A mesh section that one of them
  names gets a draw of its own for each material that it can wear, at the same place. The name of the material
  of the draw says which: `<path>@<level>|<component>|<section>|<asked>`. The game keeps what each section wears, and
  the renderer leaves the other draws out.
- **A moving colour, exact.** When the whole colour of a surface is a multiple of the colour that moves, the cook
  makes the picture for the colour one. The base tint of the material carries the colour, and the game writes it.
  The cook tests this with three colours and drops the way when the picture is not a multiple.
- **A moving colour, in steps.** A surface that also has a picture of its own gets a look for each step of a quarter of
  the ramp, by the way of [rule-material-looks.md](rule-material-looks.md).

## Why it is safe
A surface that no such op or track names cooks to the same bytes. An older cook has no such names and draws as
before. A draw has its own vertices, so the materials may repeat, blend and glow in different ways. A material that
the cook did not know leaves the first one on. When a level leaves, the game forgets what its meshes wore, as the
PC does.

### Cost
COMPUTED: one test of a byte for each visible draw, and at most one more draw record in a level for each surface.
Two draws of one surface never show together. MEASURED in the cook of Flight (zones E0 and E3): one draw more in each
zone and 12 pictures, 66,816 bytes, for the advertisement of the lift, which moves. Chapter 9 (E4): the lamp of the
lift is a tint, so no picture is added.

## Proof
- `me_worn_materials_follow_kismet`: the first material before the first frame, a change, no material, an unknown one, the
  level that leaves, and a parameter of the worn material.
- `me_material_states_tint_with_the_colour_of_a_scene`: the tint, and no work while the colour stays.
- With the maps: `material_changes_of_kismet_reach_the_picture` (chapter 1: the screen of the lift wears the advertisement),
  `me_material_states_retail_moving_colours` (8 colours of the box scanner, 5 of the lamp of the lift) and
  `me_flight_lift_buttons_light_up`.
- `me_scene_campaign_flight_shared_textures_and_live_bindings`: in zone E2, 96 meshes are hidden with all their draws, and one draw more
  is hidden over a draw that shows, the advertisement on the lift `InterpActor_1` of `Escape_Intro-Off_Spt`. The case reads in the
  Kismet of the maps that a `SeqAct_SetMaterial` puts that material on that section. MEASURED: green on
  the new cook of Flight, and red on a cook of 22 December, where that draw is missing.
- The cook of Flight E0 and E3, chapter 6 E3 and chapter 9 E4 ends without an error.
- Pictures of `me_path_view` in the lift of Flight (`--wear ElevatorAd`): the news before, the advertisement after. The PC picture at that
  camera is from before the change, so the advertisement has no PC picture beside it.
- Wrong programs: the change of `SetMaterial` cut off, all draws of a section shown together, and a tint of twice the colour. Each turns its case
  red.

## Limits and reuse
Needs a new cook. Only the static meshes of `DynamicSMActor`: a person of the crowd is dressed in another place. A target
that is not linked to the op by hand in the map (a variable that is filled in the game) is not found. The blink of
the scanner has steps of a quarter instead of a ramp.

Seen in the same pictures and not repaired here: the text of the news on that screen is white, and green on the PC.
