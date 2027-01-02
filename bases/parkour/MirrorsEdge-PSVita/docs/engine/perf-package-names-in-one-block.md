---
title: Keep the names of a package reader in one block
kind: perf
scope: engine
status: host-proven
commits: [cb868db5]
files: [src/core/name_block.h, src/core/names.h, src/core/stream.h, src/core/package.cpp, src/core/package.h, src/core/async_package_loader.cpp, src/vita/me_main.cpp, tests/unit/test_name_block.cpp]
games: [Mirror's Edge]
---
## Problem
A reader thread prepares each level ahead of the game. It asks the heap for memory 4,400 to 5,700 times per level, and the
game thread frees thousands of these pieces in the one tick that takes the level over. The heap of the Vita has one lock
without an order of priority, so each of these calls can make the game thread wait.

## Cause
The private name table of a package kept each name as two strings and a node of a map. 2,100 to 2,700 names per package made
3,400 to 4,250 of the calls. The text of each name was also made once more, 700 to 900 calls, only to be looked up. At the
takeover the lower case of each longer name was one more temporary string on the game thread.

## Change
`NameBlock` holds the text of all names in one block, with one list of places and one index. `parse_maps` adds up the
lengths first, so each of the three is allocated once. A name goes from the bytes of the file to the block without a string
of its own. The takeover makes the lower case of each name in one string that it keeps. The table of the game itself is as
before.

## Why it is safe
The rules of the table did not change: ASCII case is ignored, the first spelling stays, `None` is 0, indices follow the
order of arrival. The game thread adds the names to its own table in the same order and in the same slices.

## Proof
- `name_block_opens_every_package_like_the_strings` opens all 1,350 package files of the staged game both ways: the same
  texts, indices, imports, exports and classes for 1.3 million names, and the same table of the game after all of them.
- `name_block_gives_the_indices_of_the_table`: 20,000 random names with both cases, bytes above 127 and zeros.
- `name_block_reads_the_text_of_the_file`: ANSI, UTF-16, empty, several final zeros, a length beyond the end.

## Gain
Host, calls to the heap. The takeover is the second one of the same package, whose names the game knows.

| Package | Reader, new | Takeover on the game thread, new + free | Free in its last tick |
| --- | --- | --- | --- |
| `Escape_R1` | 5,356 to 325 | 5,647 to 12 | 4,179 to 7 |
| `Escape_R1_Spt` | 5,339 to 353 | 5,626 to 12 | 4,144 to 7 |
| `Escape_R1-R2_Slc` | 4,386 to 276 | 4,661 to 12 | 3,389 to 7 |
| `Escape_Plaza` | 5,673 to 524 | 5,813 to 12 | 4,237 to 7 |

The tables of the 1,350 files take 46 MB instead of 121 MB in all.

Vita: not measured.

## Limits and reuse
`names_apart.flag` (host: `ME_NAMES_APART`) brings back the strings. The reader counts the table in its limit of 32 MiB, so
a package near the limit can now prepare a little more. A view of a name in a block is good until the next name.
