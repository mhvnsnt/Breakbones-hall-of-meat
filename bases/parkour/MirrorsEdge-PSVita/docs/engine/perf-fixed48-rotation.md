---
title: Reuse the squared vector length in Fixed48 rotation decoding
kind: perf
scope: engine
status: host-proven
commits: [9ca47fb812]
files: [src/core/anim.cpp, src/core/skelmesh.cpp, tests/unit/test_anim.cpp]
games: [Mirror's Edge]
---
## Problem
Packed Fixed48 rotations cost two decodes per interpolated bone.
At `34b4f1e2` the Tutorial jump and slide replay made 86,950 calls in 600 ticks.
The first 120 playable SP01a ticks with the stick forward made 55,094 calls.
On the Windows host, inclusive timers in those runs gave these costs in microseconds per tick.
The scopes overlap, include timing overhead and can include other work called from script.

| Scope | Tutorial | SP01a |
|---|---:|---:|
| Vm::call | 514.12 | 312.53 |
| me_tick_anim_nodes | 89.71 | 83.34 |
| evaluate_pose | 33.06 | 37.88 |
| decode_quat_fixed48no | 6.36 | 20.35 |

## Cause
The packed reader passed three scaled components to the Float96 decoder.
That decoder computed the sum of their squares to reconstruct W, then passed all four
components to another translation unit to normalize the quaternion.
The second function repeated the sum and tested for a near-zero quaternion.

## Change
Keep the first rounded sum in the decoder and add the square of the reconstructed W.
Take the same reciprocal of the square root and multiply the four components.
On ARM Clang with the scalar square root builtin, replace nonpositive radicands
with positive zero before taking the root. This avoids saving five VFP registers for an errno path.
Strict ARM builds also check array alignment in debug code, read the skeletal array
count with memcpy and omit an unused vector helper.

## Why it is safe
Each input is an unsigned 16-bit word. The three scaled values and the squared sum are finite.
When that sum is below one half, the rounded radicand is at least one half. Otherwise
the vector part alone keeps the norm above the fallback threshold. The operands and
order of both sums stay the same. In particular, retain the rounded W product and scale
even when the vector is inside the unit sphere. Float96 and Fixed32 keep their old paths.

## Proof
Run `anim_fixed48_matches_the_float96_path_bit_for_bit` with `--no-skip`.
The oracle uses the separate Float96 decoder for 512 boundary triples and 122,880 random
triples from three seeds. Before the passing run it rejected zero W, an omitted normalization
and a divisor of 32768 on X. Targeted CTest ran 54 tests each in Release and ASan + UBSan,
including the grouped and isolated animation, tree and pose tests, skeletal mesh decoding,
Matinee and the Tutorial replay. No failures or skips. Windows had no LeakSanitizer.

For the private comparison, record every Fixed48 input triple in call order during
the measured part of `me_sim_perf_sp00_live_replay` and the SP01a route above.
In a separate pass at the track lookup in `ClipPose::clip_bone`, record both key arrays,
rotation stride, time, length, loop, bone basis and initial transform. Replay the triples
through `decode_quat_fixed48no` and the tracks through `sample_track`. Retain repeats.
The tracks include 13,475 and 3,753 packed samples respectively, with the remaining
6,687 and 2,260 in whole quaternions. These two workloads overlap.

The SHA-256 digests of the consecutive little-endian 16-bit XYZ inputs are
`49ca72b6a75849feffaeb8ebf98226801707926efb889f7a3daccbc0e4e959b3` for Tutorial and
`4eeeb4dda60f930e2e5c43cc355a5def4803e1002f0a18e434146576f1f09fcd` for SP01a.

Compare every output byte to the same build of the base. The 142,044 rotations and
26,175 track samples matched on x64 and ARM. Another 122,880 track cases included
empty and single channels, endpoints, wraps, antipodes, signed zeros, subnormals,
infinities and NaN payloads in keys. They matched within each compiler and target.
On the two retail routes the full world hash matched at every measured tick, with
aggregates `795e461683e24210` and `da32fdc466b7aa85`. Neither hash exclusion was set.

## Gain
Host timings in ns per call use Clang 23.1.8 x64, one logical CPU and the median of
ten runs per revision in five ABBA blocks. Load and output are outside the timed loop.

| Path | Route | Base | Changed | Time change |
|---|---|---:|---:|---:|
| Fixed48 | Tutorial | 22.766 | 10.318 | -54.68% |
| Fixed48 | SP01a | 22.706 | 10.981 | -51.64% |
| Track | Tutorial | 71.753 | 53.872 | -24.92% |
| Track | SP01a | 64.909 | 49.669 | -23.48% |

VitaSDK GCC 15.2 and Clang 23.1.8 used Thumb-2 Cortex-A9, NEON hard float, `-O3`,
`-ffp-contract=off -fno-fast-math`. Unicorn 2.1.4 counted instruction and data memory
hooks over batches of up to 8192 inputs including loop and output stores. The linked
objects came from anim, skelmesh and detmath. The benchmark supplied the input memory.
All three counts also decreased at `-O2`. No fused multiply-add or subtract appeared
in the checked ARM objects. The host executables had no WaveOut imports.

| Compiler | Path | Route | Instructions | Reads | Writes |
|---|---|---|---:|---:|---:|
| GCC | Fixed48 | Tutorial | 8521177 → 5217077 | 2173816 → 956516 | 2086866 → 869566 |
| GCC | Fixed48 | SP01a | 5399261 → 3305689 | 1377392 → 606076 | 1322298 → 550982 |
| GCC | Track | Tutorial | 8209612 → 7185512 | 2252897 → 1875597 | 1760933 → 1383633 |
| GCC | Track | SP01a | 2377775 → 2092547 | 657383 → 552299 | 515482 → 410398 |
| Clang | Fixed48 | Tutorial | 6434388 → 3912838 | 1043444 → 521744 | 869544 → 347844 |
| Clang | Fixed48 | SP01a | 4077012 → 2479286 | 661156 → 330592 | 550968 → 220404 |
| Clang | Track | Tutorial | 7565577 → 6784027 | 1475206 → 1313506 | 1094793 → 933093 |
| Clang | Track | SP01a | 2193898 → 1976224 | 434467 → 389431 | 323315 → 278279 |

## Limits and reuse
Use this shortcut only where the packed domain bounds the norm. The track benchmark
exercises the shared sampler on live inputs. It does not time the tree scheduler,
the per-leaf interval cache or a complete frame. The isolated loops made zero
allocations and zero fopen/fclose calls with positive controls. No CDRAM storage
or GPU resources change. Cortex-A9 time and frame rate on a Vita remain unmeasured.
