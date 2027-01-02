---
title: Light maps can be stored in the order that the cache of the GPU likes
kind: perf
scope: engine
status: proposed
commits: [9708cda4]
files: [src/core/gxm_swizzle.cpp, src/core/gxm_swizzle.h, src/vita/level_resident.cpp, src/vita/level_resident.h, src/vita/me_main.cpp]
games: [Mirror's Edge]
---
## Problem
Almost every pixel of the scenery reads its light map, and light maps are the largest pictures: 1024 by 1024 at 4 bytes a texel.

## Cause
The cook swizzles compressed pictures only. A light map (RGB9E5) stays in rows, so a wall that crosses the rows of the picture
takes each texel from another line of the cache.

## Change
`light_tiled.flag`, off by default, read before the level pack is opened. The reader of a level then puts each light map in the
swizzled order while it reads it, 32 rows at a time, and the descriptor says so. The pack, the memory of the picture and its
texels are the same. Only a picture of one level whose sides are powers of two is taken: the 51 of the Flight all are.

## Why it is safe
With the file away nothing changes. The order is the one that the compressed pictures use on the console every day. The place of
the picture is only written, never read back: it lies in memory without cache.

## Proof
- `gxm_swizzle_bands_of_rows_give_the_same_level`: eight sizes against the slow form.
- `level_resident_light_maps_in_the_order_of_the_gpu`: every zone of the Flight read twice, each light map compared texel by texel.
- `level_resident_compressed_light_map_is_read_as_it_is`: a compressed light map, switch off and on, is not touched. It failed with
  the first form, which looked at the descriptor of the picture instead of the list of pictures that the switch has changed. No
  light map of the Flight is compressed.
- The touched files compile for the Vita. Not linked, not run.

## Gain
| Scene | Host | Vita |
|---|---|---|
| Time to rearrange one page of 1024 by 1024 | 0.8 ms | not measured, `tile_us` in the line `stream_reader` |
| GPU per frame | no such cache | not measured, compare with `gpu_measure.flag` |

## Limits and reuse
Works for the level pack only, not for the packs of a zone. It needs 128 KiB of heap during the read of a level. If the console
shows a gain, the cook can store this order and the time at load is gone.
