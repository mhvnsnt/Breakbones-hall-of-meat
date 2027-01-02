---
title: Play asks the heap for its numbers only when somebody wants them
kind: perf
scope: engine
status: host-proven
commits: [74db9ea3]
files: [src/vita/heap_log.h, src/vita/scene_app.cpp, src/vita/me_main.cpp, src/automation/me_route.h, tests/unit/test_heap_log.cpp, CMakeLists.txt]
games: [Mirror's Edge]
---
## Problem
Frames that show a new level, and one frame a minute, were longer than their work explains.

## Cause
`mallinfo` visits every free block of the heap. Play called it on the game thread for two lines of the log, `stream_usage` and
`play_heap`. Read from the frames of r13 on the console, whole Flight: 8.45 ms after each of 65 publications on average, 17.04 ms at
worst, and 5.9 to 16.4 ms in the frame of `play_heap`.

## Change
`logged_heap()` answers zeros without a visit of the heap. `heap_log.flag` on the console brings the lines back. `boot.log` says
`ME heap_log=`. The numbers of the start, of a change of chapter and of a failed load are asked for as before.

## Why it is safe
The numbers only go into the log and into the report of the automatic player. Nothing in the game reads them.

## Proof
- `test_heap_log.cpp`: without the switch the heap is not asked and the answer is zero; with it the two numbers are those of the heap.
- READ: no other reader of the two lines or of `memory` in `src`.

## Gain
| | Host | Vita |
| --- | --- | --- |
| A publication of a level | none, the host has no such walk | computed from r13: 8.45 ms on average, 17.04 ms at most |

## Limits and reuse
Without the flag `stream_usage` says `heap=0`, there is no `play_heap`, and the automatic player reports no memory. A run that measures
memory needs `heap_log.flag`.
