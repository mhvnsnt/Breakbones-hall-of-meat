---
title: Reading or writing list[i].x behind the end leaves the list as it is
kind: rule
scope: engine
status: host-proven
commits: [e216d511]
files: [src/core/vm.cpp, src/core/vm.h, src/core/vm_decoded.cpp, tests/unit/test_vm.cpp, tools/pc_function_bench/cases_script.py, tools/pc_function_bench/host_script.cpp]
games: [Mirror's Edge, Alice]
---
## Problem
A script that read `list[5].x` of a list with 2 elements left a list with 6. The next loop over the list then found four
elements that nobody had put there.

## Cause
An element as the place of something makes the list grow when it does not exist: `list[5] = value` needs that. The word for a
member, `EX_StructMember`, asks for the place of the element too, also to read it. Ours could not tell the two.

The PC can. The word for a member (0x0113FC00) sets a mark when the word after it is an element of a list, and takes the old
mark back afterwards. The element (0x0114B250) does not grow a marked list.

## Change
The machine has the same mark, `fixed_lists_`, in the original words and in the decoded ones.

- `list[i].x`, read or written, never grows the list. The mark does not ask whether the member is written. A value that is
  written there is lost, with a line in the log.
- `list[i] = value` and `list[i]` as an out argument grow the list as before.
- Elements that an assignment adds on the way get the defaults of their struct. The one that was asked for stays at zero, as
  in the loop of the PC (0x0114B370 to 0x0114B38F). Ours gave it the defaults as well.
- The mark stays on for all that runs below the member, so for the index too.

## Why it is safe
Only an element that does not exist takes the new way. For an element that exists nothing changes. A script that counted on
the longer list would not work on the PC either. The last new element is written whole by the assignment that asked for it.

## Proof
MEASURED on the Mac host.

- Bench against the opcodes of the PC, 4,000 inputs each: `list_element`, `member_place`, `member_read` and `member_written`
  are the same bit for bit. The old program differs on 1,058, 2,237, 2,237 and 2,237 of them.
- Unit case `vm_member_of_a_missing_element_leaves_the_list_as_it_is`, on the original and the decoded words. It is red
  with the old machine, and red with a machine that gives the last element its defaults.
- How often the game does it, counted with a line in the log: never on a whole Edge up to its last line, a whole Flight and
  the combat part of the training. About 1,600 elements with defaults were added on Edge and Flight, all by the assignment of
  a whole element. The Flight is the same game, step for step, as without the change.

## Limits and reuse
The change repairs a rule, it does not repair a fault that a player has seen in the levels we play.

One difference stays: `x = list[9].y` leaves `x` as it was on the PC when there is no such element, ours writes zero. The
bench case starts from zero for that reason. No level we play does it, see the count above.

The rule is one of the engine, so it holds for every game on this machine. Alice was not played with it.
