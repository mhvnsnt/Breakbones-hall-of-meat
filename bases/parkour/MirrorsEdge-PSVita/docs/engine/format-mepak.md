---
title: Stripped PC packages and seekable MPK1 chapter archives
kind: format
scope: game
status: host-proven
commits: [735b39518, df1ac8185]
files: [tools/me_strip_upk.cpp, tools/upk_stripper.h, tools/me_pack_container.cpp, src/core/mesh.cpp, src/core/collision.cpp, src/core/level_collision.cpp, src/core/vfs.cpp, src/core/lz_block.cpp, src/vita/me_chapter_mount.h, src/vita/me_main.cpp, src/vita/mirror_file.h, tests/unit/test_upk_stripper.cpp, tests/unit/test_mepak_vfs.cpp, tests/tool/check_mepak_flight.py]
games: [Mirror's Edge]
---
## Problem
A staged chapter repeats packages, collision and object bodies in several zones. PC render and sound data
also survive their conversion to the console formats. The game still seeks into the packages during play.

## Cause
The linker needs stable table indices, tagged properties and some native bodies. Collision identities
include the source size and digest. A test for a change to console kDOP decoding also used export size as
a shortcut, so removing a PC render buffer could change a key even with unchanged geometry.

## Change
After all loose cooks, copy the v536/43 tables through the end of the export map. Rewrite only serial sizes
and offsets. Keep fields and required native bodies whole, and keep the bounds after the static mesh prefix.
Regenerate AMB1 bodies with a chapter stamp and update the validated ALC3 source keys and samples.
MPK1 stores one payload per SHA-256 digest and indexes the paths by hash and spelling. Independent 64 KiB
LZ4 blocks have a CRC each. Already compressed AMB, VTP and VAP assets use direct reads.

Lookup folds up to 256 path bytes on the calling thread's stack before taking the mount lock.
Longer names use a temporary string. Relative names borrow the folded path. Hash matches still
compare the full spelling with ASCII case and slash folding. The loose directory cache compares
the original spelling and owns every key it retains.

The shared LZ4 decoder copies short literals and disjoint matches with fixed-size loads and stores.
For lengths 4 through 16 the first and last words can cover the same bytes. Both stay inside the
checked run. Matches that repeat bytes produced by that same match keep their forward byte loop.

## Why it is safe
The wide-index flag versions a correction to the big-endian console reader. For every Mirror's Edge package
the collision cook takes the separate little-endian `parse_pc_collision` path. It requires eight bytes per
triangle and has always read three vertex indices and a section as unsigned 16-bit values with range checks.
An index above 32767 therefore needs no change of decoder or key. The console trace metadata reader skips
these packages, so its missing-data fallback could only add a spurious `kdop-u16-1` suffix. Returning false
for this profile leaves the other game's fallback intact. It says nothing about the maximum PC vertex number.

## Proof
Compared all exports in 239 Flight package paths (67 unique packages) before and after stripping. The host
read back all 2,238 packed paths by SHA-256. Seeds 1, 2 and 3 reached Plaza with no deaths in loose,
stripped and packed runs. Player, camera and state traces matched byte for byte per seed. The three
final world hashes were `4ab73412cb0345d4`, `f8a8a0f87f2d8488` and `d410ffdfca95ad2f`.
Those hashes were measured before the g22 CPU and reflection merges. At `dde2e5419`, the same
unpaced archive reached Avenue at ticks 14,067 and 14,066 on two seed 1 runs. With the recorded
Flight read schedule, loose, stripped and packed traces matched for all 17,421, 17,457 and 17,329
ticks respectively. Final world hashes were `c983ea75a562809e`, `1a4b364fed6572d0` and
`d009ee234e92103e`. All nine scheduled runs reached Plaza without a death.

The g20 Flight stage went from 3,932,322,876 to 719,587,152 bytes with all nine zone scenes retained.

For the lookup and decoder change against `34b4f1e2`, pack the loose Flight E0 directory with
`me_pack_container --verify` and compare every read to its loose file. The host matched all
250 files (320,720,326 bytes). Under Unicorn 2.1.4, Cortex-A9 Thumb code from VitaSDK GCC 15.2
at `-O3 -mfloat-abi=hard -mfpu=neon` decoded all 4,366 compressed blocks with the same bytes.
Dynamic instructions including the SDK memcpy fell from 1,440,484,876 to 1,150,405,888.
25 blocks used more instructions (at most 5%). No compressed file used more in total.
These counts exclude card I/O, CRC and scheduling. Run the `mepak_vfs` tests for short runs,
invalid lengths, path boundaries and readers pinned across remounts.

## Limits and reuse
Cook collision, sound and scenes before stripping. Keep original packages for future cooks. A new profile
needs its own native-body audit. Each MPK1 archive must fit in a signed 32-bit file length. Two shared
reader slots use 192 KiB of scratch each. Loose files win, and a loose_files.flag at the data root disables
mounting. Host tests do not establish console memory headroom or boot time.

Only compressed archives share the two heap slots. The last archive or reader releases them. Loose opens
skip the override probe when there are no mounts. Directory enumeration uses a parent hash index and
prefers loose spelling when names differ only by ASCII case. A separate sp01a.mepak mounts at the data
root because the prologue reads both sp01_z0 and sp01_z2. A failed mount is logged before leaving boot
or returning to the title screen.

Both reads of `levels.mirror` go through the VFS. The mirror test reads the sky, closes that stream,
then reopens the archive member to read vertex frames across a block boundary. It repeats the same
sequence with a loose override containing a different final frame.
