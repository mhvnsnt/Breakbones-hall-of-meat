---
title: Run the hot Core operators inside the interpreter
kind: perf
scope: engine
status: host-proven
commits: [73808af6, c16585c0, 90dad8c8, 208775ae]
files: [src/core/vm.cpp, src/core/vm.h, src/core/core_operators.h]
games: [Mirror's Edge, Alice]
---
## Problem
A script expression such as `a * b` or `x < y` went through an indirect native call.
Script was about 0.107 ms of a 0.377 ms host tick on the SP00 replay (`docs/ME_SIM_PERF.md`, pass 2).

## Cause
Arithmetic and comparison operators are numbered natives in UE3. The dispatcher loaded a function pointer
and built a call for work that is one machine instruction.

## Change
- `Vm::step_native` (`src/core/vm.cpp`) switches on `inline_core_by_index_` before the indirect call: float
  and int arithmetic and comparisons, `+=`, `-=`, `*=`, vector add, subtract and scale, `Abs`, `Square`,
  bool tests, object equality, `VSize`.
- Each inline case reads its operands with the same `get_float`, `get_int` and `get_ref` as the native, so
  the bytecode position and the step counters move the same way.
- `Vm::interpret_body` handles `EX_Return` and `EX_JumpIfNot` in the statement loop, and calls a native
  condition directly.
- `copy_var` copies scalars and trivially copyable structs with `memcpy`.
- Rare handlers and error messages live in cold, non-inlined functions. The operand width (4 bytes for PC
  bytecode, 8 for console) is cached in the frame.

## Why it is safe
An index only takes the inline path when the registered native is the runtime's own Core operator. If a
game registers another function under that number, it is called normally. The inline forms are off when
profiling, so per-native counts stay true. Results are bit-exact: same operand order, no fused multiply-add.

## Proof
`ME_SIM_PERF_REPLAY=1 ME_DATA_ROOT=<root> ./amr_unit_tests me_sim_perf`: pawn, camera, challenge and VM
hashes equal before and after (`docs/ME_SIM_PERF.md`).

## Gain
Mirror's Edge, SP00, 600 ticks, medians of 4+4 interleaved runs, 73808af6 with the AnimTree work of pass 2.

| Phase | Host | Vita |
|---|---|---|
| Script | 0.1065 -> 0.1020 ms per tick (-4.2%) | not measured in isolation |

The later commits (c16585c0, 90dad8c8, 208775ae) have no isolated host figure.

## Limits and reuse
The number-to-operator mapping comes from the cooked `Core` package. Check it by name for a new game, as
`predicate_operator` does in `src/core/vm_fastpath.cpp`. It was the same in Alice (v690) and Mirror's Edge
(v536) for the operators used here. Detail: [ME_SIM_PERF.md](../ME_SIM_PERF.md).
