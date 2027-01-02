---
title: A level that returns is not read twice to prove it did not change
kind: perf
scope: engine
status: host-proven
commits: [f75bace6]
files: [src/core/linker.cpp, src/core/linker.h, src/core/file_version.cpp, src/core/file_version.h, src/core/package.cpp, src/core/package.h, src/core/level_collision.cpp, tests/unit/test_unload_keys.cpp]
games: [Mirror's Edge]
---
## Problem
After a death the console stood still for 25.4 s, and for 20.3 s after the next one. About 10 s of each was the load of
four script levels.

## Cause
A level with classes keeps its classes while the rest leaves. When it returns, its file must be the one that supplied
those classes. The check hashed every byte of the file. The first departure read the file once and each return read it
again: 19.4 MB for the two levels with classes of the Office.

## Change
`PackageFile` notes the size and dates of its file before it opens it. On the console a level that returns from the
same path with the same size and dates is accepted without that read. Any difference falls back to the content, and the
hash of the first image is then made from its file if that file was not written since. The host always compares the
content. `file_version` moved out of the collision code, which already used it for the same purpose.

## Why it is safe
Only an install writes these files on the console, and it changes the dates. The comparison of all package tables stays
on both. A changed content is still refused with the same message.

## Proof
`unload_keys_relink_reads_a_changed_source_only`: the host compares; with trusted dates the same file costs its bodies
only; a copy with the same content is compared and accepted; a file with the same path and size but one changed byte is
refused. `unload_keys_retail_field_lifetime` keeps the refusal for images from memory.

## Gain
Host: no change, it keeps the comparison. Vita: not measured. The 5.1 s between the unloads of the first and the second
death fit one read of the 19.4 MB.

## Limits and reuse
A tool that writes a package and restores its dates is not seen on the console.
