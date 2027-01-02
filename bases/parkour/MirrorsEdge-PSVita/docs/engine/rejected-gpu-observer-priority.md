---
title: A boosted notification observer can preempt gameplay
kind: rejected
scope: engine
status: rejected
commits: []
files: [src/vita/gpu_timing.cpp, src/vita/frame_pipeline.cpp, src/vita/skin_workers.cpp]
games: [Mirror's Edge]
---
## Problem

The GPU completion timestamps include CPU scheduling latency.

## Cause

GpuTiming::entry reads the process clock after each notification wait returns. There is no dedicated observer core.

## Change

Leave the observer at 0x10000100. A higher priority can shorten the wake delay by taking time from a busy game lane.

## Why it is safe

Do not change scheduling without a way to isolate the observer. Older gpu_vertex and gpu_fragment values would not be comparable with readings from a boosted observer.

## Proof

Compare the sceKernelCreateThread calls for amr_gpu_time, amr_render and amr_skin. All three use priority 0x10000100 and SCE_KERNEL_CPU_MASK_USER_ALL. No scheduler experiment was run.

## Gain

| Scene | Host | Vita |
| --- | --- | --- |
| Rooftop | not measured | not measured |
| E3 | not measured | not measured |
| Plaza | not measured | not measured |
| Paper | not measured | not measured |
| move30 | not measured | not measured |

## Limits and reuse

Use an independent GPU timestamp source if one becomes available. No timing change was shipped.
