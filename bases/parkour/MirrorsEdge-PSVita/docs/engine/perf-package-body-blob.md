---
title: Cook the package bytes the parsers read into one blob
kind: perf
scope: engine
status: host-proven
commits: [6c35186a, 526a9b61, 24cbf60a, 9c57c685, a612ac3190, d6b1dab640, bf1d5761f2, 414cf5a0eb, 050cc91e49]
files: [src/core/body_blob.h, src/core/body_blob.cpp, src/core/body_blob_cook.cpp, src/core/package.cpp, tools/body_blob_format.py]
games: [Alice, Mirror's Edge]
---
## Problem
Starting a level read the packages with thousands of small card reads: 3,543 reads and 33.61 MB for the nine
startup packages of Alice, of which 12.26 MB were really used to create objects (6c35186a, 9c57c685).

## Cause
UE3 creates an object by parsing the first bytes of its export. The exports are spread over the file, and each jump
of the reader pulls bytes nobody uses. On the Vita the card gave 3.0 to 3.8 MB/s (console run att9, 9c57c685).

## Change
An offline tool writes `<package>.amb` (magic `AMB1`) with exactly what the parsers will ask for, in three sections:
tables and per-export index, field bodies, first bytes of each instance. Each section is LZ4 blocks of 64 KiB, read
in sequence. The reader API did not change, so no parser changed. Packages without a blob use a 16 KiB read window,
and 1 KiB after a jump.

All workers and the owner share a limit of 24 open package and blob streams. Binding a blob keeps
the package stream eligible for normal LRU eviction. Instance prefixes can still need that stream
when the game thread publishes a level.
A cold read outside the saved window reopens it after checking the file version and size. Eviction preserves
the window, cursor and byte counts. Releasing bodies closes the blob but keeps the raw stream eligible for eviction.
A later instance read can reuse it without reopening the package. Rest closes it.

Each reader serializes its own cursor and window. A RAM hit updates an atomic recency stamp.
Only slot reservation, pinning and removal share the pool mutex. A 25th disk request
waits if all slots are busy. Closing streams still occupy a slot until close returns.
The Windows stat adapter uses a temporary descriptor to identify the volume. A path check
rejects missing files first, then the adapter runs with a slot reserved.
Cold misses can add a stat, open and seek on the calling thread. The first capped host build
raised physical opens on SP01b boot from 68 to 106 and held the mutex across disk reads.
The revised pool performs all file operations outside that mutex.

On Vita, each AMB open or reopen sets `_IONBF` before the first seek. The August 2026
VitaSDK (newlib 64aa7aa3, used for v0.0.4) defaults to 1 KiB on both backends.
The November 2026 SDK (newlib 2e428297) uses 64 KiB for loose files
(`st_blksize = 0x10000`) and 1 KiB for `.mepak` entries served by `funopen`.
Unbuffered stdio avoids the second buffer on both SDKs. The package window handles
the 236-byte header and the table (12 bytes per block). A section requests only the
stored bytes beyond its cached prefix. Each uncached 64 KiB compressed MPK1 block
still needs its own archive read and decode.

A parked packed stream releases its archive reference. Keep the archive mounted while readers
need it. A changed generation fails the version check. An open or stat failure allows one more
attempt on the next request for that section. A short read, failed seek, identity mismatch,
CRC or codec failure disables the section immediately. Other sections stay usable. The loader
falls back to the original package. A successful range read preserves an earlier package error.

## Why it is safe
The header holds the revision of the core sources, the pack identity and the package size, and each block has a
CRC. A missing or stale blob logs once and falls back to the package. The index is produced by the same function
that decides what to read at run time, so both agree.

## Proof
900 raw state rows are identical with and without the blob; 30,160 objects and 8,167,139 property bytes counted the
same (6c35186a). For Mirror's Edge the graph hash is identical (526a9b61).

The host test `body_blob_stream_file_limit` loads 36 packages with blobs. Peak open streams fell from 72
to 24, with none left open after body release. The tests hold 24 pins, block a close while the
other 23 slots are reserved, and check that the next waiter wakes only after the close returns.

Windows host, real menus enabled, forced zone requests. Boot counts cover the package.cpp
stdio probe through 30 ticks, including animation pack attempts. The SP01a run covers 48
zone changes and 448 load/show events. SP01b runs use a 60-second target at each simulated
read rate. The number of completed requests varies and some zones time out.

| Probe | Base 34b4f1e2 | 93986450 (16, park at bind) | 24, keep at bind |
|---|---:|---:|---:|
| Boot TITLE | 58 | 72 | 67 |
| Boot SP01a | 74 | 119 | 116 |
| Boot SP01b | 68 | 104 | 103 |
| SP01a main-thread opens per event | 448/448 | 704/448 | 448/448 |
| SP01b main-thread opens, 3.5 / 8 MB/s | 2 / 2 | 3 / 3 | 4 / 4 |
| SP01b main-thread lock waits above 0.2 ms, both rates | 0 | 0 | 0 |

The base already opens files inside ticks. The 24-slot pool recovers the base ratio
on SP01a. SP01b still reopens a stream for an instance prefix during publication.
A second run stopped after six zone changes (60 load/show events, one zone timeout
per run). At both rates the main thread made one open in the base and two in each
capped build. Worker opens at 3.5 / 8 MB/s were 75 / 76 in the base, 106 / 107 with
16 slots and 75 / 76 with 24. Card latency remains unmeasured.

## Gain
| Scene | Host | Vita |
|---|---|---|
| Alice, 9 startup packages | 3,543 -> 40 reads, 33.61 -> 5.49 MB | not measured in isolation |
| Mirror's Edge boot table, 2026-12-16 | 4,388.219 -> 3,140.288 (better reads) -> 1,547.526 ms (blob) | not measured in isolation |

## Limits and reuse
The [00.05 format check](format-cooked-file-identity.md) preserves the published
v0.0.4 identity for the audited inputs. This includes ANP1. With the private trial
switch alone the old animation packs were rejected and boot reads rose from
1,091 to 1,675 on SP01a and 979 to 1,541 on SP01b. Keep testing both chapters
with their original packs. See [ME_BOOT_PERF.md](../ME_BOOT_PERF.md).
