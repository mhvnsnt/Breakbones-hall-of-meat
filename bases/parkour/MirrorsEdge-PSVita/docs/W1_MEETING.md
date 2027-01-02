# W1 meeting asset conversion

The host converter reads the private PS3 packages for
`Chapter1_W1_Cin_121b` and the corresponding `COOKEDPS3` texture cache.
Use an unpacked package directory containing the base packages, including
`AliceGame.upk`, and `Chapter1_W1_Cin_121b.upk`. The PS3 texture reader
requires a host build with zlib support.

## Cook and verify

Use a fresh output directory separate from the Wonderland character
directory. Both have a file named `alice_walk.van` and they contain
different sequences. Set `ALICE_DIR` to the directory containing the
existing Wonderland `alice.vsk`. `BUILD` is a configured host build.

```sh
cmake --build "$BUILD" --target amr_npc amr_cin121b_check -j3
"$BUILD/amr_npc" --ps3 --packages "$PACKAGES" --tfc "$COOKEDPS3" \
    --levels Chapter1_W1_Cin_121b --convert --cin121b --cap 512 --out "$OUT"
"$BUILD/amr_cin121b_check" "$OUT" "$ALICE_DIR"
```

The check also accepts a staged pack. Pass `amr/vita-npc` first and
`amr/alice` second. Keep all generated meshes, clips and textures private.

## Output

| File | Cooked source | Content |
| --- | --- | --- |
| `cat.vsk` | `SK_CheshireCat` | 3,310 vertices |
| `head.vsk` | `SK_CHCat_Head_Neutral` | 2,104 vertices |
| `cat_talk.van` | `CHCat_CH1_2_1K_Talk` | 421 frames |
| `cat_idle.van` | `CHCat_Chap_Idle` | 161 frames |
| `alice_meet.van` | `Alice_CH1_2_1b_CHCatMeeting` | 791 frames |
| `alice_walk.van` | `Alice_CH1_Entry_Walk` | 88 frames |
| `textures/cin121b_cat.vtex` | `CheshireCat_DMA` | 512×512 |
| `textures/cin121b_eyes.vtex` | `CheshireCat_Eyes_DM` | 256×256 |

The dimensions above use the PS3 cook and `--cap 512`. Explicit diffuse
selection avoids the material's `DisappearTexture` effect map `MagicLine`.
Both diffuse maps use opaque sRGB DXT1 data. Unique export names let the
maps coexist with combat textures.

## Conversion checks

- The two Cat meshes have the same 63 bone names, parent order and
  compatible bind transforms. A single pair of clips serves both. The
  stored eye tracks use `Bone_Eye_*` names and different local axes from
  `Face_Eye_*` in the meshes. Conversion applies a half turn about X on
  the right eye and Y on the left before quantization.
- Both Alice clips map all 104 bones to `SK_AliceW`. The walk carries
  241.628 units of travel on `RefBox`, `Refbox_Align` and `Bip01`,
  which are siblings. Subtracting the `RefBox` displacement from all
  three preserves the pelvis sway and leaves the travel to the authored
  position curve. The other three clips have a stationary `RefBox`.
- The four VAN files retain their original sequence names and 30 Hz
  timing. These skeletal tracks exclude FaceFX and facial morph targets.
- The check loads the exported files with the Vita character readers on
  the host, decodes the diffuse maps and skins all 1,461 frames. It checks
  eye alignment, forward travel and neck continuity. The PS3 export had
  ten matching pairs of neck vertices and a maximum gap of 0.137 game units.

## Comparison with Xbox 360

With the same 512-pixel cap, the two cooks produced byte-identical VAN
files. Both VSK files matched after normalizing triangle order and cyclic
index order within each triangle. The PS3 export retained ten levels for
the body and nine for the eyes. The Xbox 360 export retained five and four.
At the largest exported level, the mean difference in decoded RGB values
(PS3 minus Xbox 360) was +8.25 for the body and +5.69 for the eyes on
a 0–255 scale. The converter keeps each platform's supplied color data.
