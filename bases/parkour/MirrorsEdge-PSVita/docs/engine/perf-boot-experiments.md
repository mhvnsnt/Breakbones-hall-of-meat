---
title: Select performance comparisons at boot
kind: perf
scope: engine
status: host-proven
commits: [77cb079d, d2267eb9]
files: [src/vita/me_main.cpp, src/vita/me_sp01_vita.cpp, src/vita/me_sp01_vita.h, src/vita/scene_app.cpp, src/vita/scene_app.h, tools/me_pad_bench.cpp]
games: [Mirror's Edge]
---
## Problem

Separate Vita builds make it difficult to isolate individual changes on the same route.

## Cause

The tick list, upload policy, prop envelope and render worker affect different phases. A serial renderer also serializes mover checks, so it cannot isolate snapshot overlap. Disabling retention entirely inflated uploads on routes with stationary rows.

## Change

Read the flags once at the data root next to `quality30.flag`. The boot log always prints and immediately flushes one `ME experiments:` line with every value (0 absent, 1 present). With all flags absent the measurement build uses filtered ticks, independent row streams, prop bounds, threaded rendering and overlapping mover checks.

| Flag | Behaviour when present |
| --- | --- |
| `tick_all.flag` | Scan the full actor snapshot. The removed prefetch stays off. |
| `skin_copy.flag` | Restore d53929b7 frame parity and a separate retained row table per bank. Skip uploads already current in that bank. |
| `prop_full.flag` | Bypass the cached envelope and run the complete prop test. |
| `serial_lanes.flag` | Run rendering and mover checks inline. The skin workers keep their normal dispatch. |
| `snapshot_serial.flag` | Run only the mover checks inline. Rendering stays threaded unless serial_lanes is also set. |
| `split_skin.flag` | Restore the 52-byte vertex, its kernel and the CPU copies of [the skin](perf-skin-lines.md). |
| `serial_list.flag` | Build [the scenery list](perf-scenery-list-lane.md) after the skin, on the render thread. |
| `full_meshes.flag` | Draw every guard with its detailed mesh, whatever [the distance](perf-pc-mesh-levels.md). |
| `audio_low.flag` | Turns something new **on**: [mix the sound below the threads that draw](perf-audio-mix-below-skin.md). |
| `cores.flag` | Turns something new **on**: [the game alone on its core](perf-thread-layout.md). |
| `pose_chain_slow.flag` | Builds each pose whole, not [as a plan that gives the bones asked for](perf-pose-bone-chain.md). Printed on its own line. |
| `pose_steps_slow.flag` | Evaluates [the steps of a pose](perf-pose-steps.md) with the work that nobody reads, as before. Printed on its own line. |
| `faces_still.flag` | [The faces of the story figures](rule-face-clips.md) do not move when they speak, as before. A change of picture. Printed on its own line. |
| `base_list_slow.flag` | [The list of attached actors](perf-attached-actor-list.md) is built from all the actors after each change, as before. Printed on its own line. |
| `awake_slow.flag` | Asks [every actor for work](perf-awake-actors.md) on each tick, as before. Printed on its own line. |
| `idle_nodes_slow.flag` | Visits [every animation node](perf-idle-anim-nodes.md) of a tree on each tick, as before. Printed on its own line. |
| `walk_contact_off.flag` | A guard who tests a walk stops at the bare contact, [not a little before it as on the PC](rule-guard-walk-contact.md). A change of rule. Printed on its own line. |
| `own_sounds.flag` | Turns something new **on**: [each placed sound is its own, and the 32 loudest waves sound](rule-placed-sounds-of-their-own.md), as on the PC. A change of rule. Printed on its own line. |
| `walk_twice_slow.flag` | A guard who asks the same walk twice in one condition [sweeps it twice](perf-walk-asked-twice.md). Printed on its own line. |
| `mesh_frame_slow.flag` | Decodes the whole mesh for [its frame and its bones](perf-mesh-frame-from-kept-bytes.md) once its package is closed, as before. Printed on its own line. |
| `mover_bind_slow.flag` | Searches [the drawn movers](perf-mover-bindings-kept.md) by path after each new draw list and each change of the packages, as before. Printed on its own line. |
| `arm_333.flag`, `memory_probe.flag`, `pmu1.flag` to `pmu3.flag` | [Measure what the tick waits for](platform-memory-and-counters.md). Each on its own line. |
| `drawn_poses_slow.flag` | [The poses of the drawn characters](perf-drawn-pose-in-render-job.md) on the game thread, as before. Does nothing with `pose_chain_slow.flag`. Printed on its own line. |
| `npc_scan_slow.flag` | Looks through the [drawn actors](perf-npc-scan.md) after a change of the list without any memory of the search before. Printed on its own line. |
| `prop_clips_slow.flag` | Poses the [looping props](perf-prop-clip-bounds.md) out of view too, as before. Printed on its own line. |
| `frames.off` | No frame record, and [no phase timers](perf-tick-bookkeeping.md). |
| `guard_ticks_slow.flag` | Finds the fields of [the spread of the shots and the combat distances](perf-guard-tick-rows.md) by name each time, as before. Printed on its own line. |
| `move_test_slow.flag` | Finds the fields of [the test of a running move](perf-move-test-rows.md) by name each time, as before. Printed on its own line. |

The two-way property cache has no switch. Compare the builds before and after aaf30ed8 to isolate it.

## Why it is safe

Flags never change during a scene. The copy path alternates the whole frame bank and passes its retained rows without alternate storage. The serial owner keeps the delayed first draw and the skin workers. There are no frame-time file reads.

## Proof

Run `me_pad_bench` with `ME_CHECK_BINDINGS=1` and a proof prefix. Compare defaults, `ME_SKIN_COPY=1` and `ME_SNAPSHOT_SERIAL=1` separately. All five tapes matched the reference hashes, mover states, vertices, prop rows, LastRenderTime and audio events. Compare the uploaded column on every frame against d53929b7. The copy path matched, including means of 67,041 on E3, 1,540 on Rooftop and 1,913 on Plaza. The snapshot lane test checks the thread used by each job and exception recovery. A host test of the boot logging block wrote all 32 combinations through a fully buffered stream and exited with _Exit. All 32 lines matched. The Vita cross-build passed and the ELF contains the same format string.

## Gain

| Scene | Host | Vita |
| --- | --- | --- |
| Rooftop | not measured | not measured |
| E3 | not measured | not measured |
| Plaza | not measured | not measured |
| Paper | not measured | not measured |
| move30 | not measured | not measured |

Vita build 36b2457a, 2026-12-22, medians of the passes, 30 fps cap, read with `tools/frame_probe.py`. Positions, draws and triangles matched on every frame of all 30 passes. `snapshot_serial`, `skin_copy` and `tick_all` were each read back from the boot log and removed after use. Their results are in [the snapshot](perf-snapshot-bindings.md), [skin](perf-row-skin-streams.md) and [tick](perf-static-tick-list.md) entries. `prop_full` and `serial_lanes` have not been run on the Vita.

## Limits and reuse

Restart after changing flags. For attribution change one switch at a time.
