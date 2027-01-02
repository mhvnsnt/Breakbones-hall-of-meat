---
title: Write the text of a spawn trace only for a reader
kind: perf
scope: engine
status: host-proven
commits: [29b43210]
files: [src/core/kismet.cpp, src/core/animtree.cpp, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
The tick in which a factory creates a policeman of the Office fight ran 15.2 M host instructions. The
ticks around it run about 4 M.

## Cause
Two things in that tick were repeated or read by nobody:
- the factory wrote a report of each new pawn as text, then dropped it when no trace was open;
- each tree of the pawn looked up the tick fields of its 90 nodes by name, although the class of a node
  decides them.

## Change
The report is written when a trace is open. The row of a node class keeps its tick fields after the first
lookup.

## Why it is safe
The report reads the pawn and changes nothing. The tick fields belong to the class and the row leaves with
it, like the fields that the row already held.

## Proof
`tools/vm_compare.py` ran the program before and after on 17 routes: Flight from Start to Plaza, the Office
fight and the Office with deaths (seeds 1, 2 and 3 each), and the starts of chapters 2 to 9. Every script
call was the same.
`me_sp01_factory_trace_has_its_text_only_for_a_reader` opens a trace and looks for each line of the report.
It fails when the report is left out.

## Gain
### Host measurements
Mean of seeds 1 to 3 for the tick of the arrival (frame 1428): 15.17 M to 14.13 M instructions. Two identical
runs differ by up to 0.22 M there. The mean of all ticks does not change.

### Vita
Not timed yet. The fit gives 5 ms for that tick, COMPUTED.

## Limits and reuse
There is no switch: a trace gives the same lines as before.
