---
title: Decode IMA pairs with signed saturation and share HUD half coordinates
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [9ca47fb812]
files: [src/core/audio_data.cpp, src/vita/me_hud_gxm.cpp, tests/unit/test_audio.cpp, tests/unit/test_me_vita_glue.cpp, tests/bench/hud_audio.cpp]
games: [Mirror's Edge]
---
## Problem
The in-memory and streaming mixers both decode IMA blocks. A full 512-frame
channel block has 255 pairs after its predictor, then one low nibble. A textured
HUD upload builds four vertices per visible quad. Cached frames skip that work.

## Cause
GCC 15.2 reloaded the packed byte after writing the first sample and emitted
comparisons and branches for clipping. The HUD converted each endpoint twice
because each corner called the external half converter independently.

## Change
Store the next row offset in bits 4 through 10 of each table entry and scale the
signed delta by 4096. Read each pair once, in low then high order. ARMv7 uses
SSAT for the signed 16-bit clamp. Other targets use the existing scalar clamp.
Convert each clipped UV endpoint once and assign the four vertices in draw order.
The echo feedback, stream queue, prefetch, effects and spark code are unchanged.

## Why it is safe
The maximum delta is 61436. Even 61436 times 4096 plus 88 times 16 fits in
int32. Arithmetic right shift recovers either sign because the offset is below
4096. The predictor plus delta fits in int32 before saturation. Validated row
indices and four-bit nibbles address exactly 89 times 16 entries. Audio input
and decoded PCM occupy separate buffers. Rotation only changes XY. Aggregate
initialization zeros all unused vertex fields. The table and GPU buffers keep
their sizes and the loops add no allocations.

## Proof
Compare 34b4f1e2 and 4b79b666e with the same tests/bench/hud_audio.cpp.
On macOS compile each revision's audio_data.cpp and me_hud_gxm.cpp with
the host Release flags, link the bench and those objects before libamr_core.a
with dead stripping, lzo2, z, lz4 and zstd. Pass the local INT and FRA audio.vap
paths in that order. Pipe the two binary outputs directly to a byte comparator.
Keep all game data local. The streams matched over 326213170 bytes, including
158737321 PCM samples and 362976 vertices. The input covered 3642 bank waves,
0 through 1025 frames on 1 through 8 channels, silence, saturation, truncated
blocks, invalid indices, clipped and rotated quads, nonfinite values, transparent
sprites, empty lists and full capacity. Four independent mutations changed the
output (offset mask, high nibble, bottom right U and top left V).
Run audio_ima_each_index_and_packed_byte and me_vita_glue_hud_clipped_uvs_survive_rotation
with amr_unit_tests --no-skip. The first compares all 89 times 256 transitions
against the scalar decoder.

## Gain
Host Apple Silicon, Release, median microseconds per workload. Prefix the bank
arguments with --time. Run 12 ABBA rounds of 12 iterations per process after
warmup. Each audio workload decodes 32 runs of 8192 frames. Each HUD workload
uploads 22686 quads.

| Workload | Before | After |
|---|---:|---:|
| Mono | 1501.23 | 1187.76 |
| Stereo | 2994.71 | 2192.63 |
| Plain | 644.48 | 427.21 |
| Rotated | 1222.09 | 1022.37 |

Vita Cortex-A9, Thumb-2, O3, hard float, contraction off. Static objdump
instruction counts and explicit SP-relative accesses for the complete functions
include both decoder paths. Stack accesses include locals as well as spills.

| Compiler and function | Instructions | SP accesses |
|---|---:|---:|
| GCC 15.2 ima_decode | 359 → 323 | 57 → 49 |
| GCC 15.2 update_textured | 343 → 340 | 87 → 66 |
| Clang ima_decode | 269 → 278 | 48 → 47 |
| Clang update_textured | 301 → 287 | 0 → 2 |

The pair loop from its byte load through its back edge shrank from 30 to 17
instructions with GCC and 20 to 18 with Clang. Each accepted quad calls
float_to_half four times instead of eight. GCC previously looped over two
call sites four times. Clang emits two extra stack accesses in the HUD function
and a larger decoder outside the pair loop.

## Limits and reuse
Unicorn was unavailable. These are host timings and static ARM counts.
There are no device timings, dynamic ARM counts or measurements of whole-frame
performance. The CPU changes do not reserve CDRAM. Reuse the table only with
this IMA layout and independent input and output buffers.
