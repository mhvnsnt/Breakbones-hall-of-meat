---
title: The picture of a death goes dark over three seconds, as the effect of the PC
kind: rule
scope: game
status: host-proven
commits: [2820bc01]
files: [src/core/me_fade.cpp, src/core/me_player.cpp, src/vita/render.cpp, shaders/grade_w1_lut_death_f.cg, shaders/grade_w1_lut_death_flat_f.cg, tests/unit/test_me_fade.cpp, tests/test_fade_shader.py]
games: [Mirror's Edge]
---
## Problem
A death took 0.75 s to a black screen, with a red tint. The player then looked at black for 2.3 s, until the white of the
respawn. On the PC the whole fall of the body stays visible.

## Cause
The black was an overlay of our HUD with its own speed, `max(1, DeathEffectSpeed)`. The effect of the game,
`TdHudEffectManager.DeathEffect`, did not exist: the post-process chain of the player had only the fade.

## Change
- The chain has the effect `DeathEffect` too, before the fade. The scripts then start and stop it: `PlayerOwnerDied` ->
  `DisplayDeath` sets `DeathAmount` to 0.25, `TdHUD.Reset` -> `UnDisplayDeath` hides it.
- The HUD tick adds `DeathEffectSpeed`, 0.25 per second, until 1 (0x01265490, 0x01262080).
- `grade_w1_lut_death_f` is the final colour pass with the material `DeathMaterial` on the linear colour before the grade.
  The fade has its own program: the scripts show either the death or the fade. With a = `DeathAmount`, x and y from the middle of the screen in widths and heights:
  `scene (1 - a near) (1 - a) (1 + a (1 - x² - (1.5 y)²))`, `near = max(0, 1 - depth / 1974)`.
- `near` needs the depth of the scene. The depth buffer is stored to memory and read as a texture only while the effect shows.
  `death_flat.flag` takes `grade_w1_lut_death_flat_f`, the same darkening without `near`, which reads and stores no depth.
- After an uncontrolled fall there is no darkening: `Dying.BeginState` removes the pawn 0.4 s after the impact and does not
  call the effect. A fall in the training has none either. The port darkened both.

`white_fades_off.flag` gives the old overlay, with the old speed.

## Why it is safe
- No play is touched: the effect belongs to the HUD.
- The normal colour pass is unchanged, and its program too. The other shaders compile to the same bytes.
- The reload still hides behind the white picture, which is above the death.

## Proof
- `me_fade_death_opens_from_white`: `DeathAmount` of every tick of a death in Flight, from 0.25 to 1, then white, then none.
- `me_fall_death_sp01_rooftop_then_combat`: none after a fall from the roof, 1 at the end of a death in a fight.
  `me_fall_death_sp00_first_gap`: none in the training (its two checks of the ledge fail as before, a known failure).
- `tests/test_fade_shader.py`: the text of the shader against the nodes of the material, at 5 amounts, 4 places,
  6 depths and 21 greys. The greatest difference is 0.0006 of white: `PlayerAimingDistance` keeps its default of 1 unit.

- The order was compared with the PC game on 24 Dec 2026 (`DeathAmount` .25, .5 and 1 at the first roof, things far away): before the grade
  the gap is 1.3, 1.3 and .3 of 255, after the grade it would be 4.4, 10.9 and 1.3.

## Gain
Not a speed change. The final pass has 38 instructions and 5 texture reads while a player dies, 33 and 4 with the flat one,
13 and 4 at other times. No time was measured on the console.

## Limits and reuse
- Not seen on the console yet. To check there: that the depth is read well. If it is not, the picture is darker or
  lighter by at most the factor `1 - a`.
- The scene is stored in 8 bits, so a light above white is darkened from white, and not from its own value.
- The PC also shows its health effect at zero health, a grey picture with a dark edge. The port keeps its red edge there.
