---
title: The city behind the menu shows the chosen chapter in red, and its water has light and waves
kind: rule
scope: engine
status: host-proven
commits: [cb2ae73e, d15310f4, 593e1566, 5a108e57, af27909e, 99ffaf31]
files: [tools/me_material_states.h, tools/me_diffuse_material.h, tools/me_waves_material.h, tools/me_sp01_cook.cpp, src/core/me_waves.h, src/vita/me_title_city.cpp, src/vita/render.cpp, shaders/tex_waves_f.cg, tests/unit/test_me_waves.cpp, tests/unit/test_me_mirror.cpp, tools/me_mirror_view.cpp, src/vita/render_mirror.cpp, src/vita/mirror_upload.h, src/vita/second_view.h, src/vita/render.h]
games: [Mirror's Edge]
---
## Problem
In the city behind the menu the building of the chosen chapter stayed white, the water was black and nothing moved on it.

## Cause
- The map gives the material and the value of a building to one shared action through variables. The cook only followed a material
  that the action names itself, so it baked no red look.
- The water shows a picture that the PC draws from below while the game runs. The original menu cook replaced that picture with the sky even when mirrors were enabled. The mask reads a different UV channel from the baked surface.
- The waves are two copies of one picture that slide and are multiplied. No shader of ours did that.

## Change
- The cook follows the material and the value through the variables, also from outside the sequence. The title picks the look of each
  material as a level does ([looks](rule-material-looks.md)).
- In a map behind a menu, one colour stands for the picture from below: the mean light of the sky of that map. The water fades into it
  as its graph says.
- The cook also saves the surface without the sky and the mask for a [live mirror](rule-mirrors-of-a-level.md).
  The mask and the surface share vertices. When their UV channels differ, the cook samples the mask on the
  surface chart, using the original UV streams at each point. A chart that cannot represent the mask is refused.
- `waves::match` reads the graph of a material. If its opacity is the product of two reads of one picture, each with its own tiles and speed, the
  cook stores the picture once and writes the numbers behind the name, `<path>@pan:<first>;<second>`. The shader
  `tex_waves_f` reads the picture twice.

## Why it is safe
- `match` tries the formula against the whole graph on 64 random places and times, and refuses what differs. Then the material
  cooks as before.
- The colour of the sky is only used with `--backdrop`. The materials of the chapters do not change.
- The place of a copy stays under one picture, so it keeps its precision after hours.

## Proof
- Fixed scenes allocate the mirror during upload after the draw list is populated. Streaming allocates
  it when the level display opens. The host and Vita sum the same draw counts.
  `me_mirror_upload_counts_the_draws_before_allocating` checks the empty, fixed and oversized cases.
- `me_waves_match_and_survive_the_name`, `me_waves_refuse_another_graph`, `me_waves_keep_their_place_after_hours`.
- `me_mirror_factor_uses_the_surface_chart` and `me_mirror_small_scene_holds_the_whole_reflected_view`.
- On g21, `--backdrop TdMainMenu --light 512 --max-diffuse 256` gave 45 draws and 107 materials. The new
  cook kept those draws and materials and added two looks. The texture arena grew by 87,392 bytes to 13,296,000.
- At the cooked camera and ten and twenty degrees down, `me_mirror_view` produced the same 640 by 360
  linear RGB bytes with mirrors off as g21. At both 272 and 368 lines the reflected view requested between
  250,434 and 250,917 indices, more than the previous 196,608. The full scene allows 279,456.
  All six samples rendered finite values with 37 reflected draws and 84,342 to 84,503 triangles. The picture
  changed 44 to 78 pixels relative to the sky. Removing the static geometry of the reflected view alone
  changed 604 to 727 pixels.
- MEASURED on the host, a walk through the chapters of the title with a save (26510c15): the parameter `Selected` is 1 for
  `MI_SP00_01` alone when the page opens, and for `MI_SP01a_01` alone after one step to the right. The picture was not looked at.

## Gain
The two images occupy texture space even with mirrors off. With `mirror.flag`, the menu also needs a second view and an extra 165,696 bytes of 16-bit indices before alignment. The waves are one more read of a texture on the water. Nothing was measured on the console.

## Limits and reuse
- The default still shows the sky. The reflected city needs a console timing and comparison with PC frames.
- The menus need a new cook of `menus/city`. An older one keeps the old city.
