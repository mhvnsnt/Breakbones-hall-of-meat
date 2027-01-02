---
title: Do not trust the stored skip length when a script calls on None
kind: rule
scope: engine
status: host-proven
commits: [5197c763, 83183bde]
files: [src/core/vm.cpp, src/core/script.cpp]
games: [Alice, Mirror's Edge]
---
## Problem
After `None.Something`, the interpreter continued in the middle of another instruction.

## Cause
A context instruction stores how many bytes to skip when the object is `None`. In the cooked packages this number is
sometimes wrong: 421 of 22,174 in Alice, by hundreds of bytes in some cases, and 304 of 21,699 in Mirror's Edge.

## Change
The VM walks through the sub-expression to find its real end, and does not use the stored length. An assignment to an
array element behind `None` writes nothing. A `foreach` on `None` still reads the loop offset that follows the call.

## Why it is safe
The walker is the one that converts all scripts at load, and every script ends exactly at its stored size.

## Proof
All 10,866 scripts of Alice and 11,816 of Mirror's Edge have the exact length. Unit test
`vm_none_context_skips_exact_expression`; `amr_inspect --check-script-boundaries` counts the wrong skips.

## Limits and reuse
Check the count in a new game with the same tool. How the original engine survives these wrong values was not
established.
