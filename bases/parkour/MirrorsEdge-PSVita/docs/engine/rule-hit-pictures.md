---
title: Draw the pictures of a hit in the last pass, after the grade, with one grid
kind: rule
scope: engine-in-game-file
status: vita-measured
commits: [08e2a661, 1fcf0137]
files: [src/vita/hit_picture.h, src/vita/render_hit.cpp, src/vita/me_main.cpp, src/core/me_hud.cpp, src/core/me_fade.cpp, src/core/me_fade.h, shaders/grade_hit_f.cg, shaders/lens_gather_f.cg, tools/me_path_view.cpp]
games: [Mirror's Edge]
---
## Problem
When she is hit, the PC blurs what is far, takes the colours away as she loses blood, turns the side of a blow red, and turns a hard
landing dark red. The game on the console showed one red border for all of it. The values were ready in `MeHitPicture`
(rule-hud-hit-effects), nobody drew them.

## Cause
On the PC each of these is a full-screen pass of its own on a picture with a wide range. On the console one such pass costs about as much
as the whole last pass, and the scene is stored in 8 bits, already on its curve.

## Change
From g29 the pictures of a hit are on by default. At boot, `no_hit_pictures.flag`, `effects_off.flag` or
`ME_NO_HIT_PICTURES=1` turns them off, even with an old `hit_pictures.flag` present. The ME app reads loose flags in
`ux0:data/MirrorsEdge` and ignores `run.cfg`. The separate `screen_effects.flag` and `near_focus.flag` still default to off.

The PC draws the lens and the death on the light of the scene, then the grade, then the wound, the
blow, the landing and the flash on the colours of the screen. The materials of Startup_INT (`M_FX_FullScreenFX_*`) all come down to one thing: a part of
each channel stays, and that part changes slowly over the screen. So:
- a grid of 32x16 squares holds that part, computed on the CPU for 561 corners in a frame with a hit (the border of a wound for one quarter only);
- the last pass reads the usual colour table, then multiplies by the grid. There is no table of its own for the hit any more;
- the grey and the contrast of a wound and the white of a flash grenade are five numbers in the pixel program;
- the lens is a blurred scene of 240x136 with its share in alpha, by depth. DOFAndBloomEffect of FX_PostProcess: focus 1600, sharp
  for 400 units around it (`FocusInnerRadius`), then with the square (`FalloffExponent` 2), both from the class `DOFEffect`.
One pass does it all, together with the fade or the death when they show. With the haze or the glare on, their light goes through the same
small picture. The blur of a fast run waits while a hit shows.

## Why it is safe
The renderer allocates the grid and targets at setup. A frame without a hit or lens effect keeps the usual last pass.
When hit pictures are off or the pass is unavailable, both HUDs fade four narrow bands along each edge.
Neither draws the full-screen `T_FX_PlayerHit_Blood02` sprite. A pass used for near focus alone still leaves the bands visible.

## Proof
Vita, chapter 5 CombatRooftops, 3,600 frames and two deaths on the same route. The off run used the old HUD sprite.

| Hit pictures | FPS | On time | Late | Free RAM |
|---|---:|---:|---:|---:|
| Off | 29.10 | 95.7% | 1.8% | 90.5 MB |
| On | 29.10 | 95.7% | 1.9% | 90.5 MB |

With the pass on, the wound desaturated the scene and darkened its edges. A blow reddened the side it came from.
The late share rose by 0.1 percentage point. Near focus was off in both runs.

Against pictures of the PC game at the first roof, made for this (24 Dec 2026), all MEASURED, mean gap of 255:

| Picture | Hit after the grade (now) | Before the grade (the first version) | No hit drawn |
|---|---|---|---|
| Wound, 30 of 100 left | 1.2 to 1.8 | 8.9 to 9.3 | 28 |
| Shot from the side, three moments | 2.3 to 2.5 | 4.8 to 5.4 | 10.7 without the wound, 5.8 to 9.8 without the blur |

- A free fit of the wound to the PC gives grey .70, contrast 1.17, border 1.05 and pivot .05: the numbers of the material. For the shot
  the gap is the smallest at our width and our share of the blur and at the health of the game, .80.
- The red of a deep wound comes and goes in the eight pictures as computed from the time of the world.
- Landing: the brightest pixels stop at 1.04 times the computed part in each channel. 1.04 is the contrast of the wound of that fall, so the
  PC does not cut at white between the two.
- Death at .25, .5 and 1: before the grade, as it is drawn since rule-death-goes-dark-in-three-seconds. Things far away: gap 1.3, 1.3
  and .3; after the grade it would be 4.4, 10.9 and 1.3.

Test `me_transfer_hit_pictures_match_the_materials_of_the_pc`, with six spots of the two pictures of the PC. What the console loses by its
8 bits and its grid (`me_path_view --hit`, four views): wound 1.4 at most, blow, landing and flash .4, lens about 3 where something is far.

Cost, COMPUTED from the compiled programs: last pass 18 instructions and 5 reads (13 and 4 without a hit; 20 and 5 in the first version), about .8 ms more;
with the fade 33 and 5. A death with a hit: 44 and 6, against 38 and 5 for the death alone: the death needs the light of the scene and the
hit the colour of the screen. The lens .6 ms more while it blurs; the depth of the scene is stored then (2 MB a frame). Only while a hit
shows: a wound lasts until she has healed. 256 KB of video memory for the pass (512 before).

## Limits and reuse
The taser has its own entry, rule-taser-tears-the-picture. Written nowhere yet: the pale picture behind a menu, and the blur of a run during a hit. A blow of a guard was in no picture of the PC: its place in the order is READ from the chain, not measured. Any effect
that only takes colour away fits the grid and costs nothing more.
