---
title: What differs between package 536 and package 690
kind: format
scope: engine
status: host-proven
commits: [e02e2719, 5197c763]
files: [src/core/package.cpp, src/core/linker.cpp, src/core/script.cpp, src/core/instance.cpp, src/core/linker.h, tools/me_unpack.py, tools/amr_unpack.py]
games: [Alice, Mirror's Edge]
---
## Problem
Two UE3 games three years apart do not share the same file layout, and one wrong field shifts everything after it.

## Cause
Epic changed the package format often, and each studio froze its own version. The version and licensee numbers are in the
first bytes of the package.

## Change
The loader chooses a profile from these numbers (`GameProfile` in `src/core/linker.h`).

| | Mirror's Edge PC, 536 / licensee 43 | Alice Xbox 360, 690 / licensee 0 |
|---|---|---|
| Byte order | little | big |
| Compression | LZO1X, blocks of 131,072 bytes | LZX (zlib in the PS3 files) |
| Object reference in bytecode | 4 bytes, in memory too | 4 bytes in the file, 8 in memory |
| Each export | has a list of 12-byte component records | no such list |
| Boolean tag | 4 bytes | 1 byte |
| Byte property of enum type | no enum name in the tag | value written as a name |
| Latent action in a state frame | 4 bytes | 2 bytes, after a 64-bit mask |
| Textures not in the package | in another `.upk` | `.tfc` files |

Jump targets in bytecode are offsets **in memory**, so a script must be converted with the original memory size of each
instruction, then its targets translated.

## Why it is safe
Each parser must end exactly at the size written in the export table. The tools count every mismatch and stop.

## Proof
Exact ends for 56,018 fields and 10,866 scripts of Alice; 51,977 fields and 11,816 scripts of Mirror's Edge; no unknown
property in either ([UE3_COMPATIBILITY_MATRIX.md](../UE3_COMPATIBILITY_MATRIX.md)).

## Limits and reuse
Start a new game here: run `amr_inspect` and `amr_instances` on its script packages, and fix the parser until there is no
mismatch. A later public version of the engine is a hint, never a proof. Detail: [ME_GOG_41238.md](../ME_GOG_41238.md),
[KNOWN_DIVERGENCES.md](../KNOWN_DIVERGENCES.md).
