---
title: Flip each skinned row only when its pose changes
kind: perf
scope: engine
status: vita-measured
commits: [2d7d6f73, d2267eb9]
files: [src/vita/me_sp01_vita.cpp, src/vita/me_sp01_vita.h, src/vita/render.h, src/vita/skin_ring.cpp, src/vita/scene_app.cpp, tools/me_pad_bench.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem

Guard weapon caching saved skin work but left the two frame banks receiving the same vertices. The round one Vita report gave 67,709 uploads per E3 frame in both builds.

## Cause

The active stream followed frame parity. A pose lasting two frames needed a second upload to the opposite bank.

## Change

Keep the existing two allocations. Each visible body, weapon and prop row remembers its last stream and pose serial. Return that stream on a hit and write only the other one on a change. Publish the choice after both skin workers join. This replaces the guard weapon CPU copy on the default path.

## Why it is safe

Before submission N−1, wait_previous_frame retires N−2. When skinning N only the last submitted stream can still be in use. Hidden rows keep their choice. A new scene starts with fresh ownership. Do not extend the GPU queue without changing the allocation rule.

## Proof

Run amr_unit_tests me_sp01_vita_factory_npcs_skin_and_pt2_zone_swap. The test saves every busy guard stream through unchanged frames and successive changes and checks its bytes and destination. In proof mode me_pad_bench saves each submitted row and compares its original stream after the next skin, including rows that became hidden. All 17,644 drawn rows (3,015 bodies, 2,185 weapons and 12,444 props) and 52 returns after hiding ran without an overwrite. Flipping one byte in a negative control was detected on E3 frame 3. Compare me_pad_bench proof files against d53929b7 for all five tapes. Every draw, prop, LastRenderTime, trace and state hash matched. Vita cross-build passed.

## Gain

| Scene | Host skin (us) and uploaded vertices per frame | Vita |
| --- | --- | --- |
| Rooftop | 127.4 → 128.5, 1540.4 → 775.4 | not measured |
| E3 | 404.3 → 370.4, 67040.6 → 33733.0 | skin 25.08 → 20.89 ms |
| Plaza | 92.8 → 92.7, 1913.3 → 1034.2 | not measured |
| Paper | 167.7 → 214.5, 6674.8 → 6668.7 | not measured |
| move30 | 132.3 → 139.7, 5940.1 → 2992.9 | not measured |

Vita build 36b2457a, 2026-12-22, medians of the passes, 30 fps cap, read with `tools/frame_probe.py`. Positions, draws and triangles matched on every frame of all 30 passes. The Vita column compares `skin_copy.flag` with no flag, three passes each. FPS rose from 27.35 to 28.39 and late frames fell from 58.6 to 15.5%. Tick also fell by 1.67 ms, which this change does not explain by itself.

## Limits and reuse

Paper skin time rose from 168 to 215 us while uploads barely changed. The whole-branch Vita comparison shows no loss there (skin 8.32 → 8.14 ms), but the switch was only run on E3. Host skin times are medians of three per-run frame medians under different concurrent build loads. Mean uploads count NPC, weapon and prop vertices. Hardware queue timing remains unmeasured.
