---
title: Marks of a long tick, of the lock waits and of the level readers
kind: format
scope: engine
status: host-proven
commits: [672810bc, dd0fe800, 848e1fa5, c2d05d01, 5f147830]
files: [src/core/async_package_loader.cpp, src/core/async_package_loader.h, src/core/level_stream_gate.h, src/core/streaming.cpp, src/core/thread_layout.cpp, src/core/thread_layout.h, src/vita/level_resident.cpp, src/vita/level_resident.h, src/vita/lock_waits.cpp, src/vita/lock_waits.h, src/vita/me_sp01_vita.cpp, src/vita/scene_app.cpp, tests/unit/test_lock_retry.cpp, tests/unit/test_level_resident_faults.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
In trial 10 the show of the last level of R1 took 67 to 98 ms to bind in eleven launches and 19.5 ms in one, for the same
work. The tick after it had 39 to 48 ms in no phase. No mark told a thread that works from one that waits.

## Cause
The wall time of a part says nothing about the thread. The two readers wrote how long they worked, not when.

## Change
All times come from `engine_clock_us`. Lines with `frame=` are written only while the frame record is on.

| Line | When | What |
| --- | --- | --- |
| `tick_run` | tick of 40 ms or more, 3 ms or more off the core, or one of the two after a show | wall and run time of the game thread, core, moves, and the parts of the tick |
| `snapshot_run` | snapshot of 15 ms or more, or a show | the same, with the parts publish, materials, view, cast |
| `stream_publish_clock` | a show | start of the update, the bind and the commit, and the end |
| `lock_wait` | with one of these, when there was a wait | waits of the game thread for a lock of the C library: total, heap, longest, holder, and `caught` for those that the retry ended |
| `stream_reader` | a display chunk was read | begin, read, decode, end, run time, core, priority of `level_display` |
| `stream reader` | a package or its meshes were read, printed at the end | begin, `open_us`, `tags_us`, end, run time, core, priority of `amr_package` |

Wall time much longer than run time means that the thread waited. `preempted` separates a lost core from a wait.

### The lock of the heap
newlib guards `malloc` with one `SceKernelLwMutex`, made with the attribute 2 (recursive). It has neither the order of
priority nor the ceiling. `me_vita` links `sceKernelLockLwMutex` through `lock_waits.cpp`, which tries the lock first.
A free lock costs no clock read. A held one is timed on the game thread only. Before the first recorded frame every call
goes straight to the kernel. The kernel gives a program no way to ask for the holder: the mark looks for the number of a
known thread in the work area of the lock, and prints `-` without one.

### Trial switches
`reads_after_show.flag` (host: `ME_READS_AFTER_SHOW`), off by default. The display chunk and the package of a level ahead
start two ticks after a show, not in its tick. A read that the game asked for never waits. The switch tests one guess: that the
readers slow the bind.

`lock_retry.flag`, off by default. When another thread holds the heap, the game thread tries again for up to 50 us before it
sleeps. The 50 us are a guess. It works from the first recorded frame on, like the marks. It can help only when the holder
runs on another core.

Vita, MEASURED, trial 12, run 2, 24 December, 2,700 ticks from `Office_AfterCS`, three launches with `reads_after_show.flag` and three
without. It stays off: no median, p90 or time under 20 FPS changes by more than twice the spread of identical launches.
Time under 20 FPS 2.05 to 2.16 % with it, 2.24 to 2.39 % without (spread 0.15). Picture 1952 takes 47 ms with it and 65 to 85 ms without,
and one of its three launches has a picture of 157 ms.

## Why it is safe
The marks change no state of the game. A lock taken by the first try is the lock that the real call would have taken, and
every refusal goes on to the real call with the arguments of the caller. The numbers of a reader are written before the flag
that says it has ended, and the game reads them after it.

Code that only the console runs in `thread_layout.cpp`, read once more on 24 December. No comparison with the PC runs it.

| Branch | Trial 12 (30 launches, the whole Flight twice) |
| --- | --- |
| `ThreadMark::now`: run time, moves and core of the calling thread. A refusal gives zeros | ran, in the lines `tick_run` and `stream_reader` |
| `thread_name`: the name of a known thread number, for `lock_wait` | ran: `amr_render`, `amr_audio_mix`, `amr_ima_read`, `level_display`, `amr_package` and `amr_card` are named |
| `pin_threads`: also moves the card thread, which the log has started before | did not run: only with `cores.flag` |

## Proof
- `level_resident_guesses_can_wait_after_a_show` and `me_flight_package_ahead_can_wait_after_a_show` run with the switch off and
  on, and count the reads and the ticks.
- `lock_retry_ends_with_the_lock_or_at_its_limit` checks the loop of the retry. The lock itself exists only on the Vita.
- The linked program sends `__malloc_lock` to the wrapper (read in the disassembly).

## Limits and reuse
The marks of the Vita are not read yet. Mutexes of the kernel and those of `std::mutex` are not timed: their waits show only as
wall time without run time.
