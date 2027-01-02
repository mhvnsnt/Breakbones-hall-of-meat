---
title: Decode a script once into a copy at the same offsets
kind: perf
scope: engine
status: vita-measured
commits: [bae35281, c90972c8]
files: [src/core/vm_decoded.cpp, src/core/vm_decoded.h, src/core/vm_inline.h, src/core/vm_trace.cpp, src/core/vm.cpp, src/core/vm.h, src/core/objects.h, src/core/linker.cpp, src/vita/me_main.cpp, tools/vm_compare.py]
games: [Mirror's Edge]
---
## Problem
In the Office fight of Flight the interpreter ran about 7,100 expressions per tick, at 109 host
instructions each. An expression looked up its operand by index, asked the property for its
type, and wrote the result through memory, also for an int or a bool.

## Cause
The bytecode says which variable to read, not its size or kind. The interpreter found that
again at every run.

## Change
A script that has run 16 times gets a second copy of its code. The copy has the same length and
the same offsets, so jumps, state labels and `Frame::ip` keep their meaning. An operand that is
an object index becomes the address of the object. A token becomes one that says the size of the
variable, or that joins two or three tokens (a bool variable, `a.b` of a local, `x = y` of four
bytes, a Core operator). Four-byte results come back in a register. A token without a decoded
form is read from the original code, which stays as it was.

## Why it is safe
An operand that may leave the memory keeps its original form. `Vm::forget_decoded` makes every
copy out of date when a package leaves or an operator is replaced, and the linker does so for a
script in which it clears a constant. A replaced copy is freed only when no script runs. A
decoded operator is used only for the Core native that the token named.

## Proof
`tools/vm_compare.py` runs one command on both paths at the same time. For each script call it
compares the function, the object, the steps, the calls, a digest of the result, parameters,
locals and every property of the object, the last address, and the log. Every N calls it compares
every object of the game. No difference on Flight from Start to Plaza (seeds 1, 2 and 3,
about 3.2 million calls each), on the Office fight (three seeds), and on ten seconds from the
first checkpoint of chapters 2 to 9.
Unit cases: `vm_decoded_code_matches_the_original`,
`vm_decoded_code_follows_a_new_operator_and_a_cleared_script`,
`vm_decoded_code_outlives_a_frame_that_runs_it`.

## Gain
### Host measurements
ARM instructions per tick, counted under QEMU on one seed, before and after:

| Route | Whole tick, median | Whole tick, p95 | Interpreter, median | Interpreter, p95 |
|---|---|---|---|---|
| Office fight | 6.721 M to 6.506 M | 10.251 M to 9.974 M | 724 k to 480 k | 976 k to 656 k |
| Plaza | 4.863 M to 4.699 M | 6.963 M to 6.781 M | 534 k to 354 k | 739 k to 518 k |

The copies take 101 KB in the Office (501 scripts) and 75 KB at Plaza.

### Vita
Office, 90 s, three runs with the decoded scripts and the [names by address](perf-literal-names.md), three without
both, over bd73f32b, taken in turn. The spread is the largest difference between runs of one arm. The two changes were
switched together, so their shares are not known.

| Phase | Median, ms | Spread | p90, ms | Spread |
| --- | --- | --- | --- | --- |
| Script | -2.52 | 0.14 | -3.58 | 0.30 |
| Tick | -4.27 | 0.40 | -5.75 | 1.71 |

The frames under 20 FPS fall from 14.8 - 17.5 % to 8.3 - 8.9 %.

## Limits and reuse
Mirror's Edge uses the decoded path by default. Alice stays on the original path until it has
been compared. The switch is `Vm::configure_code`, `ME_VM_ORIGINAL=1` on the host and
`vm_original.flag` on the console. The detailed profile (`perf::on`) times the original path.
