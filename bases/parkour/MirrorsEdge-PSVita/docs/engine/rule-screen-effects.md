---
title: The rifle controls its own scope independently of optional screen effects
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [01a1d61d, 18231ba9, d0014b31f]
files: [src/core/me_hud.cpp, src/core/me_hud.h, src/vita/render.cpp, src/vita/render.h, src/vita/scene_app.cpp, src/core/me_fade.cpp, src/core/me_fade.h, src/core/me_world.cpp, src/vita/post_lut.h, src/vita/added_light.h, src/vita/fall_picture.h, src/vita/render_cheap.cpp, src/vita/render_light.cpp, src/vita/render_over.cpp, shaders/charged_f.cg, shaders/over_fall_f.cg, shaders/over_fall_light_f.cg, shaders/over_scope_f.cg, tools/me_cook_ui.cpp]
games: [Mirror's Edge]
---
## Problem
On the PC the slow time turns the picture blue, a flash says that it is full again, the picture swims in a long fall, and the
rifle has a round black scope. In chapters 4 and 9 a scene holds the blur of speed in one direction. Ours showed none of it.

## Cause
The scripts of the display look their effects up by name in the chain of the player (`TdHudEffectManager.StartUp`, and the
rifle in `InitiateScopeEffect`). Our chain did not have these names, so the scripts drove nothing, and nothing drew them.

## Change
The weapon looks up `ScopeEffect` in the player's chain with either setting of `screen_effects.flag`. The flag still controls
slow time, the flash, the long fall and the blur of a scene. The scripts drive the effects as follows.
- **Slow time**: the scene times (1, 1.2, 1.75), as strongly as the time is slow, before the colour curves. It goes into the
  colour table. The exposure is measured after it, as on the PC, which measures inside its tone mapping (0x012d64e0 calls 0x012d37e0).
- **Flash of a full slow time**, 1.5 s: a spot in the middle and a blue glow toward the edges, stronger over what is bright. One
  more step in the 240x136 picture of light (`ChargedTerms`). Requires the cheap passes, enabled by default.
  `effects_cheap_off.flag` disables them unless `uber_post.flag` is set.
- **Long fall**, above 2000 units in a second: a copy of the picture, pulled to the upper left by two slow clouds and mixed in as
  strongly as she is fast. The clouds are so wide that the processor makes them at the corners of a grid of 48x27
  (`FallTerms`). One draw over the finished picture.
- **Scope**: the finished picture times one number for each place. `me_cook_ui` writes `ui/scope.fx`: the texture with the round
  border of the material in it. One draw, one read.
- **Blur of a scene**: `ActivateForcedMotionBlur` writes direction and strength into the `TdMotionBlurPostProcess` of the chain,
  and `MeSpeedBlur` takes them. Needs `speed_blur.flag`.

Nothing to draw: the material of the explosion copies the picture, and no script and no code starts the laser and the second
flash. The pale picture behind a menu is in `ui_veil_f`.

## Why it is safe
With optional effects off the renderer waits for the first scope request before loading its picture and program. A visible
scope suppresses the ordinary reticle. If the picture or shader is unavailable the HUD supplies a centre mark only while
the weapon requests the sight. This leaves the profile setting alone. The fallback is a port accommodation.

## Proof
- `me_transfer_slow_time_is_in_the_colour_table`: 0.905 of 255 from the curve; without the effect the table is the same bit for bit.
- `me_transfer_flash_of_a_full_slow_time`: 0.0000 of 255 from the graph of the material, each pixel of the small picture.
- `me_transfer_long_fall_pulls_the_picture`: 0.00002 of the screen from the graph, with the clouds of the game
  (`ME_TASER_FX`). Between two corners of the grid the picture is at most 3.6 pixels of 960 away; a grid of 32x16 was 6.7.
- `me_slow_time_and_its_flash_reach_the_picture`, with the scripts of the game: the flash is whole for 0.51 s and shows for 1.51 s (0.5 and
  1.5 in the settings), the slow time gives its three factors at two speeds, a scene holds and lets go the blur, a long fall
  gives 0.483 after a second and 0.990 after three, and the M95 finds its scope.
- `me_convoy_stops_at_the_second_hit` picks up the rifle and checks the scope in live telemetry before and after the zoom.
  The original default narrowed the field of view and scored two hits but showed no scope. The script case checks the
  zoom transition with both settings. `me_hud_bitmap_reticle_accents_and_wrapping` checks the missing-picture fallback.
- No picture of the PC with these effects was compared.

## Gain
A picture nearer to the PC. Cost on the graphics chip while it shows, COMPUTED at 0.13 ms for an instruction on the full
screen: slow time 0, flash 0.2 ms, long fall 1.4 ms (1.7 ms with added light), scope 0.13 ms. Memory with the key on: 128 KB for the
flash, 58 KB for the grid, 256 KB for the scope. With the key off the scope still uses its memory after first use.

## Limits and reuse
- Not run on a console. The time of the processor for the 1372 corners of the grid is not measured.
- The long fall costs more than 1 ms: the owner decides with the console figure.
- The table also tints the light that is added to the scene, so a flash during the slow time would be too blue. The slow time
  empties the bar, and the flash comes when it is full: the two do not meet.
- The slow time also blurs near and far with the lens: that is `hit_pictures.flag`.
- In a fade or in the picture of a death the long fall is left out: both cover it.
- While a hit shows, the copy of a long fall has no haze and no fog.
- The grid of the long fall is filled by the processor in each frame of the fall. At the end of a fall boot.log says
  `render: long fall, N frames, grid X us each, Y at most`. No console figure yet.
  `tools/routes/edge-long-fall.route` makes three such falls, 60 frames each over 2000 units in a second on the host.
