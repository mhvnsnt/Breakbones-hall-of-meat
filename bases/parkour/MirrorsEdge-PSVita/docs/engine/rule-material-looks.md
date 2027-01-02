---
title: Bake each look that a material can take in the game
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [3b9ecbc4, c86d6ae6]
files: [src/core/me_material_params.h, src/core/natives_engine.cpp, src/vita/me_scene_material.h, src/vita/render.cpp, tools/me_material_states.h, tools/me_diffuse_material.h, tools/me_sp01_cook.cpp]
games: [Mirror's Edge]
---
## Problem
Flight, the first lift. The button that calls the lift was a very dark red. Neither button lit up when
the player pressed it.

## Cause
The cook evaluates the graph of a material once and stores one image. Two inputs of the graph change
in the game:
- `LOI_Strength`, the paint of Runner Vision. The button glows in
  `lerp(DiffuseColor, LOI_Color, LOI_Strength)`. The image had the green of `DiffuseColor`, and the
  renderer multiplied it by the red of `LOI_Color`. Green times red is about 20.
- `LightSingle` and `LightUp`, that `SeqAct_SetMatInstScalarParam` sets when the button is pressed. The
  runtime wrote the value in the instance and nothing read it.

## Change
The cook bakes the other looks of such a material next to the authored one: one for each value that the
Kismet of the loaded maps can set, and one with the paint when the surface glows. They are materials
that no draw uses, named `<path>@<slot>:LOI,<parameter>=<value>/<authored>`. The runtime keeps the
scalars that Kismet and script set (`MeMaterialParams`). Each frame `MeMaterialStates` picks the
nearest look, and the renderer draws with it.

## Why it is safe
All looks of a surface share the light map and the vertices, so they are baked with one emission (the
largest one), at the light that the lamps of the level give a moving surface, and must repeat in the same
way. A look that does not fit is dropped with a diagnostic, and the material stays as it was. A plain surface keeps the paint as a tint. A material without such an
input cooks to the same bytes. Older cooks have no such names and draw as before.

## Proof
PC tape `sp01b_lift_buttons`, first lift, one picture every 0.3 s. Colour on screen of the glowing part;
ours is the cooked image with the cooked light, through the tone mapping and the colour curves of the PC.

| | PC | Ours | Before |
|---|---:|---:|---:|
| Call button (red), before the press and up to 95 ticks after it | 255 | 255 | about 20 |
| The same after the light goes out (`LightSingle` 0) | 230 | 212 | about 20 |
| Tick after the press when it goes out | 95 | 95 | never |
| Arrow inside (green channel), before the press | 240-243 | 249 | 252 |
| The same after it lights up (`LightUp` 1) | 255 | 255 | 252 |
| Tick after the press when it lights up | 34 | 33 | never |

The call button is lit before the press, so the press itself changes nothing. The arrow is blue on the PC
and never turns red.
- `me_material_states_retail_lift_buttons`: glow of the retail graphs for each look.
- `me_material_states_follow_the_parameters_and_the_paint`, `me_flight_lift_buttons_light_up` (the ticks).
- `me_material_graph_glow_is_added_to_the_light`: two looks and metal, exact at the light of the place.

The op `shot` of the recorder holds the pawn: the press never ends and Kismet never runs. Use `snap`.

**Streamed chapter providers**

In SP05, E7 contains the sequence that writes LightSingle and E8 still has the art package.
Previously the second restore omitted the two button looks and the stream pack rejected the shared level.
The chapter survey collects scalar writes by full path while each valid world is loaded. Each cook binds
those values to its own exports. No pointer outlives its linker. The host case
me_material_states_forced_export_after_sequence_unload checks both values with a second linker.

## Limits and reuse
Needs a new cook. A material or a value that comes to the action through a variable is followed too ([the city behind the menu](rule-water-behind-the-menu.md)). The paint of a glowing surface changes in one step at half strength instead of a
fade. A material with more than eight looks keeps the authored one. Vector parameters are not covered.
An image is exact at one light only, so a surface whose lamps differ from side to side is off on the
darker side. The red channel of the arrow is lower than on the PC (77 against 155): the reflection of the
glass is not baked.
