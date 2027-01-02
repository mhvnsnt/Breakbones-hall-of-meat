# Wonderland hair on Vita

The 52 cooked guides define the silhouette. At the W1 chase distance a
ribbon is only a few pixels wide. Cutting that ribbon into four fibres
with the alpha mask exposed the white apron through much of the lower
hair. The narrow gaps stood out in the rear view.

The host converter now keeps the width through 79% of each guide, then
smoothly narrows it to 14% of its root width. Leaving a little width at
the end keeps the last two triangles distinct. The generated 32×64
texture supplies the strand detail and a curved highlight. The locks
and scalp share one opaque, two-sided section, down from two masked
sections. The existing four body anchors, 1,020 vertices and 898 triangles
are unchanged. This is still a baked drape, so hair can intersect the
outfit in extreme poses. London uses its own converter.

Rebuild `amr_skel` and stage `alice_hair.vsk` and
`textures/AliceWHair_DM.vtex` together in the Wonderland set. The pack
format and renderer are unchanged.

## Reproduce the check

Use private, unpacked game packages and the corresponding texture cache.
For Xbox 360 omit `--ps3`. Run from the repository root with a fresh
output directory.

```sh
"$BUILD/amr_skel" --ps3 --packages "$PACKAGES" --tfc "$COOKED" \
    --vita "$OUT/assets" --preview "$OUT/preview" --compare-hair \
    --width 540 --height 680 --views 4
python3 tests/tool/check_w1_hair.py "$OUT/assets" --preview "$OUT/preview"
```

The binary check alone uses the Python standard library. The optional
`--preview` check needs Pillow. It compares each rear view with the same
pose and camera rendered without hair. A bright gap is a horizontal run
of one to three unchanged pixels between visible hair pixels. The check
counts pixels in those runs whose red, green and blue values are all at
least 80. Some gaps between tapered tips are intentional.

| Host export, bind + two idle + two run poses | Hair pixels | Bright gap pixels |
| --- | ---: | ---: |
| PS3, previous mask | 26,933 | 1,005 |
| PS3, tapered geometry | 29,273 | 177 |
| Xbox 360, tapered geometry | 29,273 | 175 |

Both new exports have identical hair textures and matching oriented
triangles after normalizing the order of the cooked scalp faces. These
counts measure visibility in the host rasterizer. Device lighting,
motion and frame time require a separate Vita check.
