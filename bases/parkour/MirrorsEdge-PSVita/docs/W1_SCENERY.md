# W1 scenery checks

The W1 combat cook uses the owner's edition throughout. Follow [the PS3 and
Xenon setup](COOKED_PS3.md) to prepare the packages, texture cache and host
build. Keep each output directory outside the checkout. Install the VSC, its
VSL and the generated textures together. The texture table and the scene
digest both change.

## Material choices

Seven light cards use the instance override `FalloffTexture03`. Six reference
`SunLightBeam_Mask` and one references `SunLightBeam_Mask_test`. The previous
sample, `DustPanner_01`, is the moving overlay in the parent shader. Using it
alone illuminated the edges of the entire trapezoid. The single-sample Vita
material keeps the authored silhouette and the existing additive blend.
The moving dust overlay is omitted.

In VoT_04 two paper planes and two waterfall meshes have component material
overrides. The planes select `BloodAndWater_Mat` and the falls select
`BloodWaterfall_Mat`. Their compiled resources reference the same five
textures. The waterfall has a sixth, empty slot on both editions. Ignoring
the overrides left a bright white line along the far edge of the river.
The five other `WaterFallBig_Mat` sections keep their original material.

The cooked data retains the translucent blend mode but omits the opacity
expression. The Vita approximation treats the raw grayscale sample of
`Common.Noise_Clouds_C` as transmission. It packs straight alpha (255 minus
the sample) with `TER_Queen.QMeatGround_DM` in one BC3 texture. The 512-wide
level repeats each 256-wide noise texel twice per axis. Lower levels use
the matching source mip directly. This adds 174,752 bytes on PS3 compared
with the opaque BC1 river. It requires one color sample and no new shader.
Only the two surface planes blend. The falls write depth so a second,
white waterfall behind them cannot bleed through as a pink line. This
static approximation omits animated ripples, reflections and refraction.

The PS3 and Xenon scene censuses matched byte for byte after conversion.
Eleven texture assignments changed from the earlier cook. The additional
material also renumbered slots. Both editions resolved 188/188 materials
and loaded 87/87 preview textures. The PS3 log still reports the same seven
package link errors, one missing mesh instance and one section without a
material as the earlier cook.

## Combat terrain

The 36×32 combat grid previously used a 2048×1024 BC1 texture. The bake took
the 256×256 source mips for all three layers. The new 2048×2048 chain takes
the 512×512 sources and keeps a minimum of 32 texels per quad on Y. The
additional 1024 rows follow the integral of the two painted layers over the
base moss. X, lighting UVs, world positions, collision and material count
stay unchanged.

Each four-quad component band uses a constant texel density so simplified
triangles can skip internal rows without changing the mapping. Ordered by
increasing Y, the measured densities were 44, 64, 100, 128, 56, 32, 40 and
48 texels per quad. A trial that varied the density inside a component had
up to 28 texels of interpolation error in LOD2 and was discarded.

## Reproduce the checks

Run the following on a POSIX host from the checkout. Set `BUILD` to an
absolute directory containing the host build and `OUT` to a new private
directory. `PS3_PACKAGES` and `PS3_TFC` point to the unpacked packages and
the disc's COOKEDPS3 directory. The optional checks use the project readers
to verify terrain LODs and compare the shipped river against both inputs.

```bash
cmake --build "$BUILD" -j3 --target amr_meshes amr_textures \
    amr_scene_lod_build amr_scene_lod_proof amr_scene_qualify
python3 -B tools/cook_w1_combat_scene.py --ps3 --build "$BUILD" \
    --packages "$PS3_PACKAGES" --tfc "$PS3_TFC" --out "$OUT"
c++ -std=c++17 -O1 -Isrc tools/check_w1_terrain_lods.cpp \
    src/vita/scene_lod.cpp src/vita/scene_file.cpp src/vita/camera.cpp \
    "$BUILD/libamr_core.a" -lz -llz4 -lzstd -o "$BUILD/check_w1_terrain_lods"
scene="$OUT/scene/W1Combat.vsc"
"$BUILD/check_w1_terrain_lods" "$scene"
c++ -std=c++17 -O1 -Isrc tools/check_w1_river.cpp "$BUILD/libamr_core.a" \
    -lz -llz4 -lzstd -o "$BUILD/check_w1_river"
"$BUILD/check_w1_river" "$OUT"
while read -r view x y z yaw pitch fov; do
    "$BUILD/amr_scene_lod_proof" "$scene" "$OUT/scene/vita-textures" \
        "$OUT/$view" "$x" "$y" "$z" "$yaw" "$pitch" "$fov" \
        0 0 1 1 0 --render-cull positive
done <<'VIEWS'
f899 -155449.66 -88573.03 -131581.64 21.30 0 90
f1619 -152083.45 -87916.59 -131321.53 -111.59 0 90
f1979 -149681.95 -87910.14 -130944.27 0.02 0 90
f2339 -149085.25 -88315.85 -130964.95 87.38 0 90
f2609 -148802.52 -87966.27 -130962.80 -158.14 0 90
f3149 -148915.00 -89283.18 -130906.95 119.64 0 90
ground -150560.00 -88014.94 -130960.00 0 -35 75
f1049 -152865.08 -87902.08 -131398.11 0.0165 0 90
f3479 -149189.52 -88847.82 -130929.08 -29.124 0 90
f59 -155932.62 -89137.66 -130511.64 12.8430209 -46.8182149 65.0000323
f269 -154977.53 -89375.62 -131575.84 109.4183231 -9.0527332 44.9999885
f479 -155213.75 -88671.67 -131585.81 899.0387334 -1.8457262 60.0000071
f502 -155231.64 -88678.40 -131596.00 896.158 3.364 60
f509 -155237.09 -88680.45 -131599.11 895.2813907 4.9493240 60.0000071
VIEWS
```

Compare `on.png` at f59 and f269 for the riverbed, f479 through f509 for
the waterfall edge, f1979 for beam edges and `ground` for the path.
The f502 pose is interpolated between f479 and f509. Use the same proof
executable on the earlier VSC and VSL pair to hold the W1 post-processing
constant. The row check examines all three LODs, including clusters outside
these camera views.
Both editions measured zero row interpolation error on 1856, 961 and
630 terrain triangles respectively.

## Host measurements

The PS3 comparison used the earlier disc cook and the updated scenery.
The seven standard views end at `ground`. The additional views cover the
path and river. The numbers below exclude characters, effects and UI.
Hardware frame time still requires a console run.

| PS3 scenery | Earlier | Updated |
| --- | ---: | ---: |
| Estimated texture upload, bytes | 52,808,208 | 54,413,840 |
| Estimated geometry, bytes | 54,931,566 | 54,931,566 |
| VSC bytes | 55,126,668 | 55,126,760 |
| VSL bytes | 45,394,387 | 45,349,479 |
| Batches across seven views | 921 | 930 |
| Selected triangles across seven views | 2,139,487 | 2,137,723 |

With the earlier opaque red river and generic falls, the waterfall
contributed 95, 100 and 134 white pixels at f479, f502 and f509 respectively.
The count used the rectangle [250, 580) × [200, 460) in the 960×544
software render, all RGB channels above 193, and a material ID buffer
to exclude tree highlights. With the overrides the count fell to zero
in both editions, with LODs on and off. A second check used 31 evenly
spaced PS3 camera poses from f479 to f509, interpolating position and
angles linearly. No pixel in [358, 542) × [245, 400) passed that white
threshold in either LOD mode.

The decoded PS3 river had alpha 126–197. Its mean absolute alpha error
against the approximation was 0.024 on a 0–255 scale across all ten mips.
The five Xenon mips measured 0.024 on the same scale.

For a separate detail check, a temporary host-only 4096×4096 uniform bake
of this actor used the same three 512×512 layer inputs. The 960×544
software renders used the same W1 grading and LOD options. The rasterizer
identified 1,845,744 pixels owned by the combat terrain across the first nine
views, with matching coverage before and after. Their mean absolute RGB
difference from that high-resolution bake fell from 6.26 to 3.69 on a
0–255 scale. This measures agreement with the denser bake. An original
UE3 capture would be needed to assess accuracy against the game itself.
