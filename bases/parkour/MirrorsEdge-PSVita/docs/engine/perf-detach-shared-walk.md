---
title: One walk of the class graph for all levels that leave together
kind: perf
scope: engine
status: host-proven
commits: [553a4d5c]
files: [src/core/linker.cpp, src/core/linker.h, src/core/streaming.cpp, src/core/me_sp01.cpp]
games: [Mirror's Edge]
---
## Problem
The script levels that leave after a death stopped the console for 15.4 and 10.2 s. On the host 238 of 313 ms were the
question which objects of a level with classes must stay.

## Cause
The question was asked about 20 times for four levels: before the plan, before the drop, in the plan and in each
collection. Every time it read all classes, functions and defaults of the session again, bytecode included.

## Change
- `Linker::index_code` reads the code of the packages that never leave once, at the end of the streaming setup. It keeps
  the instances that this code names. Defaults are read at each walk, because script changes them.
- `Linker::SharedPreflight` marks a stretch in which nothing leaves or arrives: one walk answers for all levels in it.
- The walk for foreign packages runs only when one of them could leave and is not held yet.

## Why it is safe
The kept part is bytecode and class layout, which nothing writes after the link except the collection. It takes the
objects that leave out of the lists. A shared walk ends with its scope, before the first level leaves.

## Proof
In a comparison build the old walk ran behind each of the 12 answers of the two-death route: same objects kept, same
objects removed, same dependencies, same refusals. The route ends in the same state on the same frame. The counts of
`unload_keys_retail_field_lifetime` do not change.

## Gain
Host (Mac, `flight-office-deaths.route`): 238 and 226 ms become 26 and 19 ms for the two deaths. Vita: not measured.

## Limits and reuse
Code that writes a reference into bytecode after the streaming setup must call `index_code` again.
