---
title: One file per game sets what the picture and the sound may cost
kind: platform
scope: engine
status: proposed
commits: []
files: [src/core/scenario.cpp, src/vita/scene_app.h, src/vita/me_main.cpp, src/vita/me_sp01_vita.cpp, src/vita/present_timing.h, src/core/audio_prefetch.h, tools/me_sp01_cook.cpp]
games: [Mirror's Edge]
---
## Problem
A UE3 game lighter than Mirror's Edge could draw more, or run faster, on the same engine. Today it would have to change constants in the code.

## Cause
The choices of Mirror's Edge sit in the code of the menu, the start, the characters, the sound and the cook. Lines are those of 446792f3. A cost is a measure on the Vita, or "not measured".

| Feature, and its key | Decided today | Mirror's Edge | Vita cost | Changes the game? |
|---|---|---|---|---|
| Frame cap: `frame_cap` | `me_save.h:39` | 30, or 60 from the menu | The Office misses 30: 28.1 to 28.2 FPS (1) | **A little**: see the limits |
| Render resolution: `render_scale` | `me_save.h:39` | 1.0 (960 × 544) | At 1.0, GPU fragment work 23.4 ms in the Office (1). Other scales: not measured | No |
| Scenery detail: `lod_bias` | `me_main.cpp:585`, tutorial `:772` | 1.45, tutorial 1.0 | Not measured | No |
| Small far scenery: `cull_pixels`, `cull_min_distance` | `me_main.cpp:586`, `:587` | under 14 pixels, beyond 2,500 units; not in the tutorial | Not measured | No |
| Draw distance set in the maps | Written, not run ([entry](rule-scenery-has-a-draw-distance.md)). Same rule as the PC | `draw_distance_off.flag` | Computed gain up to .6 ms | Yes, streamed levels |
| Distance of characters: `character_distance` | `me_sp01_vita.h:25` | 12,000 units | Three near guards: 2.0 ms of a 20.7 ms frame (2) | No |
| Poses drawn per frame: `character_poses` | `me_sp01_vita.h:152` | 3 | Three guards held still: 0.5 ms less (2) | No: hits read the pose of the game |
| Skinned levels: `skeletal_mesh_lod_bias` | `me_mesh_level.cpp`, no bias | rule of the PC | Not measured; 1.3 MiB of heap on the host (3) | No |
| Particles drawn: `particles`, `particle_distance`, `particle_texture_max` | Not built: only `game_app.cpp:437` calls `init_particles` | none drawn | Not measured. Their life alone: 1.2 ms in the Office (1) | Drawing no, **life yes** |
| Full-screen effects: `bloom` and one key each | Not built, except the fade (`render.cpp:2280`) | fade only | Not measured | No |
| Shadows of people: `max_shadow_resolution` | Not built: only `game_app.cpp` fills `ContactFrame` | none | Not measured | No |
| Forearm morphs: `forearm_morphs` | Not built (PC: `012b48c0`) | none | Not measured | No |
| Texture size: `texture_max` | cook, `me_sp01_cook.cpp:2252` | 128 | Not measured | No |
| Texture memory: `texture_memory` | `scene_app.cpp:488` | free video memory, less 1 MiB | Not measured | No |
| Sound memory: `sound_memory` | `audio_prefetch.h:23` | 16 MiB read ahead | Not measured. All sound work in the tick: 0.3 ms in the Office (1) | No: a miss reads the card |
| Sounds at once | `audio_runtime.h:407` | 32 | Not measured | **Not settled**: a sound stopped early may tell the script |
| Guards who come together: `ai_arrival` | `ai_arrival.cpp`, branch `me/ai-arrival-stages` | 0, the way of the PC. 2 makes them over their hidden ticks | Not measured. The tick with three guards: 12.1 to 5.1 million host instructions (4) | **Yes**, a little: two actors can swap their random numbers, so the fight goes as with another seed. The men, their places and the ticks in which they appear and begin to think stay the same. Over 366 paired fights the player lost 1.8 health of 293 more after 16 s (-9.6 to +13.1), and one hit takes 17 (4) |
| Room for streaming per tick | `present_timing.h:10` | 1 to 18 ms | 1.9 ms in frames on time, 4.9 ms in late ones (1) | **Yes**: a level arrives on another tick |

(1) Office, trial 4, two runs, build bd73f32b, 23 December: `reports/next-build-vlp3-commands.md`, entries 16:34, 17:05 and 17:09. (2) Office, fixed scene, no vertical sync, build c2bc2f55: `reports/gpu-skin-bench-2026-12-22/results/20261222-210556.txt`. (3) [Lighter meshes](perf-pc-mesh-levels.md). (4) Sheet `rule-guards-arrive-in-parts.md`, on the same branch.

## Change
Nothing is built yet. Proposal: one text file per game, `quality.cfg`, kept in the repository, installed with the data of the game and read once, before the renderer starts.

1. **Reader**: the rule of `parse_run_config` (`scenario.cpp:2024`), which exists: one `key value` per line, `#` for a comment. An unknown key or a bad value stops the start and names the line.
2. **Defaults**: one structure in the engine. A missing key keeps the default.
3. **Names**: those of `run.cfg` first (`render_scale`, `lod_bias`), then the words of `[SystemSettings]` in the ini of UE3. We do not read the values of that ini: they were chosen for a PC.
4. **Cook**: it reads the same file for `texture_max` and writes the value in its receipt. The program refuses data cooked with another value.
5. **What stays**: the menu, which offers only the caps that the file allows, and the `*.flag` files, which are for trials.

A key arrives with its feature, never before, with its value for Mirror's Edge and its cost on the Vita, on and off, in this table. Over 1 ms, the owner decides.

## Why it is safe
A key may change the picture, the sound or the memory. A key never changes what happens in the game, except the two named here: `ai_arrival` and the frame cap. Tests against the PC run with `ai_arrival` at 0. So these are **not** settings: the life of particles (the end of an effect can call a script), collision, the animation of the game, the actors that tick, the room for streaming (the engine computes it from the frame cap) and, until it is settled, the number of sounds at once. The file has no section per map.

## Proof
None yet. To accept the reader: a unit test refuses an unknown key; with the file of Mirror's Edge, `flight.route` gives the same states and the same drawn rows as before; each key, at its lowest and highest value, gives the same states.

## Gain
Not a speed gain. Host and Vita: not measured.

## Limits and reuse
- **The frame cap is the exception.** There is one tick per picture and its length is the real time (`scene_app.cpp:647`), so the cap changes the steps of the game. The PC does the same between 22 and 62 FPS (`BaseEngine.ini`, `MinSmoothedFrameRate`, `MaxSmoothedFrameRate`). A game chooses its cap inside the range of its own ini, and its route is played again at that cap.
- **`ArrivalBudget` supposes 30 FPS** (30,333 µs, `present_timing.h:15`). At 60 it can give streaming more than a whole frame. It must follow the cap first.
- **The tutorial and the chapters differ today** in `lod_bias` and `cull_pixels`. One file means one value: the tutorial or the chapters will look a little different, and the owner chooses.
- The heap is fixed when the program is linked, before any file is read. It stays the CMake option `AMR_VITA_HEAP_MIB`: see [the memory of the Vita](platform-memory-budget.md).
