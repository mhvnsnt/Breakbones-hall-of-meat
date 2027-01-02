---
title: Share HUD and shot storage before allocating streamed level pools
kind: perf
scope: engine
status: host-proven
commits: [b5ad8fa6e4cbcb88af50ad8da2814c566f7e8da9]
files: [src/vita/pre_pool.h, src/vita/render.cpp, src/vita/render.h, src/vita/mark_render.cpp, src/vita/me_hud_gxm.cpp, src/vita/me_mark_draw.cpp, src/vita/scene_app.cpp, tests/unit/test_pre_pool.cpp, tests/unit/test_level_resident.cpp]
games: [Mirror's Edge]
---
## Problem
The measured Mall budget with shot marks enabled could not admit the sRGB level pools and worker stacks.
The reported free spans before the pools were 80,740,352 video bytes, 27,262,976 contiguous bytes
and 53,477,376 user bytes. The release requires two MiB of video memory after opening objectives.

## Cause
The app rounds individual CDRAM blocks to 262,144 bytes, USER blocks to 4,096 and PHYCONT
blocks to 1,048,576. The differences between two kernel free-memory samples do not establish
a one-MiB alignment for each small allocation. A separate light sheet used a full video unit.
Both primary depth surfaces also had a full second buffer each despite using packed S8D24.

## Change
Streamed scenes use the depth pointer alone for S8D24, as in the second view. Retain the
[light block and sampled depth placement](perf-light-cdram.md). Append the two mark streams
and static indices to the renderer's mapped UI block. Pack both sheets in one video block.
Keep up to four full 256 KiB UI images in the mapped USER block after all HUD vertex banks.
The other 31 images of the sampled pack have their own mapping. The first ledger below
records their original CDRAM placement. The follow-up moves that mapping to USER.
If the larger HUD block cannot be mapped, retry the original vertex allocation and put all
HUD images in video memory.

## Why it is safe
VitaSDK declares S8D24 as 8 bits of stencil and 24 bits of depth per sample. Separate
stencil storage is unnecessary for that format. Depth targets keep their original pitch,
clear values, load/store flags and stencil operations. No surface or sampler changes format.
The GXM header specifies 4-byte colour, 16-byte depth and texture and 64-byte palette
alignment. Neither mark sheet has a palette or cube faces. The second chain starts on a
256-byte boundary. Each upload has its own bounds and uses the existing mip and swizzle code.

The UI block owns the mark range starting at 126,224. Its two 98,304-byte streams start
at relative offsets 0 and 98,304. The 8,192 bytes of indices start at 196,608.
The last byte is at 331,023. The HUD pages start at 2,179,072 in serial mode and
4,358,144 in pipeline mode. The HUD retires pending GPU reads before a reload or shutdown.
Only the block owners unmap or free memory. A failed sheet upload releases its UID and
restores the byte counter. At load time the game allocates space for 4,096 corners
and two lists of up to 1,365 shining marks (at least one triangle each). This uses
up to 185,664 bytes in the existing newlib heap. Capture and submission change
only the active counts and the entries. Reserving a vector and appending to it
had left allocation branches in the ARM code even when the data always fit.

## Proof
The following audit counts app-owned graphics allocations live before `before_pools`.
It models native 960 × 544 serial post, three display buffers, haze, cheap bloom, hits
with taser noise, direct grade and the 35-image HUD. Default optional flags are off.
The local Mall cast sample supplies 77 meshes and 61 slots. Counts come from the loaded
mesh and texture tables before player binding. The sizing probe has no live player.
The cast sample is older than the g32 level cook. Its unchanged rows are illustrative
until a new device trace confirms the active cast and flags. No new cook is required.

| Block | Bank | Requested bytes before → after | Reserved bytes before → after |
|---|---|---:|---:|
| amr_display × 3, including any adopted frame | CDRAM | 3 × 2,088,960 | 3 × 2,097,152 |
| amr_scene | CDRAM | 2,088,960 | 2,097,152 |
| amr_scene_depth | CDRAM | 2,088,960 | 2,097,152 |
| me_added_light | CDRAM | 1,033,912 | 1,048,576 |
| me_hit_picture | CDRAM | 277,760 | 524,288 |
| me_cheap_lens | CDRAM | 32,640 | 262,144 |
| me_hud_ui, including 16 spare bytes | CDRAM | 2,320,656 → 1,272,080 | 2,359,296 → 1,310,720 |
| amr_alice_tex | CDRAM | 349,936 | 524,288 |
| amr_alice_parts_tex | CDRAM | 349,952 | 524,288 |
| amr_npc_tex | CDRAM | 3,018,320 | 3,145,728 |
| amr_marks_tex | CDRAM | 349,184 → 360,096 | 524,288 → 524,288 |
| amr_shines | CDRAM | 10,912 → shared | 262,144 → 0 |
| amr_depth | USER | 2,088,960 | 2,088,960 |
| amr_stencil and amr_scene_stencil | USER | 2 × 2,088,960 → 0 | 4,177,920 → 0 |
| amr_vdm, amr_vring, amr_fring, amr_fusse | USER | 131,072 / 2,097,152 / 524,288 / 16,384 | same |
| amr_patch, amr_patch_v, amr_patch_f | USER | 131,072 / 65,536 / 131,072 | same |
| amr_ui | USER | 126,220 → 331,024 | 126,976 → 331,776 |
| postLut | USER | 116,736 | 118,784 |
| me_hit_grid | USER | 19,608 | 20,480 |
| me_hud | USER | 2,177,856 vertex bytes plus page padding → add 1,048,576 | 2,179,072 → 3,227,648 |
| amr_alice | USER | 138,152 | 139,264 |
| amr_alice_parts | USER | 107,152 | 110,592 |
| amr_npc | USER | 6,398,752 | 6,402,048 |
| amr_marks | USER | 204,800 → shared | 204,800 → 0 |
| amr_skin_ring | USER | 5,031,488 | 5,033,984 |
| All listed CDRAM | | | 19,660,800 → 18,350,080 |
| All listed USER | | | 23,699,456 → 20,570,112 |
| All listed PHYCONT | | | 0 → 0 |

For the three cast texture rows, the Vita directory path budgets each known file at
its size rounded up to 16 bytes minus 48, before any face alignment. Scanning the mip
tables instead gives 349,616, 349,616 and 3,009,536 bytes including the spare 16 bytes.
Both methods reserve the same three kernel block sizes.

With crowd enabled the sample also requests 863,616 bytes for amr_crowd (864,256 USER)
and 180,288 for amr_crowd_tex (262,144 CDRAM). Body shadows raise amr_npc to
6,693,440 (6,696,960 USER). These additions are identical on both builds.
The table excludes newlib, system GXM allocations and other modes such as mirrors,
profiling, the optional second pipeline and legacy zone prefetch.

Run `amr_unit_tests --no-skip pre_pool_` for offsets, overflow, the HUD cutoff,
failed allocation, failed copy, reload and double shutdown. The Mall case in
`me_stream_partial_light_page_uses_both_remaining_banks` uses the recorded spans and
the real [pool allocator](platform-level-residency.md), including 655,360 bytes for stacks.

An ASan/UBSan host comparison used the VTX1 reader and swizzler with stand-ins for
GXM and mapped memory. The two uploads, both populated vertex streams and the indices
matched the base revision byte for byte (924,944 bytes). Across eight frames of 4,095
corners and 10,920 simulated draws, calls to C++ allocation during capture and
submission fell from 26 to zero.

The same comparison for the HUD covered 35 base levels (2,320,640 bytes) and their
format, dimensions and layout. The serial and pipelined paths matched on load and
reload, including a simulated refusal of the larger USER allocation. All ranges
were disjoint, the vertex banks stayed intact and two shutdowns left no live block.

## Gain
Host calculation for the sampled packs gives 1,310,720 CDRAM and 3,129,344 USER bytes
released, with no PHYCONT change. Each mark file has a 112-byte header and mip table.
The five payloads of each sheet fit together. Packing the vertices alone saves a UID
and zero rounded bytes. The four HUD pages trade exactly one MiB between banks.

| Projection | Before pools, CDRAM / PHYCONT / USER | After objectives and stacks, same order |
|---|---|---|
| Measured input with marks | 80,740,352 / 27,262,976 / 53,477,376 | admission fails |
| One MiB in each affected bank | 81,788,928 / 27,262,976 / 54,525,952 | 2,097,152 / 1,048,576 / 360,448 |
| Rounded block differences | 82,051,072 / 27,262,976 / 56,606,720 | 2,097,152 / 1,048,576 / 2,572,288 |

The extra 256 KiB lets the final 128 KiB light span move from USER into video memory.
Vita free counters, pixel parity and timing still require hardware measurements.

### Streamed HUD follow-up on d595d4ae

The remaining 31 textures occupy 1,272,064 bytes. Add the existing 16 spare bytes.
CDRAM rounds this to 1,310,720 bytes, USER to 1,273,856. Try uncached USER for this
read-only GXM mapping only with the four shared pages and at most five video pages
of additional data. On allocation or mapping failure retain the previous CDRAM path.
The upload loop, mip levels, draw path, marks and shines keep their original data.

The Mall sample on the device before this change was 81,788,928 / 27,262,976 /
56,623,104 bytes free. The first-choice projection is 83,099,648 / 27,262,976 /
55,349,248. These are block calculations, not a second device reading.

With the measured sRGB layout, a one-MiB light split alone would consume all
the extra video space. Prefer a half-page split when whole LOD streams can release
one contiguous block and no image crosses the midpoint. This moves the last
128 KiB of light from USER to a 256 KiB video allocation. After worker stacks
and objectives the host allocator leaves 3,145,728 / 1,048,576 / 1,314,816 bytes.
The previous placement left 2,097,152 / 1,048,576 / 2,457,600. See
`me_stream_partial_light_page_uses_both_remaining_banks` and
`pre_pool_hud_streamed_textures_release_video`.

The host ran `admit` with the nine g32 pack directories at an 80 MiB cap.
All nine fit each of three profiles. The conservative JSON reserves the USER
block without crediting its video gain. Mall retains 2,097,152 video bytes
after objectives and 1,183,744 USER bytes after stacks. Removing one MiB
from both banks of the first-choice projection leaves 2,097,152 video and
266,240 USER bytes. This stress case tests admission only.

## Limits and reuse
Use the actual MEUI1 sizes and chain lengths when projecting another pack. A fallback
or fragmentation changes the free spans. Verify the stencil silhouettes, glass and
opaque shots, HUD page changes, objectives and shutdown on the same route.
