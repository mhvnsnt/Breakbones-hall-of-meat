---
title: Find names and fields of a literal by its address
kind: perf
scope: engine
status: vita-measured
commits: [904c1c24, d7b4e702, 40509317, 549069bd, 02619e15]
files: [src/core/literal.h, src/core/names.h, src/core/particle_source.h, src/core/world.cpp, src/core/world.h, src/core/linker.cpp, src/core/linker.h, tests/unit/test_player.cpp, tests/unit/test_vm.cpp]
games: [Mirror's Edge, Alice]
---
## Problem
Natives read fields by name, about 3,800 times per tick in the Office fight of Flight. A read
that hit the cache still cost about 130 ARM instructions, and a name about 200.

## Cause
A caller may pass a buffer whose text has changed, so each hit compared the text again. The two
name memos also divided by the number of their buckets, and the Cortex-A9 has no divide
instruction.

## Change
`is_literal` tells whether a text lies in the read-only data of the program. Such text cannot
change and its address is not used again. For a literal, one table maps the address and the class
to the field, and another maps the address to the name. A hit is two comparisons.

The slot of a field also holds its offset, its kind and its bit. A typed read such as `get_float`
that hits does not touch the Property and makes no call.

A native also asks for a class by a literal path, such as `find_class("Engine.Actor")`. Each time the
path was put in a string, hashed and compared. A third table now keeps the answer by the address
of the literal.

## Why it is safe
Any other text takes the former path, which compares it. Both tables sit in front of the former
ones and are filled from them, so a name enters the name table at the same moment as before. A
new linker or binding revision empties the field table. On the console the test stays inside the
first segment, because the system loads the writable data elsewhere.
A slot takes the offset only from an object that has its buffer, when the layout of its class is
final.
The table of classes holds the revision of the path index. Each add, remove or change of order in the
index gives it another revision, so an old answer is not read again.

## Proof
`tools/vm_compare.py` ran the previous program on the original script path against this one. It
found no difference on Flight from Start to Plaza (seeds 1, 2 and 3), on the Office fight (three
seeds), and on the starts of chapters 2 to 9.
The same comparison passed for the slots with offsets, with and without `ME_LITERALS_SLOW`.
`ME_CHECK_NAMES=1` compares each slot with its Property: 37 million accesses in the Office fight, no
difference. Unit cases: `literal_is_told_from_a_buffer`,
`world_property_cache_rechecks_both_colliding_spellings`, `world_typed_reads_agree_first_and_again`.
For the classes, `ME_CHECK_NAMES=1` does the former lookup beside each answer: no difference in the Office
fight, seeds 1 to 3. `tools/vm_compare.py` found every script call the same on the 17 routes, the one with
deaths included. `vm_class_of_a_literal_follows_the_packages` fails when `add` or `remove` leaves the
revision alone.

## Gain
### Host measurements
ARM instructions per tick, counted under QEMU on one seed, before and after:

| Route | Whole tick, median | Whole tick, p95 |
|---|---|---|
| Office fight | 6.506 M to 5.856 M | 9.974 M to 8.972 M |
| Plaza | 4.699 M to 4.242 M | 6.781 M to 6.245 M |

The offsets in the slots came later. Host instructions, Office fight, seeds 1 to 3: the mean went
from 4.022 M to 3.974 M, and the heaviest 10 % from 6.403 M to 6.349 M. Two identical runs differ by up
to 0.013 M.

The table of classes, same scene: the mean went from 3.935 M to 3.874 M, the heaviest 10 % from 6.256 M to
6.128 M. Two identical runs differed by 0.003 M and 0.006 M.

### Vita
Timed together with the [decoded scripts](perf-vm-decoded-code.md): -4.27 ms on the median tick of the Office, spread
0.40 ms. The share of the names alone is not known.

## Limits and reuse
Apple Clang with AddressSanitizer puts instrumented strings in a separate read-only
`__TEXT,__asan_cstring` section. Check its bounds as well as `__cstring` in that build.
The same literal test covers both builds and rejects writable, local and heap buffers.

The tables take 52 KB on the console, 4 KB of it for the classes. A platform without the section marks gets `false` from
`is_literal` and keeps the former cost. So does `ME_LITERALS_SLOW=1` on the host and
`literals_slow.flag` on the console.
