---
title: Attach native threads to pthread before they run C++ code
kind: platform
scope: engine
status: host-proven
commits: [94bda5aa, b4a2b3f1, be22df7a, 77c69376, ac828f30, 798fbb9f]
files: [src/core/native_thread.h, src/core/audio_stream.cpp, src/core/audio_runtime.cpp, src/core/async_level_loader.cpp, src/vita/main.cpp, CMakeLists.txt]
games: [Alice, Mirror's Edge]
---
## Problem
A worker started with `sceKernelCreateThread` shares its `thread_local` variables with the main thread, leaks memory, or
crashes when it ends.

## Cause
VitaSDK's GCC emulates `thread_local` with pthread keys. Two things go wrong:
- the pthread functions are weak symbols. If nothing else uses them they are not linked, and all threads get the same
  storage, without any error;
- a thread that pthread did not start has no OS record. The key destructors run at its end and use the missing record.

## Change
Every native worker starts with `NativeThreadScope` (`src/core/native_thread.h`): it calls `pte_osInit`, gets
`pthread_self`, and detaches at the end, after the local C++ objects are destroyed. `CMakeLists.txt` links the whole
pthread library, **after** zstd, which pulls its own weak references. At start the program runs a short test thread and
stops with an error if thread storage is not separate.

The same header holds `NativeThread`, a worker started at the place that `thread_layout.h` gives to its role, and
`WorkerSync`, a lock with its signals: kernel objects on the Vita, std on the host. The sound code uses both, so it has
no platform branch of its own for them.

## Why it is safe
Kernel threads are kept, so stack size, priority and core choice do not change. If the start of a worker fails, the
program stops instead of waiting forever for its result.

## Proof
Unit tests `native_thread_installs_vita_pte_record_before_selecting_pthread` and
`native_thread_teardown_after_locals_on_return_and_exception`; start-up test on the console.

## Gain
Correct behaviour, not speed. The 50-cycle leak test described in [TLS_LIFECYCLE.md](../TLS_LIFECYCLE.md) had no console
result in the document.

## Limits and reuse
Applies to every VitaSDK program with C++ workers. After a change of libraries, check in the final ELF that the pthread
symbols are strong.
