---
title: Bound the Vita boot log and collect both segments
kind: platform
scope: engine-in-game-file
status: host-proven
commits: [ffbbb2fab]
files: [src/core/card_writer.cpp, src/core/card_writer.h, src/core/me_sp01.cpp, src/core/me_sp01.h, src/vita/me_main.cpp, tools/deploy/install.py, tools/deploy/accept.py, tools/deploy/quick_console.py, tests/tool/test_deploy.py, tests/unit/test_me_save_hud.cpp]
games: [Mirror's Edge]
---
## Problem
The append-only boot log reached 623 MB on a Vita. Every launch and every story session shared its history.

## Cause
The main file and a second handle for story diagnostics both appended. A handle kept open during rotation could
continue writing the wrong segment.

## Change
One stream starts empty at launch. The worker keeps two 2 MiB segments, the older in `boot.log.prev`.
The stream reserves 32 KiB once at open. The worker saves the complete lines in this prefix, including the
launch marker, receipt, frame probe, route digest and switches. A continuation repeats them and gives their
byte count before resuming the interrupted write. Both the repeat and its marker count towards the cap.
The count is printed as `%lu`: the printf of the Vita does not know `%zu` and would write a marker that no
collector reads.

## Why it is safe
Only startup and the card writer may open a segment. Even an oversized batch is split. If the worker cannot
start, inline diagnostics stop at one segment and report overflow. The collectors check that the current
prefix matches the previous one and remove the duplicate and the continuation markers. Older two-part
logs and offsets into append-only files remain readable.

A short write or flush error makes the rotation offset unreliable. The worker leaves the previous file
alone, clears the stream error before the next write, and reports the failure at close. A failed rename
reopens the current file for append and continues the interrupted batch. If creation after a successful
rename fails, the worker tries to restore the previous name before appending.
Every host removes the previous segment before the rename, as the card of the Vita needs, so the tests run
the same path as the console.

## Proof
The Linux card tests cover an oversized batch, ten segments, a non-replaceable previous entry and a
transient OS write error using `RLIMIT_FSIZE`. After that error glibc drops the refused bytes and macOS writes
them with the next flush, so the case expects one exact text for each. What newlib does on the Vita is not checked. The deployment tests compile the real card writer and feed
its output into `install.launch_log`, `accept.collect` and `quick_console.collect`. They check the selected
probe, a timed trial with its launch marker, a mismatched prefix and legacy offsets.

## Gain
Host tests cross two, three, four and ten segments with a single launch header in the collected log.
Vita uses at most 4 MiB of card storage in normal operation. No console measurement was made.

## Limits and reuse
Once three segments are needed, the middle of the run is no longer available. A line at the beginning
of the retained tail may be incomplete. An I/O error trades the cap for continued diagnostics until
the next launch. Windows host builds use a regular file and only truncate at startup.
