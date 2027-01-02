---
title: Set the clocks and thread priorities that the Vita accepts
kind: platform
scope: engine
status: host-proven
commits: [fca60485]
files: [src/vita/me_main.cpp, src/vita/main.cpp, src/vita/frame_pipeline.cpp, src/vita/skin_workers.cpp, src/core/async_level_loader.cpp, src/core/audio_runtime.cpp]
games: [Alice, Mirror's Edge]
---
## Problem
The console starts below its maximum clocks, and it refuses some values without stopping the program.

## Cause
Clocks and priorities have valid ranges that the SDK headers do not explain well.

## Change
- Clocks in MHz: CPU 444, bus 222, GPU 222, GPU crossbar **166**. A crossbar of 222 is refused
  (rc -2144665600) and stays at 111. The code logs each result and restores the old clocks at exit.
- Render and skinning threads: priority 0x10000100, the same as the game thread.
- Loaders, texture reads and save files: 0x10000110, lower. The range for applications is 64 to 191, and
  0x10000100 means 160, so an offset of 0x20 is refused (fca60485).
- Audio mixing 0x58 and Vorbis decoding 0x60, higher than the game. Mirror's Edge decodes its music on the mixing thread. [An experiment](perf-audio-mix-below-skin.md) mixes at 0x10000108.
- Three cores are available. Loaders use the third one (`SCE_KERNEL_CPU_MASK_USER_2`).

## Why it is safe
Return codes are logged. With the frame pipeline, skinning uses two threads by default, because the render thread, the
game thread and the loaders share the same three cores.

## Proof
Console logs: `clock ... rc ... actual ...` lines, and the failed loader start that fca60485 fixes.

## Gain
Not measured separately. Three skinning threads were not better than two with the pipeline (18.04 and 17.98 ms, att19).

## Limits and reuse
Copy as is. `src/vita/main.cpp` (Alice) still asks for a crossbar of 222; by the log above it is refused.
