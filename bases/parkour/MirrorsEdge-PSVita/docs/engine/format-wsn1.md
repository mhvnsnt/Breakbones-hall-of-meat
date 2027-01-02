---
title: WSN1 export tables and initial path hashes
kind: format
scope: engine
status: host-proven
commits: [b8af7d198]
files: [src/core/world_snapshot.h, src/core/world_snapshot.cpp, src/core/body_blob.h, src/core/body_blob.cpp, src/core/body_blob_cook.cpp, src/core/package.cpp, src/core/package.h, src/core/linker.cpp, src/core/linker.h, tools/me_strip_upk.cpp, tools/me_boot.cpp, tools/deploy/trial_cook.py, tests/unit/test_me_boot_perf.cpp, tests/tool/test_trial_cook.py]
games: [Mirror's Edge]
---
## Problem

The title and every new chapter rebuild the export map and hash every lower-case object path.
The measurement covers the first load of each world. No checkpoint selection changes.

## Cause

The raw export map interleaves variable component and network tables with the fields the
linker needs. Its path index hashes long outer chains. The first path is already known when
the shell exists, before imports are resolved.

On gameplay-g27-green, one instrumented Release pass with AMB1 v2 gave these wall times
in ms. Paths are inside link. Adoption includes mesh instancing and collision source setup.
The bounds column includes the initial broad phase. Title start took 79 ms in a separate
UPK run. Actor adoption and bounds have no separate title timers.

| Start | Tables | Link | Paths | Instances and config application | Adopt | Bounds |
|---|---:|---:|---:|---:|---:|---:|
| Title | 33.6 | 111.6 | 49.9 | 118.4 | — | — |
| Flight | 57.8 | 122.8 | 61.5 | 182.4 | 12.9 | 25.1 |
| Edge | 59.0 | 128.8 | 69.9 | 197.2 | 15.4 | 7.3 |
| Chapter 2 | 45.0 | 97.9 | 49.8 | 139.2 | 14.1 | 20.8 |
| Chapter 9 | 41.7 | 87.0 | 41.6 | 110.4 | 9.6 | 20.7 |

## Change

The v536/43 cook writes WSN1 inside section zero of [AMB1](perf-package-body-blob.md)
version 3, at the same .amb path. The section ends with the original body index. The
other two sections retain the field bodies and tagged prefixes. The v2 reader remains
available for older compatible inputs. Moving from v2 to v3 needs a full recook.

The WSN1 header is 36 bytes. All words are little endian, written and read bytewise.

| Offset | Bytes | Value |
|---:|---:|---|
| 0 | 4 | WSN1 |
| 4 | 4 | Version 1 |
| 8 | 4 | Export count N |
| 12 | 4 | Length P of the original table region preceding exports |
| 16 | 4 | CRC32 of the lower-case package stem |
| 20 | 16 | Package GUID |
| 36 | 4N | Initial PathIndex hashes in export order |
| 36 + 4N | 44N | Eleven columns of N words |
| 36 + 48N | P | Original name and import region |

The columns hold class, super, outer, local name index, instance number, archetype,
both halves of the object flags, serial size, serial offset delta and export flags.
The delta is relative to the preceding body end, initially zero, modulo 2³².
The column order improves LZ4 compression. Equal local names use the first local
slot for the same interned name. No host pointers, global name ids or ABI padding
go on disk. The stripper shares cooked blobs only for matching content and file names.

## Why it is safe

The same shell builder and path routine run at cook time. An imported outer still
belongs to the file at registration. The reader constructs the actual spelling and
uses the ordinary collision checks, duplicate order and revision updates. With
omitted particle exports it hashes the live paths. The original resolver, script
decoder, CDOs, config application, property parser, actors, bounds, navigation and
Kismet run on both paths.

The [pack stamp](format-cooked-file-identity.md) beside the package must be exactly
64 lower-case hexadecimal digits and LF. AMB1 checks its version, revision, pack id,
source size, lengths, header and directory CRC32 and every stored block CRC32.
All WSN1 blocks must pass before any key is used. WSN1 checks its own magic, version,
package stem, GUID, count and full span. The loader checks name indices, serial ranges
and package references. Failure takes the UPK path for that package. These checks
detect corruption. They rely on the packager for the identity of the installed UPKs.

Only four bytes per export survive section decoding until path registration. The
linker takes ownership for one loop iteration per package and destroys the vector
before resolving imports. The ordinary body release also frees unused keys.
The version replaces an unused count in BodyBlob. No extra snapshot buffer or
per-object field remains in the world.

## Proof

Run the public cases me_boot_wsn1_replays_paths_and_rejects_a_single_changed_bit
and me_boot_stamped_blobs_are_directory_local_and_optional. The first exercises
nonmonotonic offsets, a numbered parent, a nested instance, the high flags word,
archetype identity, a renamed package, release of the keys and a flipped bit.
The recook tests reject comparing two different container versions.

For local data, run each mode in a fresh process with a private writable stage.
ROOT contains game, plain and menus. STAGE contains zone0.levels or the provider
folders of the chapter. Use TITLE for the title and pass the chapter table to both.

    me_boot --world ROOT STAGE TABLE CHAPTER upk SAVE_DIR
    me_boot --world ROOT STAGE TABLE CHAPTER wsn SAVE_DIR
    me_boot --world ROOT STAGE TABLE CHAPTER auto SAVE_DIR

The strict wsn mode requires complete initial package coverage. Compare index_sha256
(export fields and lookups), boot_sha256 and final_sha256 (names, links, scripts,
defaults and reflected values) and actors_sha256 (ordered actors and their properties
after each tick). The 30 idle ticks require a living pawn on each chapter tick.
The auto mode permits fallback. A one-bit fault inside the first stored WSN1 block
of a title package and a Flight package reduced coverage to 24/25 and 31/32,
respectively. Both matched the original UPK boot and final graph digests.
Two consecutive cooks of 304 files matched individually by SHA-256.
The MPK1 verifier also read back all 304 payloads. The archive test mounts
the .amb files over the same loose source packages, stamps and collision data.
The UPK and loose WSN1 runs matched g27 at boot and after 30 ticks for the
title, Edge, Flight and chapters 2 through 9. There were no deaths in these runs.

## Gain

MEASURED on macOS ARM64, Release, warm disk cache, concurrent builds. Five fresh
processes per side per start, alternating order AB BA AB BA AB. A is g27 with
AMB1 v2, B uses WSN1. The private host trial accepted g27 collision signatures.
These are independent medians through VM registration, before actor adoption,
digest computation or simulation. Process CPU includes the heap sampler. Reads
are package I/O counters, seeks are process fseek calls including file opens.
Heap is the largest sample of malloc zone bytes in use at 1 ms intervals.

| Start | CPU ms A/B | Reads A/B | Seeks A/B | Input bytes A/B | Heap MiB A/B |
|---|---:|---:|---:|---:|---:|
| Title | 355.9/314.2 | 107/106 | 167/166 | 6739460/6283314 | 108.3/106.8 |
| Flight | 469.2/431.6 | 139/139 | 216/216 | 8984726/8351906 | 131.7/131.5 |
| Edge | 558.1/526.8 | 152/151 | 236/234 | 10247283/9483487 | 153.6/153.5 |
| Chapter 2 | 529.2/456.9 | 149/148 | 229/228 | 9546987/8872872 | 140.6/140.6 |
| Chapter 3 | 444.2/412.6 | 138/136 | 211/209 | 8995402/8392746 | 128.4/128.3 |
| Chapter 4 | 457.2/431.9 | 151/150 | 236/235 | 9080422/8445539 | 130.8/130.5 |
| Chapter 5 | 512.1/484.3 | 151/149 | 229/227 | 10024183/9307403 | 146.2/147.6 |
| Chapter 6 | 440.7/413.0 | 121/120 | 188/187 | 8964466/8351108 | 130.8/130.5 |
| Chapter 7 | 451.3/428.0 | 149/148 | 235/234 | 9024307/8398138 | 130.2/129.7 |
| Chapter 8 | 467.9/434.5 | 158/155 | 244/241 | 9371419/8727899 | 135.7/135.6 |
| Chapter 9 | 378.4/347.7 | 132/129 | 209/206 | 7653407/7109012 | 110.9/110.7 |

## Limits and reuse

The largest sampled heap increase was 1.4 MiB on chapter 5. Sampling can miss
short peaks. These timings do not establish device load times or a five-second
saving. The checks cover startup and the first 30 ticks. They do not prove a
whole playthrough or every possible language, configuration and streaming order.
