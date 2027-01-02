---
title: Take a context and a call by name without a detour
kind: perf
scope: engine
status: host-proven
commits: [9b6a7744]
files: [src/core/vm_decoded.cpp, src/core/vm_decoded.h, src/core/vm.cpp, src/core/vm.h, tests/unit/test_vm.cpp]
games: [Mirror's Edge]
---
## Problem
In the Office fight of Flight, scripts make about 300 calls to scripts and 230 calls to natives by name per
tick. Nearly every one goes through another object, `a.b()`.

## Cause
The decoded scripts (`perf-vm-decoded-code.md`) had no operation of their own for a context or a call by name.
Both went to the general dispatch, which returns its value through memory. A call by name built its name and
found its last target from its own address each time.

## Change
The decoded code has three more operations: a context, a call by name, and a call of a native given by its
address. The first two are handled where a value, an object or a byte is wanted, so the answer comes back in a register.
A call by name holds the number of an entry in a table of 512. The entry keeps the class, the
state and the function of the last call from this place.

## Why it is safe
The entry is used only when the object has the same class and is in the same state at that moment. The
state is read before the arguments run, as before, so an argument that changes the state does not change
the function. A new decode clears the entry. An unloaded level clears the table with the other call tables.
Through `None` the arguments do not run and the value is zero.

## Proof
`tools/vm_compare.py`, the tree before the prepared calls against this one: every script call, write and log
the same on 17 routes (Office, Flight and the deaths route with seeds 1 to 3, starts of chapters 2 to 9).
Unit case `vm_calls_follow_the_object_and_its_state` plays nine traps on the original path and on the
decoded one, with each switch on and off. It fails when the state is not checked, when the class is not checked,
when the state is read after the arguments, when the arguments of `None` run, and when the value of `None` is not zero.

## Gain
### Host measurements
ARM instructions per tick, counted under QEMU, Office fight, seed 1, over the
[prepared calls](perf-vm-prepared-calls.md):

| | Before | After | Identical runs differ by |
|---|---|---|---|
| Mean | 3.509 M | 3.488 M | 0.007 M |
| Heaviest 10 % | 6.228 M | 6.201 M | 0.013 M |
| Interpreter, mean | 428 k | 392 k | 0 |

### Vita
Not timed yet.

## Limits and reuse
`ME_CONTEXT_SLOW=1` on the host and `context_slow.flag` on the console give the former operations.
