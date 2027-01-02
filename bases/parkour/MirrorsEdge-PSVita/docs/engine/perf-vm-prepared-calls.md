---
title: Sort out the parameters of a script function once
kind: perf
scope: engine
status: host-proven
commits: [24dcb901, 1b3e29ce]
files: [src/core/vm_decoded.cpp, src/core/vm_decoded.h, src/core/vm.cpp, src/core/vm.h]
games: [Mirror's Edge]
---
## Problem
Script calls script about 600 times per tick in the Office fight of Flight. Each call walked the
properties of the function twice, for its parameters and for what to destroy at the end. It built
a list for 16 out parameters, and a 64-byte value for each out argument. More out parameters or
a larger argument took memory from the heap.

## Cause
The flags of a parameter never change, but the call read them from the property each time.

## Change
The decoded copy of a function (see `perf-vm-decoded-code.md`) starts with its parameters in
order, each with its offset and flags, then the locals to destroy, then the code. The list of
out parameters lies on the script stack behind the locals. An out argument is evaluated in the
slot of the parameter. Four-byte parameters come back in a register. A call allocates nothing.

The header is aligned like the following parameter records. This keeps both the records and
the owner pointers aligned on 64-bit hosts. A four-byte object operand can refer to an address
below the base. Multiply the signed unit count by eight in pointer width when checking and
reading it, since shifting a negative signed value is undefined in C++17.

## Why it is safe
Only decoded script takes this way, and only to a decoded function. A callee writes into the variable of
its caller, so each out argument is reported to `Vm::wrote` like any other store. When the argument is a
variable, the slot is destroyed and cleared again, because the callee works on the variable. A function
that is not marked as defined is left out: script skips it, although the engine runs it as an
event (`Actor.PostBeginPlay`). The comparison found this case.

## Proof
`vm_decoded_code_aligns_parameters_and_round_trips_negative_offsets` checks the layout and
a negative displacement under UBSan. The [Flight window](../../reports/g30-gpu-gxm-strset/README.md)
also exercises the default decoder on real function records.

`tools/vm_compare.py`, original path of the program before the literal names against this one: no
difference on Flight from Start to Plaza (seeds 1, 2 and 3), on the Office fight (three seeds),
and on the starts of chapters 2 to 9. It was run again on the tree with the marked fields
(`perf-awake-actors.md`), with the three routes of deaths in the Office: no difference in 17 routes.
`watched_fields_hear_every_store` fails without the report of an out argument.
Unit cases: `vm_decoded_code_skips_an_undefined_function_as_the_original_does` (failed before the
exception), `vm_decoded_code_matches_the_original`.

## Gain
### Host measurements
ARM instructions per tick, counted under QEMU on one seed, before and after:

| Route | Whole tick, median | Whole tick, p95 |
|---|---|---|
| Office fight | 5.856 M to 5.798 M | 8.972 M to 8.904 M |
| Plaza | 4.242 M to 4.205 M | 6.245 M to 6.142 M |

On the tree with the marked fields, Office fight: mean 3.569 M to 3.509 M, heaviest 10 % 6.297 M to
6.228 M. Two identical runs differ by 0.007 M and 0.013 M.

The gain is small, 1 to 2 %. Decoded copies grow from 101 KB to 113 KB in the Office.

### Vita
Not timed yet.

## Limits and reuse
Events of the engine still enter through `Vm::call`. `ME_CALLS_SLOW=1` on the host and `calls_slow.flag`
on the console take the former way.
