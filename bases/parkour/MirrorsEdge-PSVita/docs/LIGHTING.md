# Directional lightmaps: bounded diffuse reconstruction

BN implements the two-coefficient **flat tangent-normal** static diffuse path.
The cost follow-up at the end records the current batching/transfer path.
It fixes the bright colour-only approximation; it does not certify the full
original material/post-process pipeline or hardware appearance/performance.

## Evidence and constants

The owned-disc cook's `FLightMap2D` has normalized RGB colour in slot 0,
three **unsigned** maximum-component basis intensities in slot 1, an empty
slot 2, two scale vectors, and CoordinateScale/CoordinateBias. Both atlases
have SRGB=false; diffuse textures such as IntSmallProps_DM have SRGB=true.
The serialized values, not texture-name guesses, supply the renderer scales.
The UV affine transform remains baked per component, once (AU).

A private run of the original recompiled Mac executable dumped its executed
Xenos shaders under `mac-run/bn/shaders`. In shader 0D3D13D29EA43BAF,
instructions 10/21–24 scale both atlas samples, square the clamped tangent
basis projections, and take their dot product. Shader 13AB4BBDDE5BB96F has
the same sequence at 15/24–31. These observations establish the combination,
not which material/draw uses each program; draw constants were not captured.
No recompiled C++ or proprietary shader code is included here.

The RNM basis has z=1/sqrt(3) for all three vectors. For the existing renderer's
implicit tangent normal (0,0,1), each squared projection is exactly 1/3:

    irradiance.rgb = colour.rgb * colourScale.rgb
                   * dot(direction.rgb, directionalScale.rgb / 3)

This is the flat-normal specialization, not a world-normal dot product and
not signed `direction * 2 - 1`. The basis is documented by the original
[Valve shading presentation](https://cdn.steamstatic.com/apps/valve/2004/GDC2004_Half-Life2_Shading.pdf).
Epic's [FLightSample coefficient description](https://dev.epicgames.com/documentation/unreal-engine/API/Runtime/Engine/FLightSample)
also documents normalized average colour and per-basis maximum components.
No arbitrary exposure, ambient floor, fog or display brightness is added.

Xbox PWL transfer breakpoints/slopes/offsets come from the recompiled build's
local `rexglue-sdk/src/graphics/xenos.cpp` functions PWLGammaToLinear and
LinearToPWLGamma, which cite the public
[Valve Xbox colour conversion](https://github.com/ValveSoftware/source-sdk-2013/blob/master/src/mathlib/color_conversion.cpp).
The 8/10-bit denominators are 255/1023; the 1024 divisor and floor correction
implement the integer approximation. The output truncation follows that SDK's
Direct3D-disassembly model. `lightmap_math.h` is the host reference; Cg uses
an algebraically equivalent vector form. This is **transfer**, not tonemapping.
GXM's A8B8G8R8 surface stays GAMMA_NONE: the lit fragment explicitly decodes
SRGB-tagged diffuse RGB, lights in linear space, then encodes its output.
Alpha is never gamma converted. Audit diffuse-only/white phases bypass transfer.

## Converter and rendering

Colour-only deduplication discarded 75 distinct directional scale states.
Batch identity now includes both textures and both exact float scale vectors,
without rounded decimal keys. This level has 77 lightmap entries / 150 draws
(previously 2 / 69); all 242 component scales survive. Geometry, triangles,
per-component chart UVs, material tiling and bindings are preserved. The file
still uses VSC v3; no reader/layout migration is necessary. Regenerate the VSC
as well as deploying the paired executable and regenerated tex_lit_f.gxp.

Both atlas samplers are bilinear. The diffuse remains bilinear, mip 0;
the shader samples three textures, one pass. The default host preview now uses
these same lighting/transfer equations and half-precision stored UVs, replacing
its unrelated face light, fog, exposure, clamp and ambient offsets.
`amr_meshes --lighting-before` explicitly restores the old colour-only batch
key and old Vita lighting math (including point lightmap sampling) for controls.
It reproduces the retained BJ scene byte-for-byte; it is not the old host preview.
Software raster culling, blend sorting/alpha approximations and absent characters
still mean this is a lighting diagnostic, not a GXM pixel-equivalence test.

## Boundaries

* The cook's five ModelComponents are placeholders with Model=None and zero
  elements/nodes (see SCENE.md); no verified BSP atlas bindings were recovered.
  BSP and seven unbound components retain the neutral white-lightmap path.
  No nearest-neighbour atlas assignment or invented ambient SH is applied.
* The original has SH/light-environment shader variants and post-processing.
  Their live constants, per-draw policy, film/tone/LUT/bloom and display gamma
  settings were not recovered. The output currently clamps to the display
  range; no generic UE3 tone curve is substituted for Alice's unknown curve.
* Normal/specular material graphs are still absent. Flat-normal reconstruction
  supplies the correct scalar for that explicit restriction, not normal-map
  directionality. Diffuse gamma conversion is after the hardware filtered
  sample, whereas an exact Xenos fetch may linearize taps before filtering;
  that ordering and DXT/half precision remain GPU qualification work.
* The original Mac reference has turquoise artifacts and unequal cameras.
  The comparison is appearance evidence, not an exact fidelity acceptance.

## Cost and validation

Source estimate: 3 bilinear TEX instructions (up from 2; 12 vs 5 logical taps,
because the old atlas was point sampled), about 40–60 vector/scalar ALU operations with both PWL conversions, versus
roughly 5–8 previously; branch/predicate lowering is compiler dependent.
No per-pixel normal normalization or extra pass, no new texture bytes (both
atlases were already uploaded), one additional float4 uniform. The compiled
fragment grows 568 -> 1296 bytes (first scalar draft was 3280). The atlas-scale
batch split adds 81 draws; no hardware frame-time acceptance is implied.
The firmware compiler succeeded in a private Vita3K copy; the VPK links.

Host tests cover all component scales, geometry/material vertex and triangle
multisets despite batch reorder, chart UV placement, unsigned directional
weights, Xbox transfer anchors/monotonicity, third sampler and scale uniforms,
and unchanged audit phase boundaries. See REPORT-BN.md for artifact paths,
commands, region metrics and before/after gameplay identity.

## Cost follow-up from ff8b4f3

This section supersedes the initial uniform-scale batch and integer-transfer
implementation above. The on-disk VSC and VTEX files stay byte-identical.
`batch_lit_scene` expands both float32 cooked scale vectors into a second
24-byte vertex stream at upload, folds direction / 3 once, and combines
compatible opaque/masked draws. Atlas pages, material flags, live bindings and
uint16 index limits remain boundaries. Translucent draws retain their original
vertex/index ranges and centroids for sorting: 150 -> **83** submitted draws,
64 opaque/masked plus 19 translucent, rather than 69 with unsafe alpha merging.
The 106,318 vertices and all 108,887 triangles plus scale values pass a canonical
bitwise comparison. The scale stream adds 2,551,632 bytes (about 2.44 MiB).
Varyings are float32 (`texcoord_pack_format=0`), not half or byte scale indices.

Lighting still uses three native bilinear DXT texture reads, unchanged texture
bytes and unchanged filtering order. Predecoding diffuse texels was deliberately
avoided: decode-before-bilinear differs from BN's decode-after-bilinear at edges.
The cost path instead replaces expensive integer PWL operations with four-piece
max/min expressions. Decode interpolates the exact 0,64,96,192,255 input anchors,
using 515/1023 at 192 (midpoint of the original discontinuity); its dense float32
sweep bound is 2.01/1023. Encode removes explicit floor and lets the UNORM display
quantize; its pre-quantization difference from the reference is <1.01/255.
These are explicit bounded approximations, not a new exposure or tone curve.
The exact original transfer functions remain as test/reference functions.

Compiled firmware GXP counts (not estimates from Cg source): fragment primary
79 -> **59**, secondary 5 -> **0**; vertex stays **12** primary / 0 secondary.
Fragment size 1296 -> 1080 B; vertex 396 -> 448 B. Both have three texture reads:
one nondependent prefetch plus two explicit USSE SMP instructions. Three bilinear
reads still mean 12 logical taps. `tools/gxp_cost.py` reproduces the counts;
header offsets/opcode provenance is the public Vita3K `gxm/types.h` and
`usse_translator_entry.cpp`. Instruction counts are not cycle measurements.

Host proof at the four original BN viewpoints has max **1/255 per RGB channel**,
mean absolute error 0.0298–0.0523 byte values. Batching with the exact transfer
also has max 1, from interpolation/operation-order rounding near integer output
steps. No triangle or scale is dropped. The preview now draws opaque first and
sorts translucent draws without writing depth, matching production ordering;
both reference and candidate use this fix. The previous preview interleaved
glass and opaque draws and produced an artificial 84-byte window discrepancy.
That diagnostic failure is not used as a fidelity result. Host raster/quantizer
checks do not certify a hardware pixel bound; output rounding on GXM remains a
qualification limit. Rebuild both lit GXPs with the executable; no data rebuild
is required. See REPORT-BN.md / amr-data/bn-cost-proof for the measured artifacts.

Calibration from the supplied 31.95 ms frame / 11.39 ms wait: a planning estimate
is **25–28 ms/frame**, **4–8 ms GPU wait** (about 10–13 ms of the former 16 ms
increment remaining). This extrapolates reduced fragment work and batching;
texture/interpolator/bandwidth cost is not linear in instruction count. The
same paced hardware route must measure the actual saving; no device was used.


## Irradiance bake from f5935ea

This path supersedes runtime coefficient sampling and the extra scale stream.
Convert with `amr_meshes --bake-irradiance --irradiance-samples 2` plus the usual
`--packages`, `--textures`, `--scene` and preview arguments. The output texture
folder defaults to `<scene>/textures`; `--irradiance-textures` overrides it.
The converter copies the diffuse VTEX files unchanged and replaces the four
referenced coefficient pages with one irradiance atlas. Deploy this VSC, that
texture folder, the executable and both lit GXPs together. The new device
renderer rejects coefficient scenes with an explicit conversion instruction;
the converter still emits them by default for reference/diagnostic comparisons.

The bake also writes `irradiance.probes` beside the atlas (96 uu cells, 25,692
B for this level: a sparse cell list): the
same irradiance at every lit vertex, binned in world space, so characters can be
lit without a lightmap UV. `amr_meshes --character-unlit` renders the placed
actors at full tint instead, for the before/after comparison. See docs/NPC.md
"Character light" for the sampling rule, the transfer and the remaining
difference from the original per-bone light environment.

For each component, the bake evaluates the equation above using its own scales.
Chart bounds come from the source half-quantized UV2 values actually submitted.
The rectangle includes the complete bilinear source footprint, including the
original padding/bleed texels. Each component gets a private output rectangle
and a duplicated one-texel gutter. Shared source padding is sampled separately
with each owner's scales; it never gets last-writer scale contamination. This
level has 16 shared footprint texels, none with differing scales; synthetic
conflicting-scale overlaps and edge samples are tested.

A single bilinearly sampled product cannot exactly reproduce the product of two
bilinear samples: along an edge the latter is quadratic. Sampling the original
filtered equation on a 2x grid reduces that error. This choice is explicit,
not a claim of unchanged pixels. The same four 960x544 BK host views against
integrated f5935ea have maximum RGB-channel differences 12, 3, 5 and 7/255
(hall, bedroom, wardrobe, window), mean absolute errors 0.02062, 0.01808,
0.01625 and 0.01756 byte values. At least 99.9% of channels differ by <=2.
The transfer and diffuse sampling are unchanged. Native-format quantization
adds at most 1/255 relative to the tested RGBA16F bake at these views; the
filter/product order accounts for the large isolated errors. These are host
software measurements, not a hardware pixel bound.

The selected 2048x1024 atlas uses **RGB9E5**, linear, one base mip, 4 B/texel.
Its 9-bit unsigned mantissas and 5-bit shared exponent retain the measured
irradiance peak 13.730959 (ordinary RGBA8 would clip). GXM uses native
`SCE_GXM_TEXTURE_FORMAT_SE5M9M9M9_BGR`, linear layout, bilinear min/mag and no
mip filter. R occupies the low 9 bits, then G, B and exponent; decoding occurs
before filtering, with no shader unpack or exponent interpolation. Encoding
follows [EXT_texture_shared_exponent](https://registry.khronos.org/OpenGL/extensions/EXT/EXT_texture_shared_exponent.txt);
the format/swizzle is in VitaSDK `psp2/gxm.h`, and the BGR convention is visible
in [Vita3K's format translation](https://github.com/Vita3K/Vita3K/blob/master/vita3k/renderer/src/gl/color_formats.cpp).
The RGBA16F control costs 16 MiB at the same grid and does not reduce the
observed worst-case error; RGB9E5 costs **8 MiB**. Against the four old DXT1
pages (327,680 B), atlas payload grows 8,060,928 B / **7.6875 MiB**. Against
the two logical atlases decoded to RGBA8 (2,621,440 B), growth is 5.5 MiB.
Removing the 2,551,632 B scale stream leaves net payload growth 5,509,296 B /
**5.2541 MiB**. Allocation granularity makes net resident growth 5,574,656 B /
**5.3164 MiB** (CDRAM texture arena +7.75 MiB, user scale block removed).

VSC v3 flag 8 marks the bake. Lightmap flag 2 changes its affine fields to
source-half-UV2 -> irradiance-atlas UV. Original on-disk vertices, triangles,
material flags and live binding ownership are preserved. Upload applies the
mapping once in float32, then batches per material/atlas/state/binding. It
reuses the unused packed-normal bytes at offsets 16/20 for float32 UV2, keeping
one 24-byte stream and avoiding new half-UV repacking error. Runtime-only flag
16 prevents double mapping. The file has 242 chart records / 285 draws;
submission has **78 draws: 59 opaque/masked + 19 translucent**. Translucent
boundaries remain for correct sorting. All 106,318 source vertices and 108,887
triangles pass the canonical on-disk byte comparison.

Compiled GXP: fragment **59 -> 53 primary**, 0 secondary; **3 -> 2 total texture
reads** (one nondependent prefetch plus one explicit SMP), 1080 -> 960 B.
Vertex **12 -> 10 primary**, 0 secondary, 448 -> 380 B. Counts come from the
firmware compiler, not Cg source estimates. The fragment now fetches diffuse
and irradiance, multiplies, and applies the existing transfer/audit/alpha path.

The supplied integrated hardware baseline is 27.55 ms/frame, 8.46 ms GPU wait,
83 draws, tick 15.7 ms. A planning estimate is **23–26 ms/frame / 4–7 ms wait**;
this is not a GPU timer measurement. Fewer texture operations and varyings help,
but the larger uncompressed atlas increases traffic. A paced hardware run must
measure the saving; no console, FTP or capture was used. Proof, pixel JSON,
cameras, format comparison, memory census and compiled counts are under
`amr-data/bn-irradiance-proof/`; the sheet is `before-baked-difference.png`.

## BSP surfaces in the bake (CV)

The BSP joins the same path. Each `UModelComponent` element carries an inline
`FLightMap2D` (the two coefficient pages, both `ScaleVectors`, and the
`CoordinateScale`/`CoordinateBias` of its group inside the page) plus the model
nodes it lights; the `FVert` pool carries each vertex's lightmap group
coordinate, which lightmass writes in place of a shadow-map coordinate. The
converter maps that coordinate once with the element's affine, gives every
(binding, BSP surface) one chart, and bakes it like a component chart. This
level has 142 node bindings in 5 components and 48 BSP surface charts; the
atlas grows from 242 to 295 charts in the same single RGB9E5 page and the
submission still batches to 78 draws. No device-path or shader change.

## Scene grade from the cooked post-process volume (BU)

The last stage of the original's colour is the scene post-process. The cook
carries it in `FPostProcessSettings`; there is no colour-grading LUT anywhere in
the owned packages (`ColorGrading_LookupTable` is `None` in every WorldInfo and
volume), and `Engine.DefaultPostProcessName` names `PostProcesses.PostProcess_Default`,
a package the disc does not ship (no `.xxx`, absent from `Xbox360TOC.txt`), so
the cooked settings are the only grade that can apply. `amr_post_grade` reads
them without linking guesses:

| Source | Grade | Contains the route |
|---|---|---|
| `Chapter1_L1_P` WorldInfo_4 default | neutral (no desaturation, midtones/highlights 1, shadows 0) | yes |
| `Chapter1_L1_Doctor_Ins` WorldInfo_10 default | neutral | yes |
| `Chapter1_L1_Minge_World` WorldInfo_25 default | neutral | yes |
| `Chapter1_L1_Minge_World` PostProcessVolume_0, priority 1 | desat 0.25, mid 1.2/1.1/1.1, high 0.5/0.4/0.4, shadow 0.003/0.003/0.001, interp 8 s | no: box 46389.7 -13427.0 115585.0 .. 48841.6 -6375.3 117759.0 |
| `Chapter1_L1_Minge_World` PostProcessVolume_1, priority 1 | **desat 0.35, mid 1.25/1.25/1.15, high 0.5/0.5/1.0, shadow 0.0015/0.0005/-0.00005, interp 1.5 s** | yes: box 33218.6 1143.5 103004.5 .. 37021.7 2744.7 129203.5, 15/15 sampled poses |
| `Chapter1_L1_Minge_World` PostProcessVolume_2, priority 0 | desat 0.30, mid 1.15/1.25/1.15, high 0.6/0.7/0.9, shadow 0.0002/0.0002/-0.001, interp 1.5 s | yes, but lower priority |
| `Chapter1_L1_Roof_01`/`Roof_02` volumes | desat 0.3, one with high 0.35/0.45/0.7 (blue highlights) | no: boxes at x -134787..-113516 / -199104..-178152 |

World boxes are the volume's cooked `Brush` model (36 vertices, 12 triangles)
placed at the actor's `Location`; `PostProcessVolume.Priority` is a float in this
cook. `Minge_World` is streamed at the checkpoint (`docs/STREAMING.md`), so
PostProcessVolume_1 is the active grade from the saved pawn through the four BK
viewpoints: **one resolved state along the whole route, so no interpolation
runs**. `src/core/post_grade.h` also implements UE3's
`Scene_InterpolationDuration` blend for the transition when the camera leaves
the box (2.5 s at 60 Hz), tested but not exercised here.

The grade is a three-way colour correct plus desaturation, applied to the
**encoded** value, i.e. after the Xbox PWL transfer:

    l    = dot(c, (0.2126, 0.7152, 0.0722))
    gain = (1-l)^2 + 2l(1-l)*MidTones + l^2*HighLights
    c    = c*gain + (1-l)^2*Shadows
    c    = saturate(lerp(dot(c, L), c, 1-Desaturation))

Midtones and high lights are gains (one is above 1, none negative). The shadow
vector cannot be a gain - it is ~1e-3 and its blue term is negative - so it is
read as the black-level offset the engine adds at the dark end; that reading is
the model, not a recovered engine shader (the uber post-process shader is not in
the cook). The fragment programs carry the expansion
`gain = 1 + l*2(Mid-1) + l^2*(1-2*Mid+High)` (A = 0.5/0.5/0.3,
B = -1/-1/-0.3); `test_post_grade` pins both forms to 2e-6.

Same grade in three programs: `tex_lit_f` (level), `tex_char_f` (Alice, outfit,
children) and the unlit draws, which already go through `tex_lit_f` with the
white lightmap. `tex_f` (sky clear and the debug overlay) is deliberately left
ungraded. Compiled with the firmware compiler: fragment `tex_lit_f` 960 -> 1152 B,
53 -> 65 primary instructions; `tex_char_f` 828 -> 1036 B, 44 -> 58; texture
reads unchanged (2 and 1). No new uniform, no extra pass, no new texture.

Measured on the four BK host views (original | before | after, same bake and
camera, `amr-data/bu-proof-20261115T052009/grade-sheet.png`): whole-frame colour
distance to the reference 7.73 -> 3.21 (v1), 31.11 -> 27.84 (v2), 10.79 -> 3.92
(v3), 9.75 -> 5.96 (v4); 16-bin luminance-histogram L1 distance 0.2744 ->
0.2604, 0.3477 -> 0.3011, 0.1434 -> 0.1072, 0.3317 -> 0.3112. All eight numbers
move toward the reference. The cameras are reconstructed, so this is appearance
agreement, not a pixel bound.

Not reproduced: the dynamic tonemapper (`DynamicTonemapping_MiddleGray` 0.08,
`LuminanceScale` 8, `MinColorScale` 0.02, `MaxColorScale` 1.5, adaptation 45 in
this volume) needs an HDR target and a per-frame luminance average; bloom
(`bEnableBloom` 1, `Bloom_Scale` 0.5) needs a downsampled chain and additive
composite. A fixed-exposure tonemap would be an invented curve; both are left
out and logged in `docs/KNOWN_DIVERGENCES.md`. Cost if added later: one
full-screen pass each plus the bloom chain's 5-6 mips.

## Evaluating the graded fragments cheaper (CA)

The grade's arithmetic is unchanged; its evaluation is not. `uLmTint.w` (SRGB
diffuse), `uDirTint.w` (raw audit phase) and `uTransfer.w` (character path) are
always exactly 0 or 1 in `render.cpp`, so the unconditional-read audit return
and both SRGB branches are lerps on those words. The early return and the SRGB
branch were joining two register states: 10 primary instructions in
`tex_lit_f`, 5 in `tex_char_f`. Neither decode helper clamps its input any more
- it is a UNORM sample; the host reference keeps its clamp because tests and
diagnostics call it with unclamped values. The character transfer runs in
`half`: constants, sums and its saturate stay well inside 16 bits for an 8-bit
output, and the compiler pairs them for 5 instructions. The grade itself stays
float32 in both programs.

Compiled with the firmware compiler: `tex_lit_f` 1152 -> 1064 B, **65 -> 54**
primary instructions; `tex_char_f` 1036 -> 940 B, **58 -> 46**; texture reads
unchanged (2 and 1), no new parameter, uniform, pass or texture. The level
program's chain is float-identical to the previous form on a dense
(diffuse x multiplier) grid; the character chain's fp16 transfer differs by at
most 1 code unit. On the four BK host views at 960x544 that is 44-196 pixels
per view changed by 1/255 and nothing else, i.e. character pixels only. All 900
gameplay bit rows match `console-att8-73707eb`. These are host measurements;
GXM output rounding remains a hardware qualification limit.

## PC SM3 resolve correction (CX)

This section supersedes BU/CD's **post-mode** polynomial grade. The historical
`fragment` / `fragment_lean` paths remain comparison controls. `post` now uses
an analytically recovered, zero-bloom/DOF specialization of the installed PC
SM3 uber resolve, not the previous estimated three-way gain. It is still a
bounded approximation of the complete PC frame, not a colour-match acceptance.

Reproduction/evidence (outside git): `amr-data/cx-proof-20261115T201822/`.
`inspect_pc.py` walks length-prefixed SM3 token streams, validates END and
extracts CTAB register bindings. It decoded 212 global and 45,890 material-cache
programs from the owner's Steam install without running or modifying it.
`analyse_cache.py` resolves material shader type FNames at bytecode offset-34.
Global offsets: gamma-only 0xaa86; dynamic exposure 0x170de; uber gamma 0x190c8;
uber blend 0x194bd; screen copy 0x29687. Full disassemblies stay outside git.

The textured flat-normal directional family samples two **unsigned** pages,
multiplies each by its LightMapScale, dots the directional RGB with (1/3)*RGB1,
and multiplies colour, intensity and diffuse. There is no coefficient squaring,
2x exposure or signed remap. Other normal-mapped variants square RNM projections.
The simple family samples one page times its scale. Neither bytecode nor CTAB
contains D3DSAMP_SRGBTEXTURE state: sampler colour-space state and the exact
corridor material GUID -> active draw mapping were **not** captured. Thus this
is family-level evidence, not proof of the active draw or PC texture filtering.
Our source-cook SRGB flags, VSC/RGB9E5 bake, diffuse transfer and mesh shaders
are unchanged. Regenerated scene, irradiance and probes equal CV byte-for-byte.

PC uber blend first computes `T = 1-exp2(-1.7*C)`; the blurred input contributes
`4*blur.rgb`, normalized with `4*blur.a` and the DOF weight (minimum .05).
With blur=0 and DOF weight=1 this is exactly T. Then:

    Q = pow(max(abs(saturate(T-Shadows)/HighLights),1e-6),MidTones)
    D = Q*(1-Desaturation) + dot(Q,(.3,.59,.11))*Desaturation
    output = pow(max(saturate(D*GammaColorScale+GammaOverlay),1e-6),InverseGamma)

The shader contains both power stages, not a gain polynomial. The original
Xenos CPU binding functions `sub_8244E5E8`, `sub_8244E6C0`, `sub_82450730` and
`sub_82451608` independently establish reciprocal highlights, raw midtones and
(.3,.59,.11) desaturation weights. No recompiled source is reproduced here.
The PC CPU .text is protected in the installed Steam executable; live constants
were not read. Neutral overlay/colour-scale and exposure=1 are explicit limits.
Dynamic exposure bytecode is `C*clamp(MiddleGray/max(adaptedLuminance,1e-4),min,max)`;
its adapted luminance is unavailable. The screen-copy shader is one texture
fetch, with no additional shader-side gamma/tonemap operation.

Our RGBA8 scene still stores the old PWL-encoded value (and clips HDR above 1).
The post quad undoes that storage transfer, then evaluates the equations above;
it does not add a second display gamma to already encoded lighting. Blending
and upscale still happen in that encoded target; this is not a linear HDR
pipeline. Bloom, adaptation, normal/specular materials and source-cook differences
remain outside this correction. Legacy fragment/off modes are unchanged.

`run.cfg display_gamma 1..4` (finite, default **2.2**) controls post only; use
`display_gamma 3.2752` for the current PC profile. Host equivalent:
`amr_meshes ... --grade-mode post --display-gamma 3.2752`. The saved PC
GameConfig_PC.CFG float at offset48 is 3.27519989; BK/BN GameConfig.CFG stores
2.20000005 there (big endian). Alice's own get/setGammaConfig and ExecGammaConfig
script sends that value through the viewport's Gamma console command; the ini
DisplayGamma=2.2 alone therefore does not establish the saved setting.
For the same final linear input, changing 2.2 -> 3.2752 maps output x to
`x^(2.2/3.2752)`: code values 3/6/20 become about 13/21/46. This is a major
part of the PC/Mac comparison, not evidence of a uniform lightmap multiplier.
An ignored OS gamma ramp cannot undo gamma already executed in a pixel shader.
[Microsoft's gamma-ramp contract](https://learn.microsoft.com/en-us/windows/win32/api/d3d9helper/nf-d3d9helper-idirect3ddevice9-setgammaramp)
is screen-wide even when windowed; actual D3DMetal/ramp/capture behaviour was
not measured. No finite all-capture bound or Wine-specific correction is claimed.

Compiled firmware post quad: **424 -> 808 B, 13 -> 43 primary instructions**,
zero secondary, one texture read. Lit/character post fragments stay **872/756 B,
42/35 instructions, 2/1 reads**. No extra pass, target, atlas or vertex stream.
The uniform is reserved after binding the post program and before its draw;
the overlay stays outside post. Trace covers ownership and invalid gamma values.
GPU cost at the coordinator's ~18ms baseline is unmeasured: +30 full-screen
instructions must be timed before accepting the device performance budget.

## Encoding of the Mirror's Edge light maps

Both kinds of cooked light map hold gamma encoded samples. The vertex shader
decodes the packed vertex colours with a power of 2.2. The pixel shader has no
such step for the atlas planes, and its bytecode alone suggests linear storage.
The decode is in the sampler: the running PC game was asked for the state of
each `LightMapTextures` sampler during five frames of the Flight office, and
all 2,844 bindings had `D3DSAMP_SRGBTEXTURE` set. The planes do not serialise
`SRGB`, so they keep the default of `Texture`, which is true.

`me::atlas_sample` applies the sRGB curve before the planes are summed. Without
it a wall in shade received three to six times its light, while a bright one
stayed close to the PC image.

## Emissive terms and haze cards of the chapter scenes

A lit material with an `EmissiveColor` draws `D * light + E`. The renderer has
one texture and one light, so `me_sp01_cook` bakes a texture `T` and a scalar
`e`, and adds `e` to the irradiance chart (or vertex light) of that surface:
`T * (light + e)`. `e` is `mean(E) / mean(D)`, raised when `T` would pass one.
`T` is solved for a light of 0.5, so the result is exact there, and exact under
any light when `E` has the hue of `D`. A mesh whose sections need different
values of `e` gets a chart for each of them. `materials.tsv` shows
`emission=<e>`; `diagnostic=unbaked-emission` marks a mesh without a usable
chart, which keeps its base colour alone. Emissive graphs that need time or the
frame are still left out.

`I_Light.LightMaterials` holds cards that multiply the frame by a function of
their depth, `max(a * depth + b, 1)`: they brighten the city behind the windows
and never darken it. `graph::depth_gain` evaluates the graph and accepts
nothing else. The scene stores the slope and the start of the gain, and
`tex_haze_v/f` draw it with a `DST_COLOR, ONE` blend. The gain is encoded with
an exponent of 1/2.2 because the target holds encoded colour; the target clamps
the added part at one, which is a linear gain of about 4.6.
