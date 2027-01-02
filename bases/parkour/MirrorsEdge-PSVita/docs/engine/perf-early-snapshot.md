---
title: The next snapshot does not wait for the display
kind: perf
scope: engine
status: host-proven
commits: [a23ed651]
files: [src/vita/frame_pipeline.h, src/vita/frame_pipeline.cpp, src/vita/scene_app.h, src/vita/scene_app.cpp, src/vita/render.h, src/vita/render.cpp]
games: [Mirror's Edge]
---
## Problem
After its tick the game thread waits for the whole draw job of the frame before, then makes the snapshot of the new frame. A
frame with a long tick starts its snapshot late too, and misses the screen.

## Cause
The last call of the job, `sceGxmDisplayQueueAddEntry`, blocks until the screen has taken an older picture. The game thread
waits for that as well, although the job reads nothing of the snapshot any more.

## Change
`FramePipeline::release()`: the running job says that it lets go. `wait_released()` waits for that, or for the end of a job that
never says it. `Renderer::on_drawn` calls it when all scenes are with the GPU and the members of the renderer are written, just
before the display queue. `submit()` still joins the whole job, so there is one frame in flight, as before.

While the render thread is held by the display it cannot help with the snapshot; the game thread then reads the moving things
itself, as `snapshot_serial.flag` does. `early_snapshot.flag` turns all this on. It is off by default.

## Why it is safe
Everything that the game thread writes between the wait and `submit()`, and who else could read it after the release:

| Written | Read by the job | Why it is free |
|---|---|---|
| HUD (`MeHudGxm::stage`) | `flush`, before the draw | It fills lists of the CPU. The vertices of the GPU are written by the job, after `sceGxmFinish` |
| Poses, rows, red and carried things of the characters | the skin, the draw | Memory of the CPU. The skin goes to the ring of two slots, written by the job alone |
| Moving things, looks, runner tint (`SceneMaterialTables`) | the draw | Vectors of the CPU, copied into the uniform memory of the frame |
| Fade, speed blur, hit, gamma, camera volume, visible flags | the draw | Plain members. The colour table is rewritten by the job after `sceGxmFinish` |
| Interval of the display | the queue entry | The entry holds a copy, made before the release |
| Levels (`publish_levels`) | the draw and the GPU | Not free: a change of levels first waits for the whole job |
| Cost record, counts of triangles and bodies | written by the job | Moved before the release |
| Film record | the entry | Moved into the entry before the release |
| Scenes of the menus (`MenuDraw::stage`, `MeMenus::give_back`) | `flush`, before the draw | A list of the CPU, turned into vertices by the job. A paused menu waits for the whole job anyway |
| People of the street, cars with several wearers | the skin, the draw | The people have the two slots of the skin and their groups are copied by the job. The states of the wearers are vectors of the CPU |

The GPU still works on the picture at the release, but it did so before too: up to two pictures wait in the queue. What protects
its memory is the `sceGxmFinish` of the job, and that has not moved.

A pause, a menu, the first draw, the end of a chapter and the tutorial wait for the whole job. A failure of the job opens
both waits and is told once.

## Proof
Unit cases, 6 of 6, three times each with the checker for threads and the one for memory: the release before the end, 2,000
frames with plain shared data, one job at a time, a failure before and after the release. The lane of the snapshot has its own
case, `me_sp01_vita_early_snapshot_is_not_held_by_the_display`, compiled and not run yet. The console files pass the syntax
check of the console compiler. Never run on a console.

## Gain
- Host: none, the host has no display to wait for.
- Vita: not measured. From a console run without the flag (17,741 frames): 6.1 % take over 34.3 ms, and half of those (524) have
  over 4 ms of waiting after the tick. The snapshot, 1.4 ms in a usual frame and 3.2 ms in the middle one of the late frames, can
  move into that wait. The other half ticks longer than the wait and gains nothing. Look at the share of frames over 34.3 ms.

## Limits and reuse
Only the streamed chapters use it. The waiting time after the snapshot still counts as `join`. The report at the end of a run
gives the frames that used it.
