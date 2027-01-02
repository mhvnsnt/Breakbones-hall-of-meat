---
title: Every chapter can have a level pack, read in the order of its story
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [267155bc, 9acf1e12, 9c86df3f]
files: [src/vita/me_level_display.h, src/vita/me_main.cpp, src/vita/scene_app.cpp, src/core/me_campaign.h, src/core/me_campaign.cpp, tools/chapter_argument.h, tools/me_sp01_cook.cpp, tools/deploy/recipes/streamed.sh, tools/deploy/recipes/merge.py, tools/level_budget.h, tools/scene_chunk_cook.h, tests/unit/test_scene_chunk_cook.cpp, tools/me_stream_cook.cpp, tools/me_stream_pack.cpp, tools/me_host_display.h, tools/level_sets.py, tests/tool/test_level_sets.py]
games: [Mirror's Edge]
---
## Problem
Only Flight had a [level pack](platform-level-residency.md). Any other chapter exchanges whole scenes: the game stands
still while the next one is read. Jacknife stops seven times.

## Cause
The display path, the order in which it reads ahead and the cook named Flight and its zones.

## Change
A chapter has a pack when `levels.vlp` lies in its folder. Then its levels come and go one by one. Without the file
nothing changes: whole scenes, as before.

- The cook takes the chapter from the [chapter table](../../tools/me_chapter_table.py) (`--chapters FILE`).
- The zone to read ahead comes from the table. A chapter without a list of its own reads the zone after the one it is in.
  Flight has a list, since its story does not go through its zones in order.
- A level that the zones do not name, but that can still be in memory in them, keeps its own movers and lights.
- `tools/level_sets.py` takes the sets of levels held together from the log of a run. They are the rows of
  `me_stream_pack`: levels of one row get places that do not meet. `tools/routes/jacknife.level-sets.txt` holds
  those of Jacknife: its route, 37 starts, 28 restarts in the middle of a change of levels.
- A level with a mesh that no scene holds stops the cook. If no zone, load action or streaming volume names it, the cook
  leaves it out and prints its name, without its package, which no stage holds. `Cranes_Bake` is one: black cards for the light builder, listed by `Cranes_p` and by
  nothing else. It stopped the pack of chapter 3.
- The recipe asks for a scene for every provider. Both cookers use `live_sets_with_new_pictures` to decide which live
  sets need one. The first set to bring a picture missing from all zones and their late levels supplies that picture.
  Each such set enters the chapter lighting pass in its own world. A mover already covered by a zone keeps its original
  neighbours, so the shared draws still match. Only restores gain late levels.
- For intermediate scenes of a level pack, `--streamed` checks the textures and indices against 80 MiB of video memory.
  The pack stores vertices in user memory. The final bank check in `me_stream_pack` still has to admit the resident sets.
  Whole scenes retain their 85 MiB check.
- The overlaps of `me_stream_cook` may name levels, like the rows of `me_stream_pack`.
- A level without a picture needs no row in a pack. One with a picture and without a row stops it, by name.
- Whether runner materials have an actor is a bit of the scene of a zone. A level carries it only for its own materials, so
  that it is the same from every zone.

## Why it is safe
Flight with its pack gives the same ticks and skins as the program before this change, whole and in slices.

## Proof
- `level_display_reads_ahead_in_the_order_of_the_story` failed before. `level_display_keeps_the_order_of_flight`.
- Flight against c9922558, both with the pack: 16,452 frames, two shorter routes, and 17,016 frames in slices are equal.
- Jacknife plays to its end with its pack, in slices, with the seeds 2, 3, 4, 6 and 7. Seed 5 loses its first fight, with
  the pack or without.
- `tests/tool/test_level_sets.py` checks the recipe and the three live sets of the Mall. The old recipe left out the
  scene task. Asking the cooker for L2 directly failed in the lighting lookup. L0 and L1 need no scene. L2 supplies
  220 draws including 22 from `Mall_Roof` and 59 from `Mall_Roof_Art`. To repeat the retail case, set `ME_SP01_COOK`,
  `ME_CAMPAIGN_DATA_ROOT`, `ME_STORY_TABLE` and `ME_STORY_STAGE` (the graph folder with `plain` and `texture-views`).

Reserve for the display, computed by `me_stream_pack`:

| MB | video | contiguous | user | free banks in the log of Flight |
|---|---|---|---|---|
| Jacknife, rows of the route only | 66.8 | 10.5 | 37.0 | |
| Jacknife, with the restarts | 71.8 | 11.5 | 38.9 | 86.0 / 27.3 / 56.6 |
| Flight | 81.8 | 19.9 | 37.5 | |

Whole neighbour zones of Jacknife side by side would need 83.4 MB of video memory. That is why its rows are the sets that
a run holds.

### Chapters 5 to 7

The table gives bytes reserved by the host allocator, with the three free banks of Heat
(85,983,232 / 27,262,976 / 56,623,104 bytes), the 80 MiB video cap and 655,360 additional bytes
for worker stacks in main memory. The main column excludes those stacks. Each pack passed
`--check --stage` against its scenes and collision sources.

| Chapter | Restore rows | Sweep rows in `tools/routes` | Video | Contiguous | Main | Levels | Textures |
|---|---|---|---:|---:|---:|---:|---:|
| Mall | 0–9 | `mall.level-sets.txt` (17) | 82,575,360 | 25,165,824 | 48,975,872 | 72 | 916 |
| Factory | 0–6 | `factory.level-sets.txt` (13) | 65,798,144 | 8,388,608 | 29,437,952 | 52 | 842 |
| Boat | 0–6 | `boat.level-sets.txt` (9) | 51,904,512 | 7,340,032 | 26,456,064 | 50 | 598 |

The rows cover the second sweep, including its uncertain sets. For Mall the first survey also paired
load 1622 with E0, E1 and E2. Those three predictions overflowed the banks. This load of the second half
of the shopping centre follows the Finished pin of unload 1630, from the touch at (−41296, 12064, −176).
The later sweep traced this chain to the shopping centre. The rows keep the earlier survey's overlap of
the highway with R1 as a precaution. In a continuous run from After_puzzle through Sluice_Hw the last
highway level left at frame 2460, before R1_Spt arrived at 2466. Both runs, with and without the pack,
reached CombatRooftops at frame 3238.

The seed 1 checks with the packs also played Start_point to factory_renovafterCS (30 frames) and
Celeste to chapter completion (1675 frames). The display reported no missing levels or reallocations
in these three samples. They do not measure free memory on the device or cover every detour.

To repeat the bank checks, set `ME_STREAM_PACK` to the host executable, `ME_STORY_TABLE` to the chapter table,
and `ME_STORY_STAGE` and `ME_CHAPTER_CHUNKS` to the roots of the staged chapters and verified stream cooks.
Each root has folders `sp05`, `sp06` and `sp07`. Run `python tests/tool/test_level_sets.py StoryPacks`.

## Limits and reuse
- All 17 streaming volumes of Jacknife are disabled in its map. Script alone loads its levels, so the sets are few. A
  chapter with live volumes needs its detours through them (`ME_ROUTE_PUT`).
- Not built for the Vita yet, and not run there. The heap is an estimate (`ME_ROUTE_LIMIT=measure`): 234.3 MB at most in
  Jacknife, in E7, without the pause menu.
- A release still needs the chapter's own free banks on the console and more plays with the display enabled.
