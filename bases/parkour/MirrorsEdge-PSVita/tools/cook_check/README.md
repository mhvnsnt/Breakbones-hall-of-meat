# Cook check

The cook keeps a simpler material when it cannot translate the original one,
and says why in `materials.tsv` (`diagnostic=...`). This check stops the build
when such a case is new, or touches more draws than before.

    python cook_check.py <cooked files> --known known.tsv

`<cooked files>` is the folder that holds every scene of the build. Exit code 1
names the scene, the material and the reason. Exit code 2 is an input error.

## The list

Each entry counts one scene, material and reason. A single entry can cover
many draws. The image check still applies to every case on the list. When
`cook_check` prints `better`, check the change against the packages and
remove the verified entries in the same commit as the fix.

## Chapter 9 against `bad13cbf1`

The eight scenes of Shard went from 218 entries to 194. Pass the frames
from `me_screen_frames.py` to the cooker with `--screens`. The CCTV films
clear 13 diagnostics in E4–E7 and shift the server rack material indices
by eight in E5 and E6.

The six `M_Skydome_SP09` and three `M_Skydome_Night` entries use the mesh
colours multiplied by a constant. Interpolating gamma-encoded vertex light
darkened the middle of some triangles. The cooker now puts the linear RGB
values into the two UV pairs. Bilinear filtering gives (R,G,1) from a shared
8 by 2 texture and (1,1,B) from a 4 by 4 chart in the light atlas. The lit
shader multiplies these samples and the material tint before the Xbox
transfer. The dedicated chart of a streamed level can share the texture
pool. Shard's texture pool grew by 5,504 bytes within the same allocation.

Run `amr_unit_tests vertex_emission` with `ME_MATERIAL_CAMPAIGN_PLAIN`
pointing to the plain packages and `ME_SHARD_STAGE` and `ME_SUBWAY_STAGE`
to the cooked `sp09` and `sp04` directories. The tests read E5 and E11.
They sample every corner, edge midpoint and centroid at unit exposure.
The table gives maximum absolute linear error against the mesh, including
the continuous Xbox transfer and its decode, before framebuffer rounding.

| Dome | Triangles | Midpoints before | Midpoints after | Centroids before | Centroids after |
| --- | ---: | ---: | ---: | ---: | ---: |
| SP09 | 3,640 | 0.033552 | 0.003722 | 0.033005 | 0.003741 |
| Night | 3,640 | 0.042283 | 0.005310 | 0.038750 | 0.005334 |
| Sunset SP04 | 8,280 | 0.034828 | 0.007405 | 0.034174 | 0.007174 |

Before transfer the largest error is 0.000633, including the red factor
of 1.3 on Sunset. In encoded space the largest difference is 0.245 of
one 8-bit step. Run `amr_unit_tests level_resident_shard_emission_ramp`
after packing Shard to check both sublevels through the resident reader.

The other two entries cover three draws of `M_Sprites_01`. The lit additive
cards keep their vertex light and use a BC1 image of diffuse colour times
coverage. Fresnel uses the static midpoint estimate. The texture arena
shrank by 10,944 bytes in E1 and E2 each. The level pack reserved the same
52,166,656 bytes of CDRAM before and after the change.

## Campaign material check against `ea05b6691`

| Chapter | Scenes | Previous list | Base cook | Current cook | Empty slots | Second UV | Painting | Lamp |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 1 (`known.tsv`) | 11 | 338 | 334 | 247 | 9 | 76 | 0 | 2 |
| 2 | 11 | 287 | 287 | 268 | 11 | 8 | 0 | 0 |
| 3 | 6 | 178 | 172 | 134 | 5 | 32 | 1 | 0 |
| 7 | 7 | 147 | 147 | 140 | 7 | 0 | 0 | 0 |
| 8 | 7 | 163 | 163 | 120 | 6 | 34 | 3 | 0 |

Ten entries were already clear on the base cook. The last four columns
account for the remaining 194. The two lamp entries changed their reason
from Sine to Time on the base. The cook now evaluates a zero pulse amplitude
without evaluating the clock. A live pulse still needs animation.

* Empty mesh and BSP slots use `EngineMaterials.DefaultMaterial` after
  component overrides. BSP light bindings still use the original slots.
* A solid layer has the same RGBA at every decoded texel. On opaque surfaces
  without a usable chart, it can contribute its colour without competing
  for the one UV channel. This restores the UV1 pattern on 12 floor tile
  draws in chapter 3 E1. When the old cook already kept the pattern, only
  the diagnostic changes. Two varying layers can still lose detail on
  roads, pavements and fences.
* The painting uses an sRGB diffuse texture. The final letter in `_D_n`
  is a variant. The false alarm affected both chapters 3 and 8. Normal
  compression and linear sampling still take precedence over the suffix.

All 42 scenes kept the same draw and triangle counts, aligned texture and
index CDRAM, and static CDRAM. The raw texture arena changed by +10,928
bytes in Flight E2 and E3, −10,928 in E1, E4, E5 and E8, −16,384 in E7,
and −5,456 in chapter 8 E0 and E3. All other deltas were zero.

The host replayed the resident sets in each game profile with an 80 MiB
video cap. Flight uses the post-HUD and cast estimate from
`flight_estimate()`. The others use the free spans in their profiles.
The two standalone Edge scenes are included only in the scene figures.
These checks cover memory admission and LOD locks. They do not measure
a console run or compare rendered frames with the PC.

| Chapter | Peak scene textures and indices (KiB) | Stream pack CDRAM (KiB) |
|---|---:|---:|
| 1 | 50432 | 79872 |
| 2 | 46336 | 70400 |
| 3 | 49664 | 59904 |
| 7 | 46848 | 50944 |
| 8 | 42752 | 55552 |

## Earlier harbour and scaffolding pass

The harbour part of this pass rested on a second BSP coordinate, which the PC does not have. See
[one coordinate](../../docs/engine/rule-bsp-one-coordinate.md).

On `ea05b6691`, chapter 7 went from 154 to 147 entries across seven scenes
against `d963ad136`.
`Ceil` restores the scaffolding tint in E5 and E6. In E0 and E3 through E6, the harbour
front now uses both the slow mask on UV0 and the tile pattern on UV1. Each scene still
has 124 draws for the material. The cook groups the 60 light-mapped faces and 64
vertex-lit faces into two BC1 atlases. Each cell has 56 × 56 texels plus four texels of
padding per side. The original lighting coordinates stay on the draw. The two textures
together occupy 349,536 bytes including aligned mips, up from 87,392 bytes.

Chapter 8 went from 180 to 163 entries across seven scenes on the same base.
Ten entries covered the scaffolding and its blue, orange, green and yellow
instances. Seven covered the sun flare. Its two period-2 sines use the centre of the
screen at bake time. The size of the halo stays fixed as the light moves off axis.

Both cooks used streamed scenes, shared textures, mirrors, 128-pixel diffuse inputs
and the screen film frames. The table gives deltas per scene. The texture arena counts
aligned mip data. The CDRAM estimate includes index data and rounds allocations up to
256 KiB. These are host measurements. Comparison with PC images and console memory
measurements remain open.

| Chapter | Scenes | Texture arena (bytes) | Texture and index CDRAM (KiB) |
|---|---|---:|---:|
| 7 | E0, E3, E4 | +262144 | +256 |
| 7 | E1, E2 | 0 | 0 |
| 7 | E5, E6 | +262112 | +256 |
| 8 | E0, E2 | +32720 | 0 |
| 8 | E3 | +10864 | 0 |
| 8 | E1, E4, E5, E6 | −32 | 0 |

`still-picture` remains on the two seas. The `moving_surfaces` marker in
`material-graph.tsv` identifies a stored UV transform. The renderer slides the whole baked tile
in the existing pass by default. `moving_surfaces_off.flag` stops it. The scene files already
contained speeds of 0.02 and 0.02/9 tiles per second respectively on the base commit.
This cannot reproduce the individual layers moving in opposite directions. The lift
news screens have a stationary frame, so scrolling the entire texture would move the
frame as well. They retain their still picture.

Some reasons name a surface that is cooked, with a known loss:

| Reason | Meaning |
|---|---|
| `averaged-second-UV` | a layer on another UV is a flat tint, its pattern is lost |
| `averaged-slow-layer` | a large soft stain is a flat tint, so the detail stays sharp |
| `not-a-colour` | a normal map, a mask or an occlusion map is drawn as the colour |
| `additive-reflected-light-dropped` | additive glass only glows, the light it reflects is lost |
| `no-light` | a solid lit surface has no light, so it is drawn at full brightness |

## What it does not prove

* A material the cook translates without complaint can still look wrong. The
  black windows of wave 2 had no diagnostic: `tools/image_check` finds those.
* The tutorial cook (`me_cook_scene`) writes one row per material slot in
  `materials.tsv`. Check the scene before ME-Setup removes the reports.

## Tutorial surface comparison

Run against the scene directory before setup strips its reports. Use the same
retail data for the baseline and candidate. NumPy and the package decoder
are required. The baseline is the SP00 scene from 34b4f1e2.

    python tools/cook_check/cook_check.py CANDIDATE --known tools/cook_check/known.tsv --sp00 DATA BASE_SCENE slots.jsonl

The independent reader samples 1,200 points per slot (seed 1, triangles
weighted by area). It tries up to three instances to identify a matching mesh.
It evaluates the retail material at the same barycentric coordinates as both
cooks. The score is the largest RGB channel mean absolute error in linear
space, including highlights above 2. Emissive surfaces use reference irradiance 0.5
and the emitted light recorded in the material report. Legacy reports without
that field cannot reconstruct the old irradiance. The scene tests separately
inspect the actual vertex light, UV repeats and specular gain.

An increase above 0.02 fails the slot. This tolerance covers BC quantization
and the finite sample set. It rejects the street and stair regressions on
94806998. At least 563 evaluated slots and 592 total are required. The report
keeps unsupported slots with an error reason. This test measures one instance
per slot and cannot certify animated, view-dependent or unmatched surfaces.
The normal diagnostic check still runs and can reject a cook independently.
