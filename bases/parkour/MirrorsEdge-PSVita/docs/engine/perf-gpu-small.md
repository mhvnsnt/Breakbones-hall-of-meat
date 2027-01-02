---
title: Four small savings of the GPU with the same picture
kind: perf
scope: engine
status: proposed
commits: [e2a3bf4a]
files: [src/vita/gpu_small.h, src/vita/render.cpp, src/vita/render.h, src/vita/render_light.cpp, src/vita/me_hud_gxm.cpp, src/vita/me_ui_gxm.cpp, src/vita/me_main.cpp, tests/unit/test_me_transfer.cpp]
games: [Mirror's Edge]
---
## Problem
Each frame pays for work whose result nobody uses.

## Cause
1. `sceGxmMidSceneFlush` stood right before the end of the world scene, with no draw after it. The end of a scene flushes too.
2. The last pass reads its table three times per pixel. The table lay in main memory without cache, with 64 bits per column.
3. The HUD, the menus and the texts of the interface used `tex_f`, which can throw pixels away, with a limit that no pixel passes.
4. The flash of the slow time counted as added light, and added light stores the depth of the scene. The flash never reads it.

## Change
Each behind a file of its own. The table is on by default since g31 HD, the three others are off:

| File | With it |
|---|---|
| `mid_flush_off.flag` | no flush before the end of the world scene |
| none; `last_table_off.flag` turns it off | the table in video memory; the plain last pass reads it in 8 bits per channel |
| `open_ui.flag` | HUD, menus and texts use `tex_f_opaque` with the same blend |
| `depth_when_read.flag` | the depth is stored for glare, haze, fog and death only, not for the flash alone |

The video memory of the table is what the block of the scene leaves free: 960 by 544 by 4 bytes ends 8192 bytes before the
next step of 256 KiB, and the two tables need 6120. Nothing is allocated. Without that room the old place is used and the log
says so. The table of half floats stays for the passes that read between two levels (hits, speed blur).

A table of 256 columns was refused: a scene level read as half float is too coarse for the right column near white. The pair of
equal columns per level, as before, does not care.

## Why it is safe
`tex_f_opaque` is `tex_f` without the line that throws away. The scenes of the added light already end without a flush.
A death over the added light still stores the depth, for its last pass reads it.

## Proof
`me_transfer_last_table_in_8_bits_is_what_the_display_stores`: 200 random curves, 256 levels, three channels, no difference.
It assumes that the GPU rounds to the nearest of 255 when it stores a colour. The three that are off have not run on a console.

## Gain
| Scene | Host | Vita |
|---|---|---|
| Each of the four | not measured | not measured |
| The table, with four other switches | not measured | the [five switches together](perf-cheap-screen-effects.md#gain) |

Compare with `gpu_measure.flag`, one file at a time.

## Limits and reuse
If a picture differs by one step from that with `last_table_off.flag`, the rounding of the GPU is not the assumed one. Then only the place in
video memory is worth keeping.
