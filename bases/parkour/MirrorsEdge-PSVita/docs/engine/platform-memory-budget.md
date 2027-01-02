---
title: Split the 365 MiB of the Vita between heap, GPU and system
kind: platform
scope: engine
status: host-proven
commits: [c53ca5a4]
files: [CMakeLists.txt, src/vita/me_main.cpp, src/vita/main.cpp, src/vita/render.cpp]
games: [Alice, Mirror's Edge]
---
## Problem
A UE3 level fits while it is played but not while it is loaded, and an allocation can fail with 80 MiB free.

## Cause
There are separate pools. The newlib heap has a fixed size, chosen at link time: free memory outside of it cannot help
`malloc`. GPU buffers and thread stacks come from outside. Loading keeps old and new data at the same time: for Alice W1
the host counted 338,137,840 bytes at the peak for 200,940,784 bytes after it.

## Change
- `ATTRIBUTE2=12` in `param.sfo` gives 365 MiB in place of 256. The build fails if it is missing. About 356 MiB could
  really be used.
- The heap is reserved with `_newlib_heap_size_user`, 272 MiB, from the CMake option `AMR_VITA_HEAP_MIB`.
- 84 MiB stay for GXM (limit 72 MiB), stacks, audio and system.
- Textures, display buffers and LOD indices go to video memory (112 MiB free at start).
- Temporary collision data is freed before the next structure is built, and buffers are reserved at their known size.

## Why it is safe
The size is a compromise to check in each game: a larger heap takes memory from the GPU blocks. Logs print
`heap_used`, `heap_free`, `arena`, and free system memory at each load step.

## Proof
Table of all pools with their sources in [DI_MEMORY.md](../DI_MEMORY.md).

## Gain
Not a speed gain. The new peak on the console was not found in the documents.

## Limits and reuse
`mallinfo().arena` is the highest point reached, not the reservation. Memory freed in small pieces stays in the heap
and is not given back to the GPU.
