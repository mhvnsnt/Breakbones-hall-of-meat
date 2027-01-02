---
title: Replace a hot script function by C++ only when its bytecode is recognised
kind: perf
scope: engine
status: host-proven
commits: [f0f8e6db, 90dad8c8]
files: [src/core/vm_fastpath.cpp, src/core/vm.cpp, src/core/objects.h]
games: [Alice, Mirror's Edge]
---
## Problem
A few small script functions run hundreds of times per frame, for example the predicates that ask whether
a bot is walking or whether input is ignored.

## Cause
Interpretation cost only. The functions are correct and small, but they are called from inner loops.

## Change
`src/core/vm_fastpath.cpp` holds a table of functions: path, 64-bit fingerprint, position of each property
operand in the bytecode. At boot, `Vm::configure_fast_paths`:
1. finds the function by path and hashes its bytecode. Object references and names are hashed as text, so
   the hash does not depend on load order;
2. rejects it when the hash differs, when an operator is not the expected Core one, or when a property has
   another type, size or offset;
3. stores the operands found in this package and sets `Function::fast_body`.

`Vm::process_internal` then runs the C++ body when the call starts at instruction 0 with valid storage, and
interprets otherwise. Mode `check` runs both and compares the result, the step counters, the locals and the
last property address. It is the way to accept a new body.

## Why it is safe
Nothing is replaced by name alone: a patched or different package fails the fingerprint and is interpreted.
Off while profiling. A body must have no output other than its return value and must not call something a
subclass can override, unless the target is checked at run time.

## Proof
`amr_world --vm-fastpath check` counts mismatches over a run; unit tests in `tests/unit` cover modes and
statistics. Mirror's Edge switches the table on by itself (`me_fast_paths_pending_`); Alice keeps it off
unless `vm_fastpath 1` is set.

## Gain
| Scene | Host | Vita |
|---|---|---|
| Any | not measured in isolation | not measured in isolation |

90dad8c8 is one of many changes between builds Q12 and Q13; script on the rooftop tape went 8.080 -> 7.900
ms per frame there (Vita, `q13-de5b019/hardware-report.md`). That is a whole-build difference.

## Limits and reuse
The table is per game: six functions of Alice, three of Mirror's Edge and two of `Engine.PlayerController`.
The method is general. Profile first, then add a function only if `check` stays at zero mismatches. The two
`Engine` functions were only fingerprinted on GOG 41238.
