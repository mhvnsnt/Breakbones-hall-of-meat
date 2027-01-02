---
title: The gamma of the picture is the brightness setting of the game
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [b6a4386c]
files: [src/core/me_post.h, src/core/me_world.h, src/core/me_world.cpp, src/vita/render.h, src/vita/scene_app.cpp, src/vita/scene_app.h, src/vita/game_app.h, tools/me_path_view.cpp]
games: [Mirror's Edge]
---
## Problem
The console showed the picture with a gamma of 2.2, a value kept from the other game. The PC uses 2.0, and lets the player
move it with the brightness setting.

## Cause
`SetGamma` (0x011c2a80) makes `1.25 + 1.5 * value`, where the script gives `Brightness / 10`. The class
`TdProfileSettings` starts with Brightness 5, so 2.0. The tone mapping (0x012d0f70) reads the number. Ours had a constant.

## Change
- `kDisplayGamma` is 2.0 in the build of Mirror's Edge and stays 2.2 in the other one.
- `MeNativeState::display_gamma` holds what the game said; 0 means nothing yet, and then the renderer keeps its own value.
  It goes to the renderer with the fade of the screen, once per frame. `SetGamma` itself is on `me/ui-real`.

**This changes the look of the whole game**: the middle tones become about 10/255 darker. Not played, and the owner chooses.

## Why it is safe
The gamma was already an exponent inside a table of 4,096 steps that the last pass reads. The table is made again
only when the value moves; the shader does not change.

## Proof
- The recorder of the PC wrote the constant of the tone mapping as 0.5 in 36 logs of 36. They ran on a copy of the owner's
  save, and that value is the one of the default setting read from the class in `TdGame`.
- `me_transfer_display_gamma_is_the_setting_of_the_pc`: the table equals the power of the PC within 0.002 at the eleven
  values from 0 to 10, and is not made again while the setting rests.
- 37 pairs of pictures in Flight: middle tones, ours minus PC, -3.7/255 at 2.0, +1.6 at 2.1, +6.7 at 2.2.

## Limits and reuse
- Whole pictures are often nearer to the PC at 2.2 today: our scenes miss light (haze, bloom, sun glare), and the wrong gamma
  hides a part of it. Host pictures only, not the console.
- The contrast setting is not plugged; its default is 1, as ours.
Cost: nothing per pixel, nothing per frame while the setting rests. A step of the setting makes the table again and waits
for the GPU once.
