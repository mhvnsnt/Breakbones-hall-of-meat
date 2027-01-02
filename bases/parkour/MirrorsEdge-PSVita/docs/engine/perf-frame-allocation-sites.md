---
title: Measure and remove repeated allocations in a frame
kind: perf
scope: engine
status: host-proven
commits: [9ca47fb812]
files: [src/vita/alice_file.cpp, src/vita/me_sp01_vita.cpp, src/core/audio_runtime.cpp, src/core/animtree.cpp, src/core/kismet.cpp, src/core/matinee.cpp, src/core/me_parkour.cpp, src/core/me_player.cpp, src/core/natives_engine.cpp, src/core/object_path_match.h, src/core/scene_binding.cpp, src/core/world.h, tests/frame_allocations.cpp]
games: [Mirror's Edge]
---
## Problem

The host pad replay allocated a temporary world pose for every visible prop, even with its destination palette already sized.

## Cause

Most small poses, callback wrappers, controller lists and output links died in the same frame. Comparing a path built every part of it. Matinee formatted messages before checking whether anyone was tracing. The cue walker copied child arrays and allocated a tree entry for each node on its current branch.

## Change

Keep up to 64 transforms, 16 controller pointers or four links local to the call. Larger inputs still have room to grow. Pass references to callbacks that finish before their caller returns. Match paths from the last component back, with the original spelling and the same 64-component limit. Use a branch mask for the first 64 audio nodes and the existing set beyond that range.

## Why it is safe

Controller and link snapshots survive script re-entry. No worker shares pose scratch with another. Both worker barriers complete on exceptional returns. A short pose still supplies default transforms. Clearing the audio bit on return lets a sibling reach the same child again. No render buffer, draw order or floating-point expression changed.

## Proof

Build the host target `me_frame_allocations` and run `ctest -R '^me_frame_allocations$'`. Over 120 calls the original palette and lane implementations allocated 120 and 240 times. Restoring each independently failed the test. The synthetic cue graph went from 1,320 allocations to zero with 240 lookups. The test also visits a cycle through node 64.

The original macOS replay used the allocation counters from fa4d5866e. The release tree includes the regression test and omits that optional instrumentation.

## Gain

Host measurements on the Mac covered SP01a from After_Intro at 30 Hz. The first 120 frames including first-use work took 10,885 ordinary C++ allocations on 34b4f1e2 and 5,349 after the change (50.9% fewer). The next 120 took 4,241 and 797 (81.2% fewer). The median in that second window fell from 27 to zero. Individual frames still allocate when content changes. Startup counts vary slightly between processes. Vita frame times have yet to be measured.

## Limits and reuse

The count excludes direct C allocation and over-aligned new. Requested bytes measure traffic. The 64-transform scratch occupies 1,792 bytes on the calling thread before compiler overhead. No new persistent pose buffer or CDRAM allocation is required. Core edits change the normal cache revision. Only the local replay build accepted the base revision for private trials. Check stack headroom and measure frame times on the console before drawing Cortex-A9 conclusions.
