# Shaders

Two Cg program pairs draw the level:

| file | stage | interface |
| --- | --- | --- |
| `tex_v.cg` | vertex | `aPosition` (F32x3), `aTexcoord` (F16x2), `wvp` (F32x4x4) |
| `tex_lit_v.cg` | vertex | the same plus `aLightmap` (F16x2) |
| `tex_vc_v.cg` | vertex | `tex_v` plus `aColor` (U8Nx4), used by the optional vertex-colour path |
| `tex_f.cg` | fragment | `vTexcoord`, `vColor`, `tex` (sampler2D), `uTint` (F32x4), alpha test at 0.5 |
| `tex_lit_f.cg` | fragment | the same plus `vLightmap`, `texLm` (sampler2D) and `uLmTint` (F32x4) |
| `tex_char_v.cg` | vertex | `tex_v` plus `aNormal` (U8Nx4 at offset 16), `uAmbient`/`uCharDir` (F32x4): per-vertex half-Lambert wrap light |
| `tex_char_f.cg` | fragment | `tex_f` plus `uTransfer` (F32x4, `.w` = SRGB flag) and the level pass's Xbox PWL transfer |
| `tex_haze_v.cg` | vertex | `aPosition`, `wvp`, `uGain` (F32x2: slope, start): linear gain of a haze card at the depth of the vertex |
| `tex_haze_f.cg` | fragment | the same gain, encoded for the frame; blended with DST_COLOR, ONE so that a card can only brighten |
| `tex_beam_v.cg` | vertex | `aPosition`, `aRoom`, `aFrame`, `aWalls` (packed by the cook, `src/core/me_beam.h`), `wvp`, `uCamera` (eye, units of a full room byte) |
| `tex_beam_f.cg` | fragment | cone of light: `tex` (g = along the beam, a = round spot), `uLight` (colour times exposure), `uFade` |
| `tex_beam_plane_f.cg` | fragment | masked planes after `tex_beam_noise_v` in card mode, fixed side mask in green, noise in alpha, `uLight.w` selects two scrolling reads |
| `tex_beam_noise_v.cg` | vertex | shaft or card of light: the inputs of `tex_beam_v` plus `uFade`, `uScroll`, `uGain` |
| `tex_beam_noise_f.cg` | fragment | the same, after `tex_beam_noise_v`: moving noise in `tex`, `uLight` (colour times exposure) |
| `tex_beam_slow_f.cg`, `tex_beam_noise_slow_f.cg` | fragment | the first programs of cones and shafts, both after `tex_beam_v`; only `beam_slow.flag` loads them |
| `tex_add_f.cg` | fragment | additive surface with a baked colour, and the red of a weapon, after `tex_v`: `tex`, `uLight` |
| `tex_waves_f.cg` | fragment | additive surface that multiplies two sliding copies of its picture, after `tex_v`: `tex`, `uLight`, `uFirst`, `uSecond` (F32x4: tiles, place) |
| `tex_flare_v.cg` | vertex | flares of the lens: `aPosition` (F32x3), `aTexcoord` (two places), `aLight`, `wvp` |
| `tex_mirror_f.cg` | fragment | what a mirror adds to its surface, after `tex_lit_v`: `tex` (the factor), `texLm`, `mirror` (the picture), `uLight`, `uPixel`; reads the frame, created as `tex_add_f` |
| `tex_flare_f.cg`, `tex_flare_two_f.cg` | fragment | one picture, or two that are multiplied: `tex`, `other`; read the frame, created as `tex_add_f` |
| `tex_reflection_v.cg` | vertex | `tex_lit_v` with the eye mirrored in the frame of the surface: `aTurn` (S8N, stream 1), `uEye` |
| `tex_reflection_f.cg` | fragment | `tex_lit_f_nograde` with the light of a cube: `texSky`, `uMirrorAt`, `uMirrorBy`, `uSkyMean`, `uOpacity` (`src/vita/mirror_file.h`). The tool specializes linear atlas, sRGB atlas and vertex lighting for sampled or Fresnel alpha |
| `ui_column_f.cg` | fragment | the columns of the menus, after `tex_vc_v`: three masks, `uEdges`, `uField`, `uSelect`, `uStick` |
| `ui_veil_f.cg` | fragment | the pale game behind the pause, after `tex_v`: reads the frame (`FRAGCOLOR`), created as `tex_add_f` |

The beams, `tex_add_f` and `tex_waves_f` read the frame (`FRAGCOLOR`), add linear light and encode the sum. They write the format
of the frame themselves, so they are created with `SCE_GXM_OUTPUT_REGISTER_FORMAT_DECLARED` and no blend
info. The compiler accepts them only with its extensions, see `shaders/tool/main.c`.

The lit pair samples diffuse plus both coefficient atlases in one draw.
Cooked colour and direction/3 scales arrive as float32 TEXCOORD2/3 varyings
from a second vertex stream. `uLmTint.w` is the diffuse SRGB flag and
`uDirTint.w` enables the normal transfer path (zero selects raw audit output).
`texDir` is the third sampler. Both atlases are bilinear linear UNORM.
The arbitrary 2x exposure and shadow floor are gone; see
[LIGHTING.md](../docs/LIGHTING.md) for the Xbox PWL transfer constants,
provenance, reconstruction, compile cost and remaining fidelity limits.

## The GXP files

`tex_v.gxp`, `tex_vc_v.gxp`, `tex_f.gxp`, `tex_lit_v.gxp` and `tex_lit_f.gxp`
are the compiled programs the app loads (packed into the VPK under `shaders/`,
also accepted from `ux0:data/amr/shaders/`). They are not built by `psp2cgc`:
that compiler is not installed on the build machine and is not redistributed
here. They are compiled **offline, once**, with the PS Vita firmware's own Cg
compiler (`SceShaccCg`, version SDK 3.0.0, shacc r13225, sys r85995) through
VitaShaRK, using `shaders/tool/`:

    VITASDK=/Users/anezium/vitasdk
    cmake -S shaders/tool -B /tmp/amr-shadertool -G Ninja -DCMAKE_BUILD_TYPE=Release
    cmake --build /tmp/amr-shadertool
    # install /tmp/amr-shadertool/amr_shadertool.vpk as AMRV00002 in Vita3K and run it
    # then copy ux0:data/amr/shaders/*.gxp back into this folder

The tool is a normal Vita app: it loads `libshacccg.suprx`, calls
`shark_compile_shader` for each `.cg` file shipped in the VPK under
`shaders/`, and writes the resulting GXP images to `ux0:data/amr/shaders/`. The
same tool runs on a console that has `libshacccg.suprx` installed. It is a
development tool only; the level app never compiles shaders at runtime.

Provenance: the GXP images were produced from the `.cg` sources in this folder
by that tool on 2026-11-14; `ui_column_f` and `ui_veil_f` on 2026-12-24, the five `*_lamp_*`, `tex_waves_f` and `tex_mirror_f` on 2026-12-25, in
Vita3K, with `tex_add_f` compiled in the same runs as a control: the same bytes. Building the tool again with the same compiler
reproduces the same bytes (checked twice; the compile is deterministic). No
third-party shader binary is included.

The `tex_reflection` vertex program and six fragment programs were compiled with the same tool in
Vita3K on 2026-12-26. `compile_reflections` prepends the `VERTEX_LIGHT`, `SRGB` and `FRESNEL`
defines to the same fragment source. The program names use `_srgb` or `_vc` for the lighting
and `_fresnel` for angle-dependent alpha. The plain `tex_reflection_f` uses a linear atlas and
sampled alpha.

The six fragments were rebuilt with the same compiler on 2026-12-27. The two projection
coordinates use a vector multiply-add with signs +1 and -1. Explicit half at the BC1
sample produces the same GXP as implicit conversion. The square and mean subtraction
stay in float. See the [instruction counts and pixel comparison](../docs/engine/perf-streamed-reflections.md).

## Regenerating

Changing a `.cg` file requires running the tool again and replacing the GXP
files. The app logs the size of each program and whether discard is used, so a
stale image is visible in `amr.log`:

    render: shader tex_v      360 B, discard no
    render: shader tex_f      428 B, discard yes
    render: shader tex_lit_v  396 B, discard no
    render: shader tex_lit_f  520 B, discard yes
    render: shader tex_vc_v   384 B, discard no

The fragment programs are patched into variants at start-up: blending disabled
(opaque and masked), source-alpha blending (translucent), additive and
modulate. The alpha test is inside the program, so masked materials cut out in
every variant.

## Material alpha contract (renderer audit)

`uAlphaCutoff` is 0.5 for masked materials and the font, -1 for opaque and
blended materials. Diffuse alpha can carry non-opacity data on opaque surfaces;
it must not punch holes in those draws. Both fragment GXP files were regenerated
with the existing firmware compiler in a private emulator copy; new sizes are
456 (`tex_f`) and 568 (`tex_lit_f`) bytes. Deploy both together with the binary;
a stale shader now fails parameter validation instead of silently running.

## BN directional shader

`tex_lit_f.gxp` is now 1296 bytes, regenerated with the same SDK3.0.0/shacc
r13225 compiler in a private emulator (host only). The new texDir/uDirTint
parameters are required at load, so the old 568-byte image fails validation.
Deploy it with the executable and regenerate the VSC to preserve all 77
cooked directional scale states. Other GXP images are unchanged.

## BS character pair

`tex_char_v.gxp` (652 B, 28 primary instructions) and `tex_char_f.gxp` (828 B,
44 primary instructions, one texture read) light Alice, the outfit and the
placed skeletal actors from the baked-irradiance probe grid: the vertex program
evaluates the instance's ambient plus one dominant direction on the packed
normal, the fragment applies the level's transfer to SRGB diffuse. They are
linked as one pair (the fragment is patched into opaque and source-alpha
variants only). Compile them with the same tool and deploy both with the
executable; the character pass fails parameter validation without them.
See docs/NPC.md "Character light".

Since the light of the characters (docs/engine/rule-character-light.md) `tex_char_v.gxp` has 760 B and 32 primary
instructions (24 before the second light). It takes `uAmbient`, `uCharDir`, `uCharLamp`, `uGround`, `uSky` and `uUp`, and shows
`uAmbient + uCharLamp * max(n.uCharDir, uCharDir.w) + uGround * saturate(uUp.w - n.uUp) + uSky * saturate(uUp.w + n.uUp)`. With -1 in `uCharDir.w` that is the half-Lambert of before. The
varying ends at 1, so the renderer scales a brighter light down and gives the factor to `uTint`. Deploy it with the
executable, which refuses an image without one of them.

## BN cost follow-up

The current lit fragment is 1080 B (59 primary / 0 secondary instructions),
and the lit vertex is 448 B (12 / 0). Regenerate/deploy both lit GXPs together.
The source uses bounded continuous PWL max/min expressions; the four BK host
views differ by at most one RGB code per channel. See LIGHTING.md's Cost section
for precision, batching, texture-read counts and hardware qualification limits.

## BU scene grade

`tex_lit_f.gxp` (1152 B, 65 primary instructions) and `tex_char_f.gxp` (1036 B,
58) now end with the level's cooked three-way scene grade: desaturation 0.35,
midtones 1.25/1.25/1.15, high lights 0.5/0.5/1.0 and a ~1e-3 shadow offset from
`Chapter1_L1_Minge_World.PostProcessVolume_1`, applied to the encoded value after
the PWL transfer. The constants are literals, so no new parameter or uniform is
read at start-up; the reference implementation is `src/core/post_grade.h` and the
evidence is in [LIGHTING.md](../docs/LIGHTING.md). Redeploy both GXPs together;
their texture reads (2 and 1) are unchanged.

## CA shader diet

The graded pair is now `tex_lit_f.gxp` 1064 B (54 primary / 0 secondary) and
`tex_char_f.gxp` 940 B (46 / 0); texture reads stay at 2 and 1. The arithmetic
is unchanged - only how it is evaluated is. Three flags are exactly 0 or 1
(`uLmTint.w` SRGB diffuse, `uDirTint.w` raw audit phase, `uTransfer.w` on the
character path), so the raw-audit early return and both SRGB branches became
lerps: the level program saves 10 instructions for the two register-state joins
and 1 for a clamp its UNORM input never needs, the character program 5 and 2.
The character transfer additionally runs in `half` (constants, sums and its
saturate are 16-bit-safe at an 8-bit output), which the compiler pairs for 5.
`uTint`, every constant and the draw/parameter contract are untouched, so this
is a GXP-only redeploy. The four BK host views change by at most one code unit
on 44-196 pixels per view (characters only). See REPORT-CA.md.

## CD grade modes (hardware selection pending)

`run.cfg` accepts `grade_mode fragment` (unchanged default), `fragment_lean`,
`post`, or `off`. Legacy `grade 0` overrides the selection and retains the exact
historical pre-grade binaries. Invalid modes retain the preceding selection.
Deploy the executable and all five additional GXPs together; the offline tool
now compiles them. `amr_meshes --grade-mode MODE` supplies a host measurement
model, not a firmware rasterizer. Its fp16 model rounds scalar operations and
cannot reproduce every fused instruction or GXM blend rounding.

`fragment_lean` preserves the pre-CA conditional transfer evaluation to reduce
live temporaries, then uses a half-precision Horner grade after the encode.
It trades instructions for allocation: lit PA/SA/temp 6/42/5, 64 instructions;
character 8/34/1, 57 instructions. The CA-allocation alternative (53/44
instructions, 8/2 temporaries) is retained in the external proof directory.
This is an allocation candidate, not a measured speedup.

`post` uses CA transfer-only programs (lit 6/34/8, 42 instructions; character
8/26/4, 35) and `grade_post_f` (2/8/5, 13). It uses the existing upscale quad
below scale1, and a scene target plus one quad at scale1. The overlay follows
post at display resolution. At 960x544 an uncompressed RGBA8 scene store plus
read adds 4,177,920 bytes/frame over the direct path (125.3 MB/s at 30 fps),
excluding depth/texture-cache effects. Reduced-scale post adds no pass or
image traffic over the existing reduced-scale path. Scene colour/depth/stencil
and the extra pipeline are released at shutdown.

The grade still follows each fragment's PWL encode, but now follows blending
and (below scale1) bilinear interpolation. These operations do not commute:
G(alpha*A+(1-alpha)*B) differs from alpha*G(A)+(1-alpha)*G(B).
A black/white half-alpha counterexample is pinned by a unit test. Host blended
pixels exceed the requested 2/255 bound; post is experimental and does not
meet that acceptance criterion. It also grades the formerly ungraded sky/raw
audit output; run performance arms with audit off. Preserving arbitrary
blended pixels would require retaining fragment grading or additional state.

`tools/inspect_grade_gxp.py shaders/*.gxp` dumps register allocation, spills,
literal counts and the exact ordered instruction words. Historical BU adds
12 literal constants and 12 secondary attributes to each fragment, with no
spills or new texture dependencies; CA increases temporaries while removing
branches. Register allocation is a stronger hypothesis than instruction count,
but no numeric SGX543MP4 occupancy threshold or causal GPU timing is claimed.

## CX PC resolve

`grade_mode post` now uses the PC SM3 zero-bloom/DOF resolve recovered from the
owned install, including its tone, levels, power grade and final display gamma.
The quad is 808 B / 43 primary instructions / one read; lit/character post
programs are unchanged. Deploy the new `grade_post_f.gxp` with its executable:
`uInverseDisplayGamma` is required. `run.cfg display_gamma` defaults to 2.2;
3.2752 is the current PC profile control. Legacy fragment/lean/off paths retain
the historical model. See LIGHTING.md's CX section for the encoded RGBA8
storage/quantization, uncaptured exposure/bloom and hardware cost limitations.

## Opt-in opaque HSR

`hsr_opaque 1` uses the nine `*_opaque.cg/.gxp` variants; they differ only by
removing alpha rejection. The firmware compiler removes the unused cutoff
uniform. Opaque and blended draws use those variants, while masked materials
and the font keep the original programs. Default is 0 pending a console A/B.
The offline tool packages/compiles all nine and logs the actual discard flag.
See [OPAQUE_HSR.md](../docs/OPAQUE_HSR.md) for sizes, instructions, state,
class/coverage census, image-parity limits and coordinator-only session kits.

## Experimental post processing

`uber_post.flag` enables the merged light pass and direct swizzled colour table at native scene resolution.
It also selects cheap effects, the last table, depth storage only for readers and no mid-scene flush.
Each effect still uses its own enable flag. Remove `uber_post.flag` to return to the individual switches.

Run `python3 tools/uber_shaders.py` from the repository root before rebuilding the offline compiler.
It writes the Cg sources and `shaders/tool/uber.inc`. Copy the compiled `light_uber_240_*.gxp` and
`uber_*.gxp` back into `shaders/` with the matching sources. The application packages both sets.

For a console comparison record the same camera path with and without the flag using `gpu_measure.flag`.
With bloom, the usual sequence is `world`, `cheap_glow`, `cheap_blur`, `light_uber_240`, `last`.
The frame can also include secondary views, particles or lens effects. A haze outside the mesh's range
retains separate passes. Check the sky boundary, wide veils and transitions into fog, flash, scope and
long falls. The fall blends the scene samples before grading, so expect differences near high contrast edges.
Hit, speed, fade and death keep their specialized final programs and overlays.
