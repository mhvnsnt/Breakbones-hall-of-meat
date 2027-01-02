---
title: Keep a pattern that repeats apart from what is spread once over the surface
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [d0df2538, de95c922, c97369c9]
files: [tools/me_spread_layer.h, tools/me_ad_material.h, tools/routes/flight.billboards.tsv, tools/me_lightmaps.h, tools/me_diffuse_material.h, tests/unit/test_me_material_graph.cpp, tools/me_sp01_cook.cpp, tools/me_texture_need.cpp, tools/me_pattern_choice.py, tools/deploy/recipes/cook.sh, tools/deploy/recipes/complete.py]
games: [Mirror's Edge]
---
## Problem
The footbridge near the end of Flight has a floor of blue and yellow tiles on the PC. On the console it was a blue and yellow blur.

## Cause
The renderer shows one picture, on one UV, times the light of the surface. The material of the floor has two: tiles that repeat
every 235 units, and a mask that says once for the whole bridge which tile is yellow. The cook melted both into one image of the mesh, 128 texels for
5,000 units: 62 units a texel, more than one tile. A larger image does not solve it. At 1024 a texel is still 8 units.

## Change
- `graph::spread()` splits such a colour into a product. The pattern stays on its own UV, so it keeps its detail at any size of mesh. The rest,
  the stain, multiplies the light chart of the surface. The shader already computes picture times light.
- The chart of such a surface grows until it holds the stain: 4 texels for each texel of an unfiltered mask. Each piece of the
  surface is packed alone. A stain that does not change needs no chart.
- A mask with `Filter = TF_Nearest` is now read without a filter.
- Two checks choose for each surface. The split measures its own error: over .1 of the colour, the surface keeps its melted image. Then the cook
  compares both finished pictures with the material itself, all over the surface (`graph::distance()`), and takes the new one only when it is nearer.
- A chart with a stain has an empty border of one texel. The level cook copies one texel more than the shader reads, and took it from the
  neighbour in the page. A level then had two forms in two zones and `me_stream_cook` refused it.
- Left whole: surfaces with a glow, holes, glass, a fade, Runner Vision or a look that Kismet sets, and those without a light map.
- Which surfaces: `me_texture_need` draws a route twice, with today's pictures and with every pattern apart, and adds up the difference on
  the screen of each surface. `me_pattern_choice.py` ranks them by this sum over the bytes they cost, up to a budget for each zone. The list is
  computed, and it is not in the repository.

      me_sp01_cook ... --pattern-size 256       every pattern apart, only to measure
      me_texture_need --scenes NOW --cameras ROUTE --report R.tsv --against APART --gain G.tsv
      me_pattern_choice.py --budget 1048576 --out LIST ZONE=G.tsv,patterns.tsv ...
      me_sp01_cook ... --patterns LIST          the chosen surfaces

Without `--patterns` nothing changes. The release recipe reads the lists from `patterns/flight.tsv` and `patterns/edge.tsv` of the private data
folder. A list that is missing or names no surface stops the cook before any work, and `complete.py` stops a package in which no surface of a
chapter has its pattern apart: g18 and g19 were cooked on a PC without the folder, and one line in a log was all that said so. `ME_NO_PATTERNS=1`
cooks and accepts a package without the lists. `--no-budget` cooks a scene to compare with, for no console.

### One picture on a billboard

The poster beside the stairs to Centurian Plaza is on `StaticMeshActor_197` in `Escape_St1-Plaza_Slc`.
Its material `M_Advertisement.04.MI_Ad_04_4-1_ColC_Pink` uses `M_Advertisement.04.T_Ad_04_4-1`.
At tick 3,000 of the joined route resumed at Avenue, `me_texture_need --width 960` counted 71,678
pixels of this picture with the default stick and 94,098 with `keep_ours`. The lettering on the beam
is a [separate decal](rule-decals-from-stored-pieces.md).

The billboard cook combines colour, dirt, metal and emission on one UV. It never enters the
repeating pattern pass. Its diffuse limit left 128 × 32 texels for the whole picture.
A second `--patterns` list, `tools/routes/flight.billboards.tsv`, names the material with an
`ad|` prefix and the longest side to keep. This applies to every copy in E7 and E8, including the
second panel in the same level. An unlisted ad keeps its usual limit. `ME_NO_PATTERNS=1` omits both lists.

With the 512 × 128 picture the BC1 chain takes 43,680 bytes instead of 2,720, a single increase of
40,960 bytes even while both zones are loaded. The Flight pack kept 1,236 textures. The texture pool
used 11,338,512 bytes instead of 11,297,552 within the same 11,534,336 reserved. Total CDRAM reserved
stayed at 82,051,072 bytes with 3,932,160 free in the largest block. The other material rows in E7
and E8 compared byte for byte. These are host measurements of a packed cook.

For an opaque lightmapped surface with a mask between two uniform colours on a separate UV, the area of its triangles also
determines the resolution of the combined chart. The cook compares the texel area of the source mask,
including its UV transform, with the area of the same triangles in the chart. It doubles the chart up to
1024 until that area fits. At the higher resolution the top-left rasterization rule assigns a shared edge to
one of its two triangles. Incompatible values inside a triangle still reject the enlarged chart.

## Why it is safe
Same meshes, draws and shaders. The shader already multiplies the picture by the light, so the GPU does the same work for a pixel. The light that a surface
emits (`uDirTint.x`) is added to the chart: those surfaces are left whole, and so are Runner Vision and the pictures of a film.

## Proof
The side panel in Boat E1 uses `VH_Truckbase_02.Module_02.M_Outside`. The `T_Ad_02_A` red mask
wraps the logo on UV2 over 94% of the width and 95% of the height of its picture. Its chart on UV0
only occupies 20.6% by 7.8%. At 128 that leaves about 26 by 10 texels. At 1024 it gets 211 by 80
for an extra 688,176 bytes of BC1 including mips. In the 1024 chart 334 samples
hit a common edge where the two triangles have different UVs on other channels. The old rasterizer
treated those as overlaps. The two material graph tests cover mask density, an unused mask, edge
ownership with reversed winding and genuine overlaps.

The same red mask occurs on both trucks in Mall E0, draws 195 and 217 of `Mall_HW` (material export
2702, sample 4614). The host view at (12955, 17596, -194) shows the whole side of the truck.
The recalculated emission changes from 1.188 to 1.312 in both chapters. Before streaming, texture and
index storage grows by 524,288 bytes in Boat E1 and 4,980,736 in Mall E0 including a 4 MiB light page.
The second Mall control view still flags two LOD differences on `M_Bridge_05`. The two reports are identical.

- MEASURED on the host, Flight zone E7, 74 views along the route, against a cook with images of 512 (`me_texture_need --reference`). The 58 surfaces that
  change: mean difference .0346 to .0253. All other pixels: unchanged. 13 small surfaces are further from that image than before. The four largest
  were looked at: the new picture has the same or more detail, and the image of 512 is the blurred one.
- The floor of the bridge: colour and product differ by 1.7%. Its pattern at 256 differs from 512 by less than one step of 255 on the screen.
- The level pack of Flight, all nine zones: free video memory 4,194,304 to 4,456,448 bytes. Light pool +1,048,576, texture pool -454,992, because
  one pattern serves many meshes. Main memory +34,368. Edge: zone E0 the same, E2 +262,144.
- Chapter 2, eight zones cooked: the same video memory, zone E9 +262,144. The gain is small there: the check with the material refuses the largest candidate.
- Unit cases `me_spread_layer_*` and `me_light_pages_*`, and `tests/test_me_pattern_choice.py`. Ten wrong programs were red in them, among them a
  chart without its border, a lost layer that counts as no error, and a mask read with a filter.
- Not measured: the console.

## Limits and reuse
- The lamp of a scene ([walls take its light](rule-scene-lamps-on-walls.md), off without `scene_lamps.flag`) is added to the chart too. On a surface of this rule
  its light shows the pattern without the stain: under a lamp, a yellow tile of the bridge gets white light, not yellow. Before that flag goes on for everybody, leave the
  surfaces in reach of a lamp whole, or give the lamp the stain.
- For any UE3 game with one picture and one light map in its shader. The numbers 4, .1 and 1024 texels are not those of a map.
- BSP surfaces are not taken. They have [one coordinate](rule-bsp-one-coordinate.md), so no layer needs the light rectangle. A stain
  that is much slower than the pattern still does not fit in one picture and becomes its mean. This rule could hold it on faces with
  a light chart. That is not built. The tutorial, which has its own cook `me_cook_scene`, keeps its melted images.
- A layer that repeats on a second UV more than 1024 texels of the chart can hold still needs a second picture in the shader.
- The Edge has whole light pages of 4 MB. Its budget is 256 KB, or a few charts open a new page.
