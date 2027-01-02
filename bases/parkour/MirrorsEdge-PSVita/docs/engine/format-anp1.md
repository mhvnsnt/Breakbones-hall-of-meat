---
title: Shared ANP1 animation packs and chapter texture reads
kind: format
scope: game
status: host-proven
commits: [10628662aa3cbd845a2719cb6f3988dba2aea41e, b09a5959817ab37efdcbe7b93fb6aa427b525856]
files: [src/core/animtree.cpp, src/core/me_sp01.cpp, src/core/package.cpp, src/core/package.h, src/vita/level_resident.cpp, src/vita/level_resident.h, src/vita/me_hud_gxm.cpp, src/vita/me_hud_gxm.h, tools/me_animation_pack.h, tools/me_pack_container.cpp, tools/me_stream_pack.cpp, tools/deploy/mepak.py, tools/deploy/recipes/cook.sh, tools/deploy/recipes/complete.py, tests/tool/test_release_complete.py, tests/tool/test_mepak_deploy.py, tests/unit/test_level_resident.cpp, tests/unit/test_me_ui_pack.cpp, tests/unit/test_mepak_vfs.cpp]
games: [Mirror's Edge]
---
## Problem
Chapter startup compressed hundreds of animations and repeatedly sought through texture files.
Putting all animations into each chapter would duplicate the common packages on the card.

## Cause
Startup retains native data before releasing packages. Each launch repeated the same work to find
and compress sequence tails. The HUD opened each texture to size its allocation and again to upload it.
Level images were written by name and read one at a time in the order they became resident.

## Change
Cook one `plain/animations.anp` for `TdGame`, `TdSharedContent` and `TdSpContent`. The local index
contains the other packages and records the three common digests. Streamed chapters write it
to `E0/plain/animations.anp` with the level pack. Edge has no level pack. Run
`me_stream_pack --edge-animations ROOT` after `--shared-animations ROOT` to write
`sp01_z0/plain/animations.anp` from the final Edge packages. Both zones use that directory.
The release checks both index CRCs, roles, boot stamps, matching revisions and common digests.

For [MPK1 archives](format-mepak.md), run `me_pack_container --animations shared ROOT` and
`me_pack_container --animations edge ROOT` in the base input tree. Run
`me_pack_container --animations chapter ROOT` on each streamed chapter after stripping has set its
final export tables and `me-boot.id`. Store ANP1 directly in MPK1 to avoid a second compression pass.

| Part | Layout in file order |
|---|---|
| 240-byte header | Four bytes `ANP1`, three 32-bit words for shared flag, row count and CRC32, 64 bytes each for the local boot stamp and `AMR_COLLISION_REVISION`, then three 32-byte SHA-256 digests in the package order above |
| 40-byte row | 64-bit package name hash, then eight 32-bit words for zero-based export index, serial size, omitted prefix length, native start, absolute file offset, stored length, payload CRC32 and mesh flag |
| Payloads | Sequence tails or skeletal mesh bodies in package and serial offset order, using the existing native encoder's Zstandard output when smaller |

The cook writes the little-endian structs directly. Rows are strictly ordered by package hash and
export index for binary search. Startup visits selected assets by package and serial offset.
Each open pack has one forward window of up to 128 KiB. Large entries span windows and go straight
into the retained allocation. The windows and indexes are released at the end of startup retention.

`MeHudGxm::load_ui_pack` reserves aligned space for mip zero from MEUI1. One VFS open and read per
VTX1 supplies the mip table and pixels. Check the file size, format, mip ranges, alignment, byte
counts and base dimensions before uploading mip zero.

`me_stream_pack` writes images in order of first use by level and keeps the existing pool placement
order. `Resident::load` sorts only new images by file offset. Combine non-overlapping spans up to
256 KiB with gaps of at most 4 KiB and word-aligned relative offsets. Copy each image to its assigned
address or swizzle it in bands. Single images keep their direct or tiled read path.

## Why it is safe
A valid chapter index is required even for shared hits. Each file must match its own stamp, role
and revision. The header CRC covers the header with its CRC field zeroed followed by all rows.
Reject more than 8,192 rows, invalid ordering, impossible sizes or out-of-file spans. Each common
digest covers the export index, serial size and native bytes of each eligible export in file order.
This permits unrelated UPK offsets to move while detecting changes to the common assets.

Check the common digest for the requested package, the export size and kind, and the stored bytes'
CRC before publishing an entry. A miss or failed check falls back to the existing UPK retention
path. Asset selection and decoding stay the same. A failed level read cannot publish a partial chunk.

## Proof
`mepak_animation_shared_delta_stream_and_fallback` checks the shared and chapter paths, retained
bytes and fallback. `mepak_animation_payload_never_uses_a_second_codec` checks MPK1 storage.
`me_hud_base_mip_one_pass_matches_the_cooked_texture` compares mip bytes.
`level_resident_first_user_layout_and_coalesced_reads` fails on the g26 layout and passes on g27.

`mepak_edge_boot_skips_sequence_compression` goes through native asset selection on two generated
sequences. With only the shared pack it compresses both. Adding the Edge delta gives one hit in
each pack and zero sequence reads or compressions. Both tails decode to their original bytes.
Two independent cooks must agree byte for byte.

**Measured on the Mac, g28.** A private host fixture used the 27 Edge startup UPKs, the five
additional zone 2 packages, fresh AMB1 and collision files, and minimal configuration and
localization files. `sp01::boot` and `Session::prepare` reported 786 reads and compressions with
only the common pack. Both loose runs and one verified MPK1 run gave 732 shared hits, 70 local
hits, 129 pack reads, 16 seeks and **zero sequence reads and compressions**. The counters cover
sequence tails. The hits also include meshes. The two cook tools produced identical 117-row
deltas of 6,635,346 bytes. The 1,387-row common pack stayed byte-identical to g27.

With the same host core, g27 and g28 produced identical E0 indexes on the available inputs for
Flight and chapters 2 through 9. The local package set lacked `FX_TextureGeneric` for chapters
4, 6, 7, 8 and 9. These comparisons cover the available exports, not full chapter play.

With seed 1 and `ME_ROUTE_STATE_HASH=1000`, Flight, Jacknife and Shard matched g26 byte for byte
in state hashes and in the first 120 frames of animated vertex hashes. Only `memory_bytes` differed
in the route traces.

## Limits and reuse
Host Release medians over five alternating launches per build with a warm file cache put
[retention time](perf-animation-retention-timing.md) at 127.79 to 42.50 ms for Flight,
157.44 to 41.91 ms for Jacknife and 116.17 to 27.24 ms for Shard. The largest observed combined
index and window allocation was 319,944 bytes. Jacknife's peak host heap rose by 1.44 MiB.

Across nine Flight zones, the g26 layout implied 7,357 reads and 4,591 seeks. The new reader
recorded 2,537 reads and 999 seeks. Keep LZ4 for `levels.vlp` because its 247,440,855 bytes took
94,898,776 bytes in the isolated archive. No parallel prefetch was added. Vita startup time and
memory headroom still require a device run.
