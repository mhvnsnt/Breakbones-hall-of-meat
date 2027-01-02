---
title: The values of the haze toward the sun and of the blur of speed
kind: rule
scope: engine
status: host-proven
commits: [720c277a]
files: [src/core/me_screen_light.cpp, src/core/me_post.h, src/core/me_runtime.cpp, src/core/me_parkour.cpp, src/core/me_parkour.h, CMakeLists.txt]
games: [Mirror's Edge]
---
## Problem
The PC adds a light haze toward the sun and blurs the picture at speed. Ours had neither the picture nor its values.

## Cause
The haze (0x012cd960) and the first part of the blur (0x012d42a0) were not written.

## Change
- `MeHaze`: the 13 numbers of the haze and the place of its sun, read from the settings of the level and mixed between
  volumes as the other settings are. The switch and the sun jump at once. `light` is the formula of the pixel.
- `MeSpeedBlur`: how strong the blur is and which way it goes. It starts at 400 uu/s, is half at 560 and full at 720, and
  follows with one fifth of the difference per picture. The direction keeps 30 % of the look and counts height at 80 %.

Nothing is drawn: this is the input for a drawing.

## Why it is safe
No drawing reads these values yet.

## Proof
`haze`: 4,000 inputs, same, bit for bit, 19 of 34 branches. `speed_blur`: 4,239 inputs, same, bit for bit, 28 of 36
branches. Both in `tools/pc_function_bench`.

## Limits and reuse
`light` comes from the shader of the game and is not in the bench: only a comparison of pictures can prove it. The cosine
between the way and the look (`facing`) is computed later in the PC function than the bench runs. The blur has no caller
yet. Cost of the values: one mix of 13 numbers per picture, not measured.
