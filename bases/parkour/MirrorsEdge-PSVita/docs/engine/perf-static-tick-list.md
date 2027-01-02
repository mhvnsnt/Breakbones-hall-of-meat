---
title: Keep the non-static tick order between actor changes
kind: perf
scope: engine
status: vita-measured
commits: [8ff05f80, f5dde69d]
files: [src/core/world.cpp, src/core/world.h, src/core/vm.cpp, src/core/actor_collision.cpp, tests/unit/test_player.cpp]
games: [Mirror's Edge]
---
## Problem

Thousands of static actors enter the snapshot each frame and fail the tick eligibility check.

## Cause

The full actor array was copied and scanned even while membership was stable.

## Change

Keep the full snapshot and ordered indices of non-static actors. Rebuild on actor list revision or a bStatic store. Remove the actor prefetches and keep the early teleport collider check.

## Why it is safe

World::set_bool and VM bool assignment flag stores to Actor.bStatic. If a callback changes the flag, resume the unfiltered snapshot at the next slot. Spawns enter the next snapshot. Recheck liveness, static and level flags at dispatch.

## Proof

Run `amr_unit_tests world_static_tick_snapshot_handles_callback_edits` in both modes and `amr_unit_tests world_static_tick_list_observes_script_stores`. Both passed. The second test uses Vm::step with EX_LetBool to unfreeze the first actor before dispatch and a later actor during the callback, starting with an empty cached list. Removing the VM notification in a test build made the case fail. Compare every me_pad_bench frame against d53929b7 for roof30 (970), e3 (240), cp_plaza (900), paper (900) and move30 (920). State hashes matched. Vita cross-build passed. Times are medians of three per-run frame medians on a shared WSL host during concurrent builds.

## Gain

| Scene | Host tick (us) | Vita |
| --- | --- | --- |
| Rooftop | 1568.8 → 1292.1 | tick 28.18 → 26.46 ms |
| E3 | 1185.4 → 1048.4 | tick 30.08 → 28.16 ms |
| Plaza | 1111.5 → 1053.9 | not measured |
| Paper | 470.6 → 437.0 | not measured |
| move30 | 1652.3 → 1514.0 | not measured |

Vita build 36b2457a, 2026-12-22, medians of the passes, 30 fps cap, read with `tools/frame_probe.py`. Positions, draws and triangles matched on every frame of all 30 passes. The Vita column compares `tick_all.flag` with no flag, three passes each. Late frames fell from 27.2 to 15.5% on E3 and from 16.1 to 13.7% on Rooftop. `tick_all` keeps the removed prefetch off, so this is the gain of the list alone.

## Limits and reuse

Mirror’s Edge only. New native writes to bStatic must use the setter or notify the world. Re-cook data after changing core.
