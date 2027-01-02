# SP00 material and HUD handoff (GOG 41238)

Host measurements only. The reference is `bd2aeb2`, not the earlier 2601-instance
qualification. No new hardware frame, timing or gameplay result is implied.

## Reproduction

From the isolated repository, Ubuntu 24.04, with the existing `game`, `plain`,
`deps` and full `sp00-vtex` inputs. The scene destination must not already exist.

```sh
D=/mnt/e/PSVita/Mirrors-Edge/MirrorsEdge-Data
B="$D/wt-vis-hud-build"
S="$D/wt-vis-hud-out/sp00"
mkdir -p "$D/wt-vis-hud-out"
cmake -S . -B "$B" -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_PREFIX_PATH="$D/deps/usr" -DCMAKE_CXX_FLAGS="-I$D/deps/usr/include"
cmake --build "$B" -j 8 --target me_cook_scene amr_scene_lod_build amr_unit_tests
"$B/me_cook_scene" "$D" "$D/sp00-vtex" "$S"
"$B/amr_scene_lod_build" "$S/SP00.vsc" "$S/source-map.csv" "$S/SP00.vsc.vsl"
(cd "$B" && ME_DATA_ROOT="$D" ME_SCENE_DIR="$S" ./amr_unit_tests)
```

1136 cases, zero failures with both variables set. Without them the private
data checks are opt-in; the synthetic HUD tests still run. VSL readback:
6 levels, 20110 clusters, 846 far groups, 736039/508135/436921 triangles.
Regenerate VSL with the new VSC. The CMake collision revision hashes core
sources: regenerate ALC3 in the final integrated build, not from this branch.

## Cutouts

The PC `BlendMode` byte enum is Opaque=0, Masked=1, Translucent=2, Additive=3,
Modulate=4, then MAX. There is no SoftMasked entry on this build. Inherited
`TwoSided` and `bIsMasked` bools were read correctly. The missing information
was the connected `FExpressionInput` and its integer `Mask`/`MaskR/G/B/A`
selectors, not a DXT decoder problem.

* `M_TestFence_01` in Tutorial_p and Tutorial_Art has BlendMode=2,
  TwoSided=0, bIsMasked=0 and **Opacity**, not OpacityMask. Its colour and
  opacity lerps use the same `clamp(PixelDepth * .0015 - .7)` and UV0 at
  30x and 15x. Colour comes from `T_WireFence_01_D` (DXT1, all alpha 255).
  Opacity selects **green** from `T_WireFence_01_A` (sRGB DXT5). For the
  single-sampler renderer we bake the near pair as a two-sided, depth-writing
  cutout. This is a platform approximation, not a claim that the PC uses
  alpha testing. The far fade and very small mip coverage can differ.
* The cook reads the selected channel, linearizes sRGB colour channels only,
  maps the clip point to the fixed 0.5 test and emits explicit BC2/DXT3
  alpha (4 bits/texel). Both wire VTX1 files read back **3263/16384** texels
  passing at mip 0. Copying raw BC3 alpha would give 3426. Direct alpha
  sources retain their compressed bytes; the existing renderer still uses
  its fixed threshold on those. `M_RazorWire_01` is already masked and
  two-sided; the interior fence uses UV1. `M_FenceMetal_01` is the opaque
  frame. Barbed wire and glass remain translucent.
* Six material paths (14 VSC slots, 259 draws) get packed mask inputs:
  wire fence 117, tube connections 54, rooftop clusters 41, backdrop
  clusters 36, canal debris 7, fan grid 4. Only the wire path changes blend
  class. This is not a general evaluator for animated or procedural masks.

| Metric | Reference | New |
|---|---:|---:|
| Masked paths / slots / draws | 41 / 74 / 656 | 42 / 77 / 773 |
| Translucent / two-sided draws | 384 / 97 | 267 / 214 |
| Textured draws / total | 3400 / 3419 | 3401 / 3419 |
| Batches after readback | 957 | 846 |
| VTX1 count / arena bytes | 284 / 41457312 | 286 / 42527680 |

The older report counted 20 untextured draws; the current placement set
starts at 19. `M_PlazaWallDetails_01` actually samples its matching `_C` on
UV1; the old name filter rejected "Details". The other 18 are not missing
diffuse parameter aliases: 10+3 brick draws use constants, tint, a stripe
mask and reflections; one cable uses vector parameters; one crane glass
and two `BlankBsp` draws use constant opacity; one has no material. They
still lack a 2D albedo; no normal or mask was substituted to improve counts.

## Outdoor highlights

`Tutorial_p` WorldInfo has low/high 0.5/1.5, manual 1, shadows 0,
midtones/highlights 1 and desaturation 0. The existing outdoor gain is 0.25.
SM3 cache base pass at `0xb0cbf0` multiplies the atlas taps by their scales and
1/3 for a flat normal. The taps are already linear there: the planes are stored
in sRGB and the sampler decodes them (see `LIGHTING.md`). The histogram below
predates that decode.

`M_C_RooftopsMat_01` selects UV1, not the UV0 chart. Its enabled dirt branch
is `lerp(base, dirt, dirt.a * (1 - mask.g))`, with tilings 1, 2 and 1/8.
The cook validates the graph and bakes one shared 1024-square BC1 repeat
with mips. It does not darken the sky, unrelated materials or the post LUT.

`me_sp00_roof_irradiance_and_display_histogram` samples horizontal triangles
at 16-unit spacing using mip-zero bilinear albedo/Beast, exposed PWL UNORM8
and `PostLut::build_me` at gamma 2.2. Counts require all three channels.

| Roof / Z | Samples | >225 before / after | >249 before / after |
|---|---:|---:|---:|
| StaticMeshActor_162 / 5760 | 11552 | 1496 / 1318 | 0 / 0 |
| StaticMeshActor_172 / 4224 | 16696 | 3440 / 3269 | 0 / 0 |

No sampled point saturated all three channels at the first target. This is
a **surface histogram**, not a view with visibility, blending, hardware
sampling or scan-out. It does not reproduce the 12.18%/18.69% white pixels
in the archived J2b frames. The device discrepancy remains open; compare
pre/post targets at the same camera before adjusting gain. The baseline
host pixel probe at (480,500) hits roof charts 143 and 156, with bilinear
linear irradiance (2.738,2.560,2.403) and (3.195,2.891,2.625).

## HUD integration

`MeHud` copies the relevant sections, not the VM or the entire config.
For a runtime booted in French:

```cpp
amr::MeHud hud(runtime.config, amr::MeHudLanguage::FRA);
amr::ConfigDb english;
std::string why;
if (amr::load_pc_config(game_root, "INT", &english, &why))
    hud.load_catalog(english, amr::MeHudLanguage::INT);
hud.main_menu(sp01_available);
// After the host accepts StartSP00 and finishes level startup:
hud.enter_game();
hud.prompt("FirstJump"); // until clear_prompt(), or supply milliseconds
hud.voice("A_VO_SP00_Opening_1_1_Merc_", sound_duration_ms);
hud.set_progress(objective, checkpoint);
```

* `game_root` is the `game` directory. Load the other catalog once, then
  release its ConfigDb. Only a loaded language can be selected. Switching
  refreshes active localized keys at the current sound offset. Objective
  and checkpoint are caller-provided display strings.
* Feed pressed edges to `press(MeHudKey)`. Start pauses; Up/Down wrap;
  Cross confirms; Circle/Start resumes. Left/Right or Cross toggles
  language on its row. Dispatch the returned `MeHudAction` in the host.
  Checkpoint, restart, quit and map requests leave the overlay in place
  until the host accepts them and calls `enter_game()` or `main_menu()`.
* `tick(elapsed_ms)` uses simulation time and freezes in menus. `voice`
  uses real `A_VO_SP00` SoundNodeWave cue offsets, including empty cues;
  `caption` reads `Subtitles` keys. `state()` exposes remaining times.
  `set_reticle(MeHudState::Reticle::Off)` hides the centre dot.
* `draw(reused_vector)` emits ordered, straight-alpha `0xRRGGBBAA` spans
  in 960x544 coordinates. Batch after the scene post pass. The bitmap face
  folds case, preserves French accents and wraps UTF-8 by code point.
  There is no Scaleform dependency or automatic `me_main`/Kismet wiring.
* Default prompt layout: L jump, R crouch, Cross use, Circle look at,
  Square action, Triangle switch, D-pad left/right reaction/turn, Select
  objectives. These are **labels**, not a patch to the input driver.
  Keep `MeHud::button` aligned with the final controller map.
