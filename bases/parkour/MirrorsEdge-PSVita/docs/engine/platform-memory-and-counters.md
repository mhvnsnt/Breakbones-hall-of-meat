---
title: Ask the console whether the tick computes or waits on memory
kind: platform
scope: engine
status: vita-measured
commits: [97b1213c, 738f11ba, 5e1bbf6f]
files: [src/vita/phase_pmu.h, src/vita/memory_probe.h, src/vita/probes.h, src/vita/probes.cpp, src/core/perf.h, src/vita/me_main.cpp, src/vita/scene_app.cpp, tools/clock_share.py, tests/unit/test_phase_pmu.cpp, tests/test_clock_share.py]
games: [Mirror's Edge]
---
## Problem

[Compiler options](perf-compiler-options.md) took 8 % of the code away and no time. If the tick waits on memory, less code is the wrong work, and nothing measured on the PC shows it.

## Cause

The first guess was small pages. It was wrong, see Gain. The heap is one block of 272 MiB: newlib asks for it with `sceKernelAllocMemBlock`, type `0x0C20D060`, without options (disassembly of `_init_vita_heap`). Cut in pages of 4 KiB, it would have far more pages than the 128 translations a Cortex-A9 keeps.

How the kernel picks the size of its pages is not written in a source we could read. The largest option of the call has a word for a unit of 4 KiB, 64 KiB, 1 MiB or 16 MiB, the four page sizes of the processor, with attribute `0x2000` ([Vita3K, pull request 4639](https://github.com/Vita3K/Vita3K/pull/4639), an emulator checked against a console). It rounds the block. Whether the pages follow is not said there.

## Change

Three switches of the Vita program, all off, from the surest to the least sure:

| Switch | What it does |
| --- | --- |
| `arm_333.flag` | runs the processor at 333 MHz, the bus unchanged. Work takes 1.33 times longer, a wait on memory the same time. `tools/clock_share.py` compares the same ticks and gives the share of each phase that waits |
| `memory_probe.flag` | at boot, times chains of 256 reads that fit the first cache: packed, 4 KiB apart, 64 KiB apart. Slow at 4 KiB: small pages. Slow only at 64 KiB: pages of 64 KiB. Never slow: 1 MiB. In the heap and in blocks with five options |
| `pmu1.flag` to `pmu3.flag` | six hardware counters each, read where the tick goes from one group of phases to another: unnamed, script, collision, animation, Kismet |

One tick in two, picked by a hash of its number, reads the counters at its two ends only. The report gives both times, so the cost of the reads is in the same launch. What a read counts itself is measured at the start and taken out.

## Why it is safe

Nothing changes the game: the probes read, and the clock goes back when the scene ends. Without a switch a phase tests one pointer more.

The counters may be refused on a retail console. A [rewrite of the library for retail firmware](https://github.com/bythos14/libperf) needs a kernel plugin that patches two checks for development units. It also shows that the thread identifier 0, "self", makes the library touch the counters from user mode, an exception when the kernel forbids it. The probe passes the real identifier, logs each step before it, and goes on without a refused event. The older probe of Alice (`src/vita/tick_pmu.h`) uses 0: do not turn it on before that is known.

## Proof

- Unit tests with a false library: each group gets its own count, without the ones inside it and without the reads, across a 32-bit wrap. A refused event, reset or read leaves the game running.
- The chains visit each line once, for each distance.
- Two windows made by hand give 0 for pure work, 1 for a pure wait. Windows with another route are refused.
- With the switches off, the actor hashes of Flight, Start to Plaza, seeds 1 to 3, are those of 974c8d35.

## Gain

| Scene | Host | Vita |
| --- | --- | --- |
| Office fight | does not apply | no gain by itself, a tool |

What it told on the console, 23 December 2026, Office fight, two runs per clock, e1530d98:

| Phase | ms at 444 MHz | Waits on memory |
| --- | --- | --- |
| Whole tick | 34.96 | 30 % |
| Collision | 8.12 | 26 % |
| Script | 8.08 | 28 % |
| Pose | 4.40 | 17 % |
| Animation | 2.54 | 49 % |
| World | 2.05 | 42 % |
| Pawns | 1.60 | 24 % |
| Kismet | 1.36 | 61 % |
| Particles | 1.23 | 32 % |

- Collision, script and pose mostly compute: less code helps. Kismet, animation and world wait: their data should lie closer.
- The dearest tenth of the ticks cannot be read this way. Card reads do not follow the clock, and streaming came out above 100 %.
- Pages: a read costs 12 ns packed, 4 KiB apart and 64 KiB apart, in the heap and in blocks with every option. So the pages are 1 MiB or more already and the options change nothing. A read past the caches costs 290 ns (at 333 MHz).
- Counters: `sceSysmoduleLoadModule(SCE_SYSMODULE_PERF)` answers 0x805a1000 on this console. The game plays on without them.

## Limits and reuse

`arm_333` also slows the caches, which follow the processor: "waits on memory" means past the second cache. The other cores slow down too and ask less of the memory. A difference of 2 % between two runs moves the share by 6 points, so use the mean of two runs per clock.
