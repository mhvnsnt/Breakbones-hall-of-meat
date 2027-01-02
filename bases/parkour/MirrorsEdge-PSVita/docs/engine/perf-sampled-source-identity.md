---
title: Check cooked files against samples of the source, not the whole source
kind: perf
scope: engine
status: host-proven
commits: [73faea39, 04812d8a, e25c55fc, 9fc8f283]
files: [src/core/level_collision.h, src/core/level_collision.cpp, src/core/cache_hash.cpp, src/core/me_world.cpp, src/core/me_sp01.cpp]
games: [Mirror's Edge]
---
## Problem
At boot the console hashed 328,815,694 bytes of packages, only to prove that the collision files were cooked from
them. The collision phase took 35,139 ms (cold start of SP01, build Q12).

## Cause
A cooked file is valid for one exact source. The simple proof, a full SHA-256 of each source, is a full card read.

## Change
The cook writes a receipt with the full hash, the size, and hashes of a few samples of each source. The console
reads only the samples and the sizes. When they match and the revision is the same, the full hash of the receipt is
trusted. A file named `alc3.strict` in the data folder forces the full check.

## Why it is safe
It protects against the real mistakes: another version of the game, a partial copy, a cook from another revision. It
does **not** detect a changed byte outside of the samples. The cooked files keep their own checksums.

## Proof
Unit test `alc3_me_sampled_sources_preserve_cook_keys_and_reject_stale_images`: with an unchanged source, the key is the same
and no full read is done. A byte changed at the start, in the GUID, in the middle or at the end gives another key, and the
old cooked file is refused.

## Gain
| Scene | Host | Vita |
|---|---|---|
| SP01 cold start, bytes hashed | not measured | 328,815,694 -> 0, with 331,776 bytes sampled |
| SP01 cold start, collision phase | not measured | 35,139 -> 4,160 ms (Q12 to Q13, whole builds) |

Source: `q13-de5b019/hardware-report.md`. Other changes shipped in Q13, but the hashed bytes are counted directly.

## Limits and reuse
Useful for any derived file. The source on the console must not be edited by hand.
