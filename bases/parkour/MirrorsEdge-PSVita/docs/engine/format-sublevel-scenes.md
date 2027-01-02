---
title: Cook one display chunk per streaming level
kind: format
scope: engine
status: host-proven
commits: [fd7369ad, 5f66c082, 267155bc]
files: [src/core/level_stream_gate.h, tools/scene_chunk_cook.h, tests/unit/test_scene_chunk_cook.cpp, tools/scene_lod_cook.h, tools/me_stream_cook.cpp, tests/test_scene_chunks.py, tools/scene_lod_build.cpp, src/vita/scene_lod.cpp, src/vita/scene_lod_stream.cpp, src/vita/level_pack.h, tests/unit/test_scene_lod.cpp, src/vita/light_storage.h, src/vita/level_resident.h, tools/level_budget.h, tools/me_stream_pack.cpp, tests/unit/test_level_resident.cpp, tests/unit/test_me_stream_pack.cpp]
games: [Mirror's Edge]
---
## Problem
Two checkpoint scenes can draw the same surface with different triangles at a distance.

## Cause
The LOD builder protects coincident vertices at the edge of two draws. A neighbouring level in only one
restore set changes the simplification. In Flight the two affected roof draws had 109 such vertices in
E4 and E5, and 37 in E6. Baking lightmaps for a whole restore also changes the placement of shared charts.

## Change
Read the source map of each staged scene. Group draws by their owning level, preserving local draw order.
Remap materials, bindings and indices. Copy each lightmap footprint and its guard into level-local RGB9E5
pages. Store identical textures once by content. Require the resulting VSC to be identical at every occurrence
of the level. Lock shared positions across every pair of levels that can coexist, then build one VSL per chunk.
A level without draws takes no display storage.

A thin island retained from the original lightmap can make a whole row taller. The level cook
also tries a skyline in the same stable order by height. For each page it finds the lowest
free top edge across the width of the rectangle, breaking ties on the left. If every chart on
the last page fits in half its rounded height, try those charts again with that height limit.
Repeat on the last new page. Keep a split only if it reduces the total number of rows after
rounding each texture height to a power of two. Keep the original shelves on ties. The copy
includes the same filter guards and RGB9E5 texels in all layouts.

The game thread owns a ticket for each requested package. Both game and display must mark it ready before
publication. A cancelled request cannot make a replacement ready. Hiding a level leaves its ticket resident.
These operations currently have host tests only.

The display-only gate lives beside the resident display code. Adding a header under
`src/core` changes the revision compiled into ALC and AMB readers even when the game code
and the asset format are identical. Compare the generated revision with the staged release
before installing a display-only build.

A chapter of the [chapter table](../../tools/me_chapter_table.py) is cooked with `--chapters FILE`
([pack of a chapter](rule-story-level-pack.md)).

## Why it is safe
A missing owner, changed chart, binding or material, invalid sidecar or unexpected overlap input stops the cook.
The lightmap copy uses whole texels and power-of-two dimensions. Both the scene and LOD readers check the output.
The original zone cook remains available. The runtime has not switched to chunks.

## Proof
`me_scene_chunk_packs_light_charts_without_losing_their_guards` fits four charts into 512 rows
where shelves require 1024. It checks bounds and disjoint rectangles across several pages,
including a full 1024 by 1024 chart.

`me_scene_chunk_splits_only_when_rounded_light_storage_shrinks` covers two successive
splits and a tie. On the ten Mall zones and L2, shelves alone cost 89,653,248 light bytes.
The first skyline reduced this to 85,458,944. Splitting the last page brings the pool to
81,920,000. Mall_bac and Mall_HW_Bac each save 256 rows. Mall_R1 saves another 352.
The 864 rows at 4,096 bytes each remove 3,538,944 bytes without resampling a chart.

### Default post-processing and the objectives page

**READ** from the serial 960 × 544 LUT path. With haze, bloom and cheap effects
enabled and Uber off, `LightStorage::plan` requests 1,033,912 bytes. The kernel rounds the
block to 1,048,576 bytes, up from 524,288 for haze alone. Sampled S8D24 scene depth
moves from a 2,088,960-byte user block to a
2,097,152-byte CDRAM block. Display depth stays in user memory. This preserves the
[depth placement](perf-light-cdram.md) of `647b5806a`.

**Current pack profiles.** The nine JSON files use the device samples from
`d595d4ae` on 29 December 2026. Eleven starts include three identical Mall
samples. PHYCONT was 27,262,976 bytes throughout. Keep video at the measured
value and subtract the [streamed HUD mapping](perf-pre-pool-storage.md) from
USER. This charges 1,273,856 bytes without taking credit for 1,310,720 bytes
of released video memory. Do not apply the historical renderer adjustment again.

| Chapter | Measured video bytes | Measured USER bytes | JSON USER bytes |
|---|---:|---:|---:|
| Flight, SP06 | 81,788,928 | 57,671,680 | 56,397,824 |
| SP02, SP04 | 80,740,352 | 55,574,528 | 54,300,672 |
| SP03, SP05 | 81,788,928 | 56,623,104 | 55,349,248 |
| SP07 | 82,837,504 | 55,574,528 | 54,300,672 |
| SP08 | 80,740,352 | 56,623,104 | 55,349,248 |
| SP09 | 81,788,928 | 54,525,952 | 53,252,096 |

### Historical g28 projection

**MEASURED on Vita, g28** with haze off. The 27 successful `before_pools` samples in
`pc-oracle/w3/evening/logs/g28-*.log` already include the HUD, cast and render buffers.
All have 26 MiB contiguous and zero legacy zone blocks. Flight uses `g28-f2.log`.
Its 52,428,800 user bytes replace the old E6 estimate of 58,298,368.

**COMPUTED** for first-choice allocations. Subtract 3,145,728 video bytes and restore
2,088,960 user bytes once. Explicit `--free` values are already net of renderer allocations.
The host and Vita reserve 2 MiB of available video memory before assigning level pools.
One MiB is for objectives and one must remain free. The configured cap is 80 MiB.
Diffuse plans and promoted sRGB packs must leave **2 MiB after objectives**. The
`--diffuse-budget` spans from phase 0.4 already include haze and depth. The planner
deducts the 524,288-byte increase once. To model `height_fog.flag`, add `--height-fog`
to planning, packing and checking with the default profiles below. This reserves a
separate 262,144-byte picture. Omit the option if measured spans already include fog.

| Chapter | g28 video MiB | g28 user MiB | Default video bytes | Default user bytes |
|---|---:|---:|---:|---:|
| Flight | 82 | 50 | 82,837,504 | 54,517,760 |
| SP02, SP04 | 80 | 49 | 80,740,352 | 53,469,184 |
| SP03, SP06 | 82 | 51 | 82,837,504 | 55,566,336 |
| SP05, SP08 | 81 | 50 | 81,788,928 | 54,517,760 |
| SP07 | 82 | 49 | 82,837,504 | 53,469,184 |
| SP09 | 81 | 48 | 81,788,928 | 52,420,608 |

### Historical packs with haze alone

Replaying both Mall packs against the same haze budget explains the 4,206,592-byte
user increase at `c2173c3b`. The texture reservation grows from 8,126,464 to 9,699,328
video bytes. The truck grows by 688,128 bytes in the pack and four elevator material
textures grow by 917,504 combined, before bank alignment. Indices stay at 8,912,896.
This reduces the full 4 MiB light pages in video from 15 to 14. The LOD block still
occupies 12 MiB contiguous, leaving room for three full pages there. User light storage
rises from two pages to three
(+4,194,304). The aligned vertex block rises from 44,781,568 to 44,793,856 (+12,288).
Including three stacks of 128, 256 and 256 KiB, user demand rises from 53,825,536 to
58,032,128, exceeding the measured and adjusted limit by 3,514,368.

**MEASURED on host** with `me_stream_cook --verify` and `me_stream_pack --check --stage`.
The table projects free space in bytes for one span per bank, with 655,360 stack bytes
included in user demand. Both packs have 54,517,760 user bytes available.

| Pack | Video reserved | Free before objectives | Free with objectives | Contiguous reserved | User demand | User free |
|---|---:|---:|---:|---:|---:|---:|
| SP05 | 79,691,776 | 2,621,440 | 1,572,864 | 25,165,824 | 53,821,440 | 696,320 |
| Flight (SP01b) | 77,594,624 | 5,767,168 | 4,718,592 | 15,728,640 | 38,199,296 | 16,318,464 |

Mall now stores 19 full light pages and a partial page. The partial page fits in video.
Two full pages use user memory and the aligned vertex block takes 44,777,472 bytes.
Flight uses 62,783,488 light bytes. All fit in video and contiguous memory.
The host comparison covered 32,902,281 guarded Mall texels and 24,302,048 Flight
texels. Each RGB9E5 value matched its source in the zone atlas.
`me_stream_release_profiles_match_gxm_allocations` checks all nine profiles.
`me_stream_mall_rejects_the_extra_user_light_page` rejects the previous pack and
`me_stream_objectives_leave_a_mib_after_light_page_spill` checks fragmented spans.
Vita g29 fragmentation and bandwidth remain unmeasured.

Build the host target `me_stream_cook`. Stage all nine Flight sets with shared textures, including E1
(ChaseFlyby). Supply the pairs to preload and any additional simultaneous sets to budget. The output
directory must be new. For example, from a host build directory with `STAGE` pointing to the chapter
and `SRC` to the source root, run

```sh
./me_stream_cook SP01b "$STAGE" chunks 4+6 0+2 2+3 3+4 4+5 5+6 6+7 7+8 1+6 1+7 \
    0+2+3 2+3+4 3+4+5 4+5+6 5+6+7 6+7+8 1+8 6+7+4 --verify
python3 "$SRC/tests/test_scene_chunks.py" "$STAGE" chunks Escape_p
```

The Python comparison matched 40,729 source draws including materials, bindings, sampled chart regions and
LOD0. It lists each changed LOD row (58 across 29 draws in this cook). The verification option recomputes
each original zone twice, first with its original locks and then with only the extra seam locks. Both sets of
indices and errors must match their respective files. This checks cooked data. See [display residency](platform-level-residency.md)
for the comparison after reading the pack.

**Light pages and the sRGB reserve**

For an sRGB pack, prefer contiguous memory for a light page if video would
fall below 2 MiB after objectives. A move must leave at least 1 MiB contiguous.
When neither placement meets both targets the runtime can use its usual video
floor. The packer still rejects a result below the stricter sRGB threshold.
The measured input already includes post processing. The bloom profiles below
are the default estimates above, so nothing more is subtracted.

The last Mall light page needs 2 MiB plus 128 KiB. Try a whole video or contiguous
allocation first. Before using user memory, try the first 2 MiB in contiguous memory
and the rest in video. A 1 MiB cut is also possible when no light image in any set
crosses it. All images are checked against the cut when the directory is available.
When only capacities are known, power-of-two image alignment guarantees the midpoint
of a partial page. A failed second allocation releases the first.

Keep one contiguous allocation unit (1 MiB) free for light placements. If the short
page needs another block, the loader can move up to 256 KiB from the end of the
LOD pool into user memory. A cut must leave every level's stream whole. Keep all
indices in one video block. Draws and GPU page tracking share a single index base.
At the fog budget the g31 sRGB Mall pack moves 180,185 LOD bytes to user memory.
The final 128 KiB of light data also go there when a video allocation would eat
into the sRGB margin. The two full user light pages stay in place.

**MEASURED on host** with the g31 sRGB packs, one free span per bank, 27,262,976
contiguous bytes and either 54,517,760 user bytes (bloom estimates) or 54,525,952
(pressure test) before the pools. User figures include the three worker stacks.
Video figures subtract the 1 MiB objectives page.

| Pack | Video before pools | Video left | Contiguous left | User left |
|---|---:|---:|---:|---:|
| Mall, pressure | 80,740,352 | 1,048,576 | 1,048,576 | 360,448 |
| Flight, pressure | 80,740,352 | 3,670,016 | 7,340,032 | 16,326,656 |
| Mall, bloom | 81,788,928 | 2,097,152 | 1,048,576 | 352,256 |
| Flight, bloom | 82,837,504 | 5,767,168 | 7,340,032 | 16,318,464 |

The first row passes runtime admission. The sRGB pack check still rejects it because
it requires 2 MiB after objectives. At 80,740,352 video bytes the three banks together
fall 354,381 bytes short of that stricter target even before rounding. Keep height fog
opt-in pending console measurements. The host checks cover the placements, a conflicting
image, overlapping LOD spans, rollback in a fragmented video bank and index
reads from the renderer base across a 256 KiB boundary. They cannot measure
console fragmentation or GPU timing.

## Limits and reuse
The game supplies its restore sets and possible overlaps. Include levels retained by GPU work as well as
prefetch and cancellation. The report counts 24-byte vertices in user memory, 16-bit GPU indices and the
two texture pools in CDRAM. Its aligned column rounds the latter three pools separately to 256 KiB. VSL file
bytes are a separate figure. Metadata, allocation holes, in-flight scratch and GPU fences need runtime tests.

The seven normal Flight overlaps peak at 83.25 MiB of aligned image and index storage for E6 plus E7.
The 45 MiB free in the E6 log was sampled before the HUD and cast. Adding the existing 38.25 MiB of
scene textures and 4 MiB of indices, then subtracting the 2.25 MiB HUD block and the 0.5, 0.5 and 2 MiB
cast blocks, gives **82 MiB before haze**. Haze and bloom leave **79 MiB**. Holes, later effects or
different asset versions can reduce this. The renderer measures the actual free count after persistent uploads and spills whole pages.

Starting an E4 Continue before E6 and E7 retire would require 88.50 MiB. Overlapping E6, E7 and E8
would take 107.25 MiB. Those are stress cases. Cancel speculative reads and retire the last GPU use
before admitting a replacement. The 39,643,632 bytes of E6 plus E7 vertices alone exceed 26 MiB.
The reader transfers each chunk in pieces of up to 128 KiB into a fixed user-memory vertex range.

### Draw-relative LOD indices

VSL1 and VLP1 store absolute 32-bit indices and repeat the same ordered triangle lists.
The old 21 MiB contiguous allowance spills the rest into user memory. Counting each source
package once from the original survey files gives 86,244,053 bytes for Heat E4+E5 and
83,733,128 for Jacknife E7+E8 in vertices and spilled LODs, before pool rounding. This
exceeds the 60,387,328 free user bytes estimated for Flight with haze. These are projections.

VSL2 and VLP2 keep the tables, replace each word with a little-endian 16-bit offset from
its source draw and share only whole lists with identical values in the same order. The
first occurrence sets the offset. A range may be shared across draws with different bases.
Readers still accept version 1. Offline verification expands the lists for triangle checks.
Live selection adds the draw base in the existing window calculations and writes the final
indices into the same staging buffers. It allocates no full absolute copy.

For the original Flight chunks, run level_resident_every_lod_range_matches_original_sidecars
with ME_LEVEL_CHUNKS pointing at the old loose files and ME_LEVEL_PACK at the new pack.
All 170,028 ranges and 16,357,773 corners matched, including winding. The index lists
took 15,104,268 bytes instead of 65,431,092. Packing the original VSL1 or recooked VSL2
produced identical VLP2 files. The 14 initial checkpoint camera hashes matched VLP1,
including all 5,264 draw records and index slices. The 58 previously documented differences
between zone and chunk simplification were unchanged. The connector-aware Flight LOD
pool fell from 34,255,768 to 10,603,949 bytes. Check vsl_ms and stream_memory on device.

### Welded sublevel packs

VLP3 appends a little-endian zone count and one SHA-256 per zone to the directory after
the texture references. The directory checksum covers this table. The cooker writes the
digests of the input VSC files in zone order to cook.id after extracting the chunks.
The live path requires VLP3 and compares each installed zone's VSL source digest before
opening the display. An entirely absent optional restore has no scene to compare. Require
E0. Run the packer's --check with --stage before installation to hash the actual scene
files as well. The quick boot check cannot detect a replaced VSC with a stale VSL or
corruption inside vertex and texture payloads.

After UV mapping and simplification, the packer merges only byte-identical 24-byte
vertices within one draw. It remaps every absolute LOD word before sharing relative
lists. The original centroid stays in the draw record, followed by the original first
vertex as a 32-bit word. Every draw still occupies its original interval for U16 window
selection. If comparing two draws in one group could give either answer at 65,536,
keep both unchanged. Also keep a draw if welding changes the ordering or ties of
cluster minima. Translate the window base to physical memory only when packing.
The logical base array costs four heap bytes per resident source draw.

The nine-zone Flight check compared 170,028 ranges and 16,357,842 ordered corners,
including attributes. All 14 restore cameras matched the loose chunks for draw order,
index counts, centers, LOD selection and every submitted corner. Changing one vertex
bit failed the corner check. The Heat and Jacknife pairs matched 11,626,077 and
11,570,805 corners respectively. The [pool estimates](platform-level-residency.md)
include the larger LOD lists from the reduced sharing of welded ranges.
